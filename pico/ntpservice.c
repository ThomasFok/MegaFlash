#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/async_context.h"
#include "lwip/dns.h"
#include "wificonnection.h"
#include "userconfig.h"
#include "rtc.h"
#include "misc.h"
#include "debug.h"
#include "eventqueue.h"

/////////////////////////////////////////////////////////////////////
//
// NTP Service
// Update Pico RTC clock from NTP server
// Implemented as async context worker
//
// The operation flow is
//
// StartNTPService() -> StartNTPUpdate() -> dns_callback() -> SendNtpRequest() -> udp_recv_callback() -> EndNTPUpdate() -> restart_worker_fn() ->StartNTPUpdate() again
//                                                                             -> timeout_worker_fn() ->
//
/////////////////////////////////////////////////////////////////////

/*
Note about runid:
dns_callback() or udp_recv_callback() may be called after timeout has occured. 
In this case, the callback function should ignore the callback and NOT call EndNTPUpdate().
Otherwise, EndNTPUpdate() is called more than once for one NTP update. Although it should not
cause serious problem. This situation can be avoided.

Let say current value of runid is 5 and NTP Update is started. When DNS query is performed,
the value of runid is copied to dns_runid. Under normal situation, when the callback
is invoked, dns_runid should match runid and dns_callback() should proceed normally.
When timeout occurs and EndNTPUpdate() is called, it increases runid by one (i.e. = 6). 
If the dns_callback() is invoked afterward, the dns_runid and runid does not match. 
dns_callback() can simply ignore the call. Same handling for udp_recv_callback().
*/

#define NTP_MSG_LEN 48
#define NTP_PORT 123
#define NTP_DELTA 2208988800ull // seconds between 1 Jan 1900 and 1 Jan 1970
#define NTP_TIMEOUT_MS 8000

//When to start next update
#define NEXTUPDATE_SUCCESS_IN_MS  (24*60*60*1000)   //If last NTP update is successful, re-sync in 24hr
#define NEXTUPDATE_FAILED_IN_MS   (5*60*1000)       //If last NTP update failed, try again in 5 min

//If the timestamp from NTP is smaller than this value, assume it has rolled-over. (will happen on Feb 7, 2036)
#define ROLLOVER_LIMIT 3955046400    //1st May,2025 12:00am, 3955046400 = 2208988800 + 1746057600(unix epoch of 1,May,2025)


///////////////////////////////////////////////////////////
//
//Constants
//
enum NtpResult {
  NTP_FAILED,
  NTP_SUCCESS
};

///////////////////////////////////////////////////////////
//
//Global Variables
//
typedef struct {
  async_at_time_worker_t timeout_worker;
  async_at_time_worker_t restart_worker;
  struct udp_pcb* pcb;
  ip_addr_t ntp_server_address;
  uint8_t runid;
  uint8_t dns_runid;
  uint8_t udp_runid;
  bool ntpEnabled;
  bool running;
  bool runAgainUponFinish;
} NTP_T;


//Only one ongoing NTP update is allowed. We need only one instance of NTP_T.
static NTP_T stateInstance = { .ntpEnabled = false, .running = false, .pcb = NULL, .runid=0};

///////////////////////////////////////////////////////////
//
//Function Prototypes
//
static void HandleNtpEnabledFlagChanged(NTP_T *state, const bool newNtpEnabledFlag);
static void StartNTPUpdate(NTP_T *state);
static void EndNTPUpdate(NTP_T *state, enum NtpResult result);
static void SendNtpRequest(NTP_T *state);
static void dns_callback(const char *hostname, const ip_addr_t *ipaddr, void *arg);
static void udp_recv_callback(void *arg, struct udp_pcb *pcb, struct pbuf *pbuf, const ip_addr_t *remote_addr, u16_t remote_port);
static void restart_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker);
static void timeout_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker);

/**
 *  \brief Get NTP Server Hostname
 *  
 *  \return NTP Server hostname e.g. 0.pool.ntp.org
 *  
 *  \details The following hostname are returned in round-robin fashion 
 *  unless the user has overridden the default setting.
 *  
 *  0.pool.ntp.org
 *  1.pool.ntp.org
 *  2.pool.ntp.org
 *  3.pool.ntp.org
 */
