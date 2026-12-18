#include <stdatomic.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/async_context_poll.h"
#include "lwip/dns.h"
#include "wificonnection.h"
#include "userconfig.h"
#include "misc.h"
#include "debug.h"
#include "ipc.h"
#include "ipcmsgqueue.h"
#include "uthernet2_net.h"

/////////////////////////////////////////////////////////////////////
//
// CYW43 initialization and WIFI connection
//
/////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////
//
//Constants
//
static const int WIFI_MAX_ATTEMPT = 3;

//Status Monitor Async Context Worker Execution Interval
//It is also the blinking interval of WIFI LED
static const uint32_t STATUS_MONITOR_INTERVAL_MS = 503;   //503 is a prime number

//Interval of checking if a WIFI connection is dropped.
static const absolute_time_t LINK_CHECK_INTERVAL_MS = 3001; //3001 is a prime number

///////////////////////////////////////////////////////////
//
//Global Variables
//
static uint32_t last_wifi_country = CYW43_COUNTRY_WORLDWIDE;
static bool hasInitedCyw43 = false;
static enum WifiConnectionStatus wifiStatus = WIFI_DISCONNECTED;
static bool ledStatus = false; //cache the status of WIFI LED
static atomic_bool abortRequested = false;
static async_context_poll_t async_ctx;

///////////////////////////////////////////////////////////
//
//Function Prototypes
//
static void TurnWifiLedOn();
static void TurnWifiLedOff();
static void AddStatusMonitorWorker(async_context_t *context);

/**
 *  \brief Get the WIFI link status
 *  
 *  \return true if WIFI is connected and up.
 *  
 *  \details Get the WIFI link status
 */
bool IsWifiConnected(){
  return cyw43_tcpip_link_status(&cyw43_state,CYW43_ITF_STA )==CYW43_LINK_UP;
}

/**
 *  \brief Get WIFI connection status
 *  
 *  \return WIFI Status as defined in enum WifiConnectionStatus
 *  
 *  \details Get WIFI connection status
 */
enum WifiConnectionStatus GetWifiStatus(){
  return wifiStatus;
}

/**
 *  \brief Initialize CYW43 Library
 *  
 *  \param [in] WIFI_COUNTRY Country Code (see CYW43_COUNTRY_)
 *  
 *  \details This function can be called multiple times. Subsequent calls have no effect.
 *  cyw43_arch_deinit() destorys its async context. A custom context is used so that our
 *  workers can survive after cyw43_deinit();
 */
static void InitCyw43(const uint32_t wifi_country) {
  if (!CheckPicoW()) return;
  
  TRACE_PRINTF("InitCyw43()\n");
  if (!hasInitedCyw43) {
    last_wifi_country = wifi_country; //save wifi_country
    cyw43_arch_set_async_context(&async_ctx.core); //must be called before cyw43_arch_init()
    cyw43_arch_init_with_country(wifi_country);
    cyw43_arch_enable_sta_mode();  
    hasInitedCyw43 = true;
  }
}

/**
 *  \brief Deinit CYW43 Library
 *  
 *  \details Disconnect any active WIFI connection and deinit CYW43 library.
 *  cyw43_arch_deinit() removes all its workers from async context.
 */
static void DeinitCyw43() {
  if (hasInitedCyw43) {
    //Disconnect WIFI
    TRACE_PRINTF("Disconnecting WIFI\n");
    cyw43_arch_disable_sta_mode();  //Disconnect any WIFI Connection
    wifiStatus = WIFI_DISCONNECTED;
    TurnWifiLedOff();
    
    TRACE_PRINTF("cyw43_arch_deinit()\n");
    cyw43_arch_deinit();    
    hasInitedCyw43 = false;
  }
}

/**
 *  \brief Deinit and then Init CYW43 library
 *  
 *  \details CYW43 Library will go crazy if we keep on connecting and disconnecting WIFI
 *  deinit then re-init the library seems to fix the problem.
 */
static void ReinitCyw43() {
  DeinitCyw43();
  InitCyw43(last_wifi_country);
}

/**
 *  \brief Initialize WifiConnection module
 *  
 *  \param [in]  WIFI_COUNTRY Country Code (see CYW43_COUNTRY_)
 *  
 *  \details This function should be called once only.
 */
void InitWifiConnection(const uint32_t wifi_country) {
  #ifndef NDEBUG
  static bool onceOnly = false;
  assert(onceOnly == false);
  onceOnly = true;
  #endif
  
  async_context_poll_init_with_defaults(&async_ctx);
  AddStatusMonitorWorker(&async_ctx.core);
  InitCyw43(wifi_country);
}

/**
 *  \brief Turn on LED on Pico Board
 *  
 *  \details Turn on LED on Pico Board
 */
static void TurnWifiLedOn() {
  if (!ledStatus && hasInitedCyw43) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN,1); //Turn on LED
    ledStatus = true;
  }
}

/**
 *  \brief Turn off LED on Pico Board
 *  
 *  \details Turn off LED on Pico Board
 */
static void TurnWifiLedOff() {
  if (ledStatus && hasInitedCyw43) {
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN,0); //Turn off LED
    ledStatus = false;
  }
}

/**
 *  \brief Replacement of cyw43_arch_wifi_connect_timeout_ms()
 *  
 *  \param [in] ssid ssid string
 *  \param [in] pw WPA key string
 *  \param [in] auth Authentication Type
 *  \param [in] Connection Timeout in ms
 *  \param [out] Set to true if the connection is aborted by abortRequested flag
 *  
 *  \return Return PICO_OK if connection is successful.
 *  
 *  \details This function is modified from cyw43_arch_wifi_connect_timeout_ms()
 *  The original function fails to report CYW43_LINK_NONET
 */
static int wifi_connect_timeout_ms(const char *ssid, const char *pw, uint32_t auth, uint32_t timeout_ms,bool* aborted_out) {
  const absolute_time_t timeout = make_timeout_time_ms(timeout_ms);

  int err = cyw43_arch_wifi_connect_bssid_async(ssid, NULL, pw, auth);
  if (err) return err;

  int status = CYW43_LINK_UP + 1;
  while(status >= 0 && status != CYW43_LINK_UP) {
      int new_status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
      if (new_status != status) {
          status = new_status;
          DEBUG_PRINTF("connect status: %d\n", status);
      }
      
      if (status <0) {
        break; //error occured. stop waiting
      }        
      
      if (time_reached(timeout)) {
          return PICO_ERROR_TIMEOUT;  //-2
      }
      
      if (abortRequested) {
        INFO_PRINTF("Aborted in wifi_connect_timeout_ms()\n"); 
        *aborted_out = true;
        return PICO_ERROR_CONNECT_FAILED;
      }
      
      cyw43_arch_poll();
      
      /* Keep the Uthernet II serviced. This loop can run for 15 seconds. */
      //U2_Net_ServicePoll() is a replacement of cyw43_arch_wait_for_work_until()
      //It first calls U2_Net_ServicePoll() and wait at most 2ms for work
      //to keep the Uthernet II serviced.
      U2_Net_WaitForWork(timeout);
  }
  
  if (status == CYW43_LINK_UP) {
      return PICO_OK; // success
  } else if (status == CYW43_LINK_BADAUTH) {
      INFO_PRINTF("WIFI Connect Error: BADAUTH !!!!!!!!!!!\n");
      return PICO_ERROR_BADAUTH;    //-7
  } else {
      return PICO_ERROR_CONNECT_FAILED;
  }
}

/**
 *  \brief Abort ongoing WIFI connection
 *  
 *  \details Called by another core to abort an ongoing connection.
 *  No effect if there is no ongoing connection.
 */
void RequestAbortOngoingWifiConnection() {
  abortRequested = true;
}


/**
 *  \brief ConnectToWifiBlocking() implementation
 *  
 *  \param [in] ssid WIFI SSID
 *  \param [in] wpakey WIFI Authentication Key
 *  \param [in] retry =WIFICONN_RETRY: If failed to connect, retry up to WIFI_MAX_ATTEMPT attempts. =WIFICONN_NORETRY: no retry upon connection failure.
 *  \return ERR_NONE if WIFI is connected. Otherwise, error code asctime
 *  defined in enum WifiConnectionError
 *  
 *  \details This function is originally a member function of CUDPTask. To implement Uthernet-II emulation,
 *  this function becomes a separate C function so that Uthernet-II code can also call it.
 */
static enum WifiConnectionError ConnectToWifiBlockingImpl(const char* ssid, const char* wpakey, const enum WifiConnectionRetry retry) {
  int errorcode, link_status;
  uint32_t delay;
  int attempt=0;  
  
  //Reset abortRequest flag
  abortRequested = false;
    