const char* GetNTPServerHostname() {
  const char* serverOverride = GetNTPServerOverride();
  if (serverOverride[0]!='\0') return serverOverride;
  
  static char hostname[] = "3.pool.ntp.org";
  
  //Advance to next server
  char c = hostname[0];
  hostname[0] = c=='3'?'0':c+1;
  
  return (const char*)(hostname);
}


 /**
 *  \brief Initialize NTP Service
 *  
 *  \param [in] ntpEnabled ntpEnabled Flag
 *  
 *  \details More details
 */
void InitNtpService(const bool ntpEnabled) {
  NTP_T* state = &stateInstance;
  HandleNtpEnabledFlagChanged(state, ntpEnabled);
}

/**
 *  \brief NTP Service Event Handler
 *  
 *  \param [in] event_type Event Type
 *  \param [in] event_data associated data for the event
 *  
 *  \details If WIFI is just connected but RTC is not running, try to start NTP Update immediately.
 *  If NtpEnabled flag is changed, call HandleNtpEnabledFlagChanged();
 */
void NtpServiceEventHandler(const uint32_t event_type, const uint32_t event_data) {
  NTP_T* state = &stateInstance;
  
  switch(event_type) {
    case EVENT_JUST_CONNECTED:
      if (state->ntpEnabled && !IsRTCRunning() && !state->running) {
        //start NTP update now
        async_context_remove_at_time_worker(cyw43_arch_async_context(), &state->restart_worker);
        StartNTPUpdate(state);
      }
      break;
    case EVENT_NTPENABLED_CHANGED:;
      const bool newNtpEnabled = (event_data!=0);
      HandleNtpEnabledFlagChanged(state, newNtpEnabled);
      break;
  }
}

/**
 *  \brief Handle EVENT_NTPENABLED_CHANGED event
 *  
 *  \param [in] newNtpEnabledFlag New NTP enabled flag
 *  
 *  \details If the flag changes from disabled to enabled. It starts NTP Update
 *  If the flag changes from enabled to disabled. It stops all future update by
 *  removing restart_worker.
 */
static void HandleNtpEnabledFlagChanged(NTP_T *state, const bool newNtpEnabledFlag) {
  
  //Do noting if ntpEnabled has not changed.
  if (newNtpEnabledFlag == state->ntpEnabled) {
    return;
  }
  
  state->ntpEnabled = newNtpEnabledFlag;
  if (newNtpEnabledFlag) {
    //Changed from disabled to enabled
    if (!state->running) StartNTPUpdate(state);
  } else {
    //NTP not enabled. Remove restart_worker
    INFO_PRINTF("StartNTPService() Removing restart_worker\n");
    async_context_remove_at_time_worker(cyw43_arch_async_context(), &state->restart_worker);
  }
}

/**
 *  \brief Start NTP Update
 *  
 *  \param [in] state pointer to state
 *  
 *  \details This function is non-blocking. The NTP Update process is driven by async context worker and
 *  lwip callback function. When the NTP update finishes, it reschedules next update based on whether
 *  the update is successful or not.
 *  Start the process by DNS look up of NTP Server. lwip will call dns_callback with the lookup result
 */
static void StartNTPUpdate(NTP_T *state) {
  if (state->running || !state->ntpEnabled) {
    return;
  }
  
  state->running = true;
  TRACE_PRINTF("Starting NTP Update\n");

  //Connected to WIFI?
  if (!IsWifiConnected()) {
    TRACE_PRINTF("NTP: WIFI not connected\n");
    EndNTPUpdate(state,NTP_FAILED);
    return;
  }
  
  //schedule timeout worker
  state->timeout_worker.do_work = timeout_worker_fn;
  state->timeout_worker.user_data = state;
  async_context_add_at_time_worker_in_ms(cyw43_arch_async_context(), &state->timeout_worker, NTP_TIMEOUT_MS);
  
  //
  // DNS Lookup
  //
  state->dns_runid = state->runid;
  cyw43_arch_lwip_begin();
  int err = dns_gethostbyname(GetNTPServerHostname(), &state->ntp_server_address, dns_callback, state);
  cyw43_arch_lwip_end();
  
  if (err == ERR_OK) {  //dns_gethostbyname() returns IP address immediately
    TRACE_PRINTF("dns_gethostbyname() returns ERR_OK. resolved IP Address=%s\n",ipaddr_ntoa(&state->ntp_server_address));
    SendNtpRequest(state);   //Proceed to next step
    return;
  }
  else if (err == ERR_ARG) { 
    //Invalid host. Error. Give up
    ERROR_PRINTF("StartNTPUpdate() dns_gethostbyname() returns INVALID_HOST\n");
    EndNTPUpdate(state, NTP_FAILED);    
    return;
  } 
  else if (err != ERR_INPROGRESS) {
    //Other unexpected error. Give up
    ERROR_PRINTF("StartNTPUpdate() dns_gethostbyname() returns unexpected error code\n");
    EndNTPUpdate(state, NTP_FAILED);
    return;
  }
}