  //Already connected?
  if (IsWifiConnected()) {
    DEBUG_PRINTF("WIFI already connected\n");
    return ERR_NONE;
  } else {
    //WIFI disconnected now. Have we connected to WIFI before?
    if (wifiStatus == WIFI_CONNECTED) {
      //Previous WIFI connection is dropped. Reset CYW43 before re-connect WIFI
      DEBUG_PRINTF("Resetting CYW43 and reconnect to WIFI\n");
      ReinitCyw43();
    }
  }

  //If SSID is empty, don't proceed
  if (ssid[0]=='\0') {
    INFO_PRINTF("SSID not set\n");
    return ERR_SSIDNOTSET;
  } else {
    DEBUG_PRINTF("SSID=%s\n",ssid);  
  }
  
  //If wpakey is empty, use CYW43_AUTH_OPEN
  uint32_t authType;
  if (wpakey[0]=='\0') {
    authType = CYW43_AUTH_OPEN;
    DEBUG_PRINTF("WPA Key is empty. Using CYW43_AUTH_OPEN\n");
  } else{
    authType = CYW43_AUTH_WPA3_WPA2_AES_PSK;
  }  
  
  //Try to connect
  do {
    DEBUG_PRINTF("\nConnecting to Wifi Attempt:#%d\n",attempt+1);
    
    bool aborted = false;
    errorcode = wifi_connect_timeout_ms(ssid, wpakey, authType, 15000, &aborted);

    //wifi_connect_timeout_ms() aborted by abortRequested flag?
    if (aborted) {
      abortRequested = false;
      return ERR_ABORTED;
    }
    
    link_status = cyw43_tcpip_link_status (&cyw43_state, CYW43_ITF_STA);
    DEBUG_PRINTF("link_status=%d\n",link_status);
    
    if (errorcode ==0 && link_status==CYW43_LINK_UP) {
      DEBUG_PRINTF("WIFI connected\n");
      DEBUG_PRINTF("IP address: %s\n", ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])));
      DEBUG_PRINTF("Gateway: %s\n", ip4addr_ntoa(netif_ip4_gw(&cyw43_state.netif[CYW43_ITF_STA])));      
      DEBUG_PRINTF("Netmask: %s\n", ip4addr_ntoa(netif_ip4_netmask(&cyw43_state.netif[CYW43_ITF_STA])));      
      DEBUG_PRINTF("DNS Server: %s\n", ip4addr_ntoa(dns_getserver(0)));
           
      return ERR_NONE;  //success
    } else {
      DEBUG_PRINTF("wifi_connect errorcode = %d\n",errorcode);
    }
    
    //Delay between retries varies. 
    if (attempt ==0) delay = 1000;
    else delay = 15000;
    ++attempt;
    
    if (retry==WIFICONN_RETRY && attempt<WIFI_MAX_ATTEMPT) {
      DEBUG_PRINTF("Delaying %dms\n",delay);
      absolute_time_t until = make_timeout_time_ms(delay);
      
      do {
        sleep_ms(1);
        U2_Net_ServicePoll(); 
        cyw43_arch_poll();
        if (abortRequested) {
          INFO_PRINTF("ConnectToWifiBlockingImpl() aborted during delay between connection attempts\n");
          abortRequested = false;
          return ERR_ABORTED;
        }
      }while(!time_reached(until));
    }

  }while(retry==WIFICONN_RETRY && attempt<WIFI_MAX_ATTEMPT);


  //Test Result:
  //On TP-Link TL-WR741 Router
  //If AuthType is incorrect, CYW43_LINK_FAIL is returned. 
  //If WPA Key is incorrect, CYW43_LINK_BADAUTH is returned.
  //If DHCP is disabled, CYW43_LINK_NOIP is returned.
  //
  //On Asus RT-AC59U V2
  //If AuthType is incorrect, CYW43_LINK_FAIL is returned. 
  //If WPA Key is incorrect, it does not constantly return CYW43_LINK_BADAUTH.
  //In most cases, it returns CYW43_LINK_JOIN, occasionally CYW43_LINK_BADAUTH.
  //If DHCP is disabled, CYW43_LINK_NOIP is returned.  
  //
  //So, we map CYW43_LINK_BADAUTH, CYW43_LINK_JOIN and CYW43_LINK_FAIL to ERRBADAUTH

  if (link_status == CYW43_LINK_NONET) {
    return ERR_NONET;
  } else if (link_status == CYW43_LINK_BADAUTH || link_status == CYW43_LINK_JOIN || link_status == CYW43_LINK_FAIL) {
    return ERR_BADAUTH;
  } else if (link_status == CYW43_LINK_NOIP) {
    return ERR_NOIP;
  } 

  //WIFI Not connected due to other reasons
  return ERR_WIFINOTCONNECTED;
}

/* For reference
#define CYW43_LINK_DOWN         (0)     ///< link is down
#define CYW43_LINK_JOIN         (1)     ///< Connected to wifi
#define CYW43_LINK_NOIP         (2)     ///< Connected to wifi, but no IP address
#define CYW43_LINK_UP           (3)     ///< Connect to wifi with an IP address
#define CYW43_LINK_FAIL         (-1)    ///< Connection failed
#define CYW43_LINK_NONET        (-2)    ///< No matching SSID found (could be out of range, or down)
#define CYW43_LINK_BADAUTH      (-3)    ///< Authenticatation failure
*/


/**
 *  \brief Connect to WIFI network
 *  
 *  \param [in] retry =WIFICONN_RETRY: If failed to connect, retry up to WIFI_MAX_ATTEMPT attempts. =WIFICONN_NORETRY: no retry upon connection failure.  
 *  \return ERR_NONE if WIFI is connected. Otherwise, error code asctime
 *  defined in enum WifiConnectionError
 *  
 *  \details This is a wrapper function of ConnectToWifiBlockingImpl. It sets up wifiStatus before
 *  and after calling ConnectToWifiBlockingImpl().
 *  This is a blocking call. It may take a few tens of seconds to complete.
 *  
 */
enum WifiConnectionError ConnectToWifiBlocking(const enum WifiConnectionRetry retry) {
  wifiStatus = WIFI_CONNECTING;

  //It is possible that another core modifies ssid or wpakey when we connect.
  //So, we make a local copy of them first.
  char ssid[SSIDLEN+1];
  char wpakey[WPAKEYLEN+1];
  CopyWifiAuthentication(ssid,wpakey);  
  
  //Connect to WIFI
  enum WifiConnectionError result = ConnectToWifiBlockingImpl(ssid, wpakey, retry);
  
  //Check the result
  if (result == ERR_NONE) {
    wifiStatus = WIFI_CONNECTED;
    TurnWifiLedOn();
    ResetWifiConnectionPoll();
  } else if (result == ERR_ABORTED) {
    wifiStatus = WIFI_DISCONNECTED;
    ReinitCyw43();
  }
  else {
    wifiStatus = WIFI_DISCONNECTED;
    TurnWifiLedOff();
  }
  
  //Post EVENT_JUST_CONNECTED or EVENT_CONNECTION_FAILED event
  struct ipc_message_t msg = {0};
  if (wifiStatus == WIFI_CONNECTED) {
    TRACE_PRINTF("Posting EVENT_JUST_CONNECTED\n");
    msg.command = EVENT_JUST_CONNECTED;
  } else {
    TRACE_PRINTF("Posting EVENT_CONNECTION_FAILED\n");
    msg.command = EVENT_CONNECTION_FAILED;
  }
  ipc_queue_push_timeout_us(&msg, 10);
    
  return result;
}


/////////////////////////////////////////////////////////////////////
//
// Status Monitor Async Worker
//
/////////////////////////////////////////////////////////////////////

static async_at_time_worker_t status_monitor;

/**
 *  \brief WIFI Status Monitor Worker Function
 *  
 *  \param [in] context Pointer to async context
 *  \param [in] worker Pointer to worker
 *  
 *  \details This function runs in the background. If the WIFI is being connected, it blinks
 *  the WIFI LED. If the WIFI is already connected, it checks if the connection is still up.
 *  If not, it set wifiStatus to WIFI_DISCONNECT and re-init CYW43 library for next connection
 */
static void StatusMonitorFn(__unused async_context_t *context, async_at_time_worker_t *worker) {
  //reschedule next run
  async_context_add_at_time_worker_in_ms(context, worker, STATUS_MONITOR_INTERVAL_MS);
  
  switch (wifiStatus) {
    case WIFI_DISCONNECTED:
      TurnWifiLedOff();
      break;
    case WIFI_CONNECTING:
      //toggle WIFI LED
      if (ledStatus) TurnWifiLedOff();
      else TurnWifiLedOn();
      break;
    case WIFI_CONNECTED:
      TurnWifiLedOn();
      static absolute_time_t nextCheck = 0;
      
      //Check if the WIFI connection is still up every LINK_CHECK_INTERVAL_MS
      if (time_reached(nextCheck)) {
        nextCheck = make_timeout_time_ms(LINK_CHECK_INTERVAL_MS);
        if (!IsWifiConnected()) {
          INFO_PRINTF("WIFI Connection dropped\n");
          ReinitCyw43();  //Re-init CYW43 for next connection
          TurnWifiLedOff();
          wifiStatus = WIFI_DISCONNECTED;
          //Post EVENT_JUST_DISCONNECTED event
          struct ipc_message_t msg = {.command = EVENT_JUST_DISCONNECTED, .data = 0};
          ipc_queue_push_timeout_us(&msg, 10);
          INFO_PRINTF("EVENT_JUST_DISCONNECTED posted.\n");
        } 
      }
      break;
    default:
      assert(0);
  }
}