/**
 *  \brief Called when timeout occured.
 *  
 *  \param [in] context Associated async context
 *  \param [in] worker  Associated worker variable
 *  
 *  \details When NTP Update process starts, this timeout worker is scheduled. If the update is successful,
 *  this worker is removed from async context without firing. In case the UDP packet is lost, this function
 *  is called. It calls EndNTPUpdate() to clean up and reschedule next update
 */
static void timeout_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker){
   NTP_T *state = (NTP_T*)worker->user_data; 
   INFO_PRINTF("NTP Update timeout\n");
   EndNTPUpdate(state, NTP_FAILED);
}


/**
 *  \brief Called by lwip to get DNS lookup result
 *  
 *  \param [in] hostname hostname being looked up
 *  \param [in] ipaddr Result of DNS lookup
 *  \param [in] arg point to state variable
 *  
 *  \details If DNS lookup is successfuly, send the NTP request.
 *  Otherwise, call EndNTPUpdate()
 */
static void dns_callback(const char *hostname, const ip_addr_t *ipaddr, void *arg){
  TRACE_PRINTF("dns_callback() invoked\n");
  NTP_T *state = (NTP_T*)arg; 
  
  //Validate dns_runid
  if (state->dns_runid != state->runid) {
    WARN_PRINTF("dns_callback() dns_runid not match. Ignore the callback()\n");
    return;
  }

  if (ipaddr!=NULL) {
    TRACE_PRINTF("dns resolved: server ip addr=%s\n",ipaddr_ntoa(ipaddr));
    state->ntp_server_address = *ipaddr;
    SendNtpRequest(state);
  } else {
    //ERROR, Invalid Host or DNS failed
    EndNTPUpdate(state,NTP_FAILED);
  }
}


/**
 *  \brief Send NTP Request packet
 *  
 *  \param [in] state pointer to state
 *  
 *  \details When the reply from NTP comes, udp_recv_callback() will be called.
 */
static void SendNtpRequest(NTP_T *state) {
  TRACE_PRINTF("Sending NTP Request\n");
  
  //Create udp_pcb
  assert(state->pcb == NULL);
  state->pcb = udp_new();
  udp_bind(state->pcb, IP4_ADDR_ANY, 0 /*random port*/); //Bind local IF
  udp_recv(state->pcb,udp_recv_callback, state);         //Set callback function
  
  //Prepare payload
  uint8_t payload[NTP_MSG_LEN] = {};  //set all elements to 0
  payload[0] = 0x23;  //0x1b for version 3, 0x23 for version 4
  
  //Send UDP to server and wait for reply
  state->udp_runid = state->runid;
  cyw43_arch_lwip_begin();
  struct pbuf *pbuf = pbuf_alloc(PBUF_TRANSPORT, NTP_MSG_LEN, PBUF_RAM);
  pbuf_take(pbuf,payload,NTP_MSG_LEN);  //Copy payload into pbuf
  udp_sendto(state->pcb, pbuf, &state->ntp_server_address, NTP_PORT);
  pbuf_free(pbuf);
  cyw43_arch_lwip_end();  
}



/**
 *  \brief UDP is recevied callback function
 *  
 *  \param [in] arg pointer to state
 *  \param [in] pcb associated PCB
 *  \param [in] pbuf payload
 *  \param [in] remote_addr server address
 *  \param [in] remote_port server port
 *  
 *  \details Validate the payload. If it is valid, set the RTC and call EndNTPUpdate().
 *  Otherwise, call EndNTPUpdate() to clean up
 */
static void udp_recv_callback(void *arg, struct udp_pcb *pcb, struct pbuf *pbuf, const ip_addr_t *remote_addr, u16_t remote_port){
  TRACE_PRINTF("udp_recv_callback()\n");
  NTP_T *state = (NTP_T*)arg;   
  enum NtpResult result = NTP_FAILED;
  
  //Validate udp_runid
  if (state->udp_runid != state->runid) {
    WARN_PRINTF("udp_recv_callback() udp_runid not match. Ignore the callback()\n");
    pbuf_free(pbuf);
    return;
  }
  
  //Validate the packet
  const uint8_t mode = pbuf_get_at(pbuf, 0) & 0x7;
  const uint8_t stratum = pbuf_get_at(pbuf, 1);

  if (ip_addr_cmp(remote_addr,&state->ntp_server_address) &&
      remote_port == NTP_PORT &&
      pbuf->tot_len  == NTP_MSG_LEN &&
      mode == 0x04 &&
      stratum !=0) {
  
    //packet is valid.
    result = NTP_SUCCESS;
  
    uint8_t seconds_buf[4] = {0};
    pbuf_copy_partial(pbuf, seconds_buf, sizeof(seconds_buf), 40);
  
    //Get the time from payload
    const uint32_t secondsSince1900 = seconds_buf[0] << 24 | seconds_buf[1] << 16 | seconds_buf[2] << 8 | seconds_buf[3];
  
    //Convert to time_t
    time_t secondsSince1970;  //result
    if (secondsSince1900 < ROLLOVER_LIMIT) secondsSince1970 = secondsSince1900 + 0x100000000ull - NTP_DELTA;
    else secondsSince1970 = secondsSince1900 - NTP_DELTA;    
    INFO_PRINTF("unix epoch = %llu\n",secondsSince1970);
    
    //Set RTC
    InitRTC(secondsSince1970,GetTimezoneOffset());
  } else {
    result = NTP_FAILED;
  }
  
  pbuf_free(pbuf);
  EndNTPUpdate(state,result);
}

/**
 *  \brief Clean up the NTP process
 *  
 *  \param [in] state pointer to state
 *  \param [in] result NTP_SUCCESS or NTP_FAILED
 *  
 *  \details It cleans up the NTP process. Then, it reschedule next update with restart_worker
 */
static void EndNTPUpdate(NTP_T *state, enum NtpResult result) {
  TRACE_PRINTF("EndNTPUpdate() result = %d (1=SUCCESS)\n",result);
  state->running = false;
  ++state->runid; //advance runid to indicate end of current run.
                  //If udp_recv() or dns_callback() from previous run is invoked,
                  //the runid does not match and the callback function will not proceed.
  
  //remove timeout worker
  async_context_remove_at_time_worker(cyw43_arch_async_context(), &state->timeout_worker);
  
  //close the PCB
  cyw43_arch_lwip_begin();  
  if (state->pcb) {
    udp_remove(state->pcb);
    state->pcb = NULL;
  }
  cyw43_arch_lwip_end();  
  
  //
  //schedule next NTP Update if NTP is enabled
  //
  if (state->ntpEnabled) {
    state->restart_worker.do_work = restart_worker_fn;
    state->restart_worker.user_data = state;
    const uint32_t next_update_in_ms = (result == NTP_SUCCESS) ? NEXTUPDATE_SUCCESS_IN_MS : NEXTUPDATE_FAILED_IN_MS;

    TRACE_PRINTF("Reschedule next NTP update in %dms\n", next_update_in_ms);
    async_context_add_at_time_worker_in_ms(cyw43_arch_async_context(), &state->restart_worker, next_update_in_ms);    
  }
}

/**
 *  \brief Start next NTP update
 *  
 *  \param [in] context Associated async context
 *  \param [in] worker Associated worker variable
 *  
 *  \details Call StartNtpUpdate() to restart the process
 */
static void restart_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker){
  NTP_T *state = (NTP_T*)worker->user_data; 
  TRACE_PRINTF("restart_worker_fn() calling StartNTPUpdate()\n");
  StartNTPUpdate(state);
}