/**
 *  \brief Add Status Monitor Worker to async context
 *  
 *  \param [in] context Destination async context
 *  
 *  \details It initializes status_monitor variable and add Status Monitor Worker to 
 *  async context. This function should be called once only.
 */
static void AddStatusMonitorWorker(async_context_t *context) {
  #ifndef NDEBUG
  static bool onceOnly = false;
  assert(onceOnly == false);
  onceOnly = true;
  #endif
  
  //Initialize status_monitor
  status_monitor.do_work = StatusMonitorFn;
  status_monitor.user_data = NULL;
  
  async_context_add_at_time_worker_in_ms(context, &status_monitor, STATUS_MONITOR_INTERVAL_MS);
}



/////////////////////////////////////////////////////////////////////
//
// WifiConnectionPoll_Blocking()
//
// Called by core 0 main loop to check if WIFI is connected.
// If disconnected, it tries to reconnect to WIFI.
// The process may take 20 seconds. So, this is a blocking call.
//
/////////////////////////////////////////////////////////////////////
static absolute_time_t nextRunAt = 0;
static uint32_t retryCount = 0;

/**
 *  \brief Get delay between retrying reconnection to WIFI
 *  
 *  \return delay time in ms
 *  
 *  \details The delay time depends on retry count. If we keep failing connecting to WIFI,
 *  the delay time increase to avoid connecting to WIFI router continuously .
 */
static uint32_t GetDelayBetweenRetry_ms() {
    if (retryCount == 0)    return  10*1000; //delay when WIFI is connected
    if (retryCount <=2)     return  15*1000; //delay after 1st and 2nd retry
    else if (retryCount<=4) return  30*1000; //delay after 3rd and 4th retry
    else if (retryCount<=6) return  60*1000; //delay after 5th and 6th retry
    else                    return 180*1000; //dealy after subsequent retry
}


/**
 *  \brief Schedule Next Run of Checking WIFI connection
 *  
 *  \details Schedule Next Run of Checking WIFI connection
 */
static void ScheduleNextRun() {
  const uint32_t delay_ms = GetDelayBetweenRetry_ms();
  nextRunAt = make_timeout_time_ms(delay_ms);
  TRACE_PRINTF("Schedule Next WifiConnectionPoll_Blocking() after %dms\n", delay_ms);
}

/**
 *  \brief Reset variables associated WifiConnectionPoll_Blocking()
 *  
 *  \details Should be called when WIFI is connected successfuly to reset retryCount to 0.
 */
void ResetWifiConnectionPoll() {
  retryCount = 0;
  ScheduleNextRun();
}

/**
 *  \brief Check WIFI connection regularly and try to reconnect if connection is dropped.
 *  
 *  \details Should be called in main loop of core 0. WIFI connection attempt may take 20 seconds
 *  So, this is a blocking call and should not be called in async context worker function.
 */
void WifiConnectionPoll_Blocking() {
  //First call to WifiConnectionPoll_Blocking()
  //Call ResetWifiConnectionPoll() to schedule the next run time
  if (nextRunAt == 0) {
    ResetWifiConnectionPoll();
    return;
  }
  
  //Time to check WIFI connection?
  if (!time_reached(nextRunAt)) {
    return;
  }
  
  //We can do nothing if SSID is not configured.
  if (!IsSSIDConfigured()) {
    return;
  }
  
  //Check WIFI connection
  if (IsWifiConnected()) {
    retryCount = 0; //make sure retryCount is reset to 0.
  } else {
    //WIFI Disconnected. Try to reconnect to WIFI
    DEBUG_PRINTF("WifiConnectionPoll_Blocking() Disconnected. Try to reconnect retryCount=%d\n",retryCount);
    enum WifiConnectionError result = ConnectToWifiBlocking(WIFICONN_NORETRY);
    
    if (result != ERR_NONE) {
      ++retryCount;
    }    
  }
  
  ScheduleNextRun();
}



