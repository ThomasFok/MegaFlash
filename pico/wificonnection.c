#include <stdatomic.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/async_context_poll.h"
#include "lwip/dns.h"
#include "wificonnection.h"
#include "userconfig.h"
#include "misc.h"
#include "debug.h"
#include "eventqueue.h"
#include "u2/uthernet2_net.h"

/////////////////////////////////////////////////////////////////////
//
// CYW43 initialization and WIFI connection
//
/////////////////////////////////////////////////////////////////////


///////////////////////////////////////////////////////////
//
//Constants
//

//Status Monitor Async Context Worker Execution Interval
//It is also the blinking interval of WIFI LED
#define STATUS_MONITOR_INTERVAL_MS 503    //503 is a prime number

//Interval of checking if a WIFI connection is dropped.
#define LINK_CHECK_INTERVAL_MS 2000  

//WIFI Connection Timeout
#define CONNECTION_TIMEOUT_MS   15000

//Initial value of last_link_status in WC_T struct
#define INVALID_LINK_STATUS     (CYW43_LINK_UP+1)

///////////////////////////////////////////////////////////
//
//Global Variables
//
static uint32_t last_wifi_country = CYW43_COUNTRY_WORLDWIDE;
static bool hasInitedCyw43 = false;
static bool ledStatus = false; //cache the status of WIFI LED
static atomic_bool abortRequested = false;
static async_context_poll_t async_ctx;
static enum WifiConnectionStatus wifiStatus = WIFI_DISCONNECTED;
static enum WifiConnectionError  wifiConnectionError = WIFI_ERR_NOTCONNECTED;

static bool asyncConnectRunning = false;
static async_when_pending_worker_t connection_monitor_worker;


//Working state for connection_monitor_worker
typedef struct {
  absolute_time_t timeout_at;
  int last_link_status;
  async_callback_t async_callback_fn;
  uint32_t async_callback_userdata;
} WC_T;
WC_T state;

///////////////////////////////////////////////////////////
//
//Function Prototypes
//
static void TurnWifiLedOn();
static void TurnWifiLedOff();
static void AddStatusMonitorWorker(async_context_t *context);
static void connection_monitor_worker_fn(__unused async_context_t *context, async_when_pending_worker_t *worker);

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
enum WifiConnectionStatus WIFI_GetStatus(){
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
  
  //make sure WIFI_ERR_CONNECTED is just an alias of WIFI_ERR_NONE.
  static_assert(WIFI_ERR_NONE == WIFI_ERR_CONNECTED);
  
  async_context_poll_init_with_defaults(&async_ctx);
  AddStatusMonitorWorker(&async_ctx.core);
  InitCyw43(wifi_country);
  
  //connection_monitor_worker
  connection_monitor_worker.do_work = &connection_monitor_worker_fn;
  connection_monitor_worker.user_data = NULL;
  connection_monitor_worker.work_pending = false;
  async_context_add_when_pending_worker(cyw43_arch_async_context(), &connection_monitor_worker);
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

/////////////////////////////////////////////////////////////////////
//
// WIFI Connection
//
/////////////////////////////////////////////////////////////////////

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
 *  \brief Check if an async wifi connection is being performed.
 *  
 *  \return true if an async connection is being performed.
 *  
 *  \details Check if an async wifi connection is being performed.
 */
inline bool WIFI_IsConnectAsyncActive(){
  return asyncConnectRunning;
}

/**
 *  \brief Get the error code of last async WIFI connection
 *  
 *  \return Error Code as defined in enum WifiConnectionError
 *  
 *  \details return WIFI_CONNECTED if last connection is successfuly.
 *  But the connection may drop afterwards. Call WIFI_GetStatus() to get
 *  the current WIFI connection status. 
 */
enum WifiConnectionError WIFI_GetError(){
  return wifiConnectionError;
}

/**
 *  \brief Start an async WIFI connection
 *  
 *  \param [in] async_callback Function pointer to callback function.
 *  \param [in] callback_userdata Additional data passed to callback function.
 *  \return true if an aync connection has been started
 *  
 *  \details There are two scenarios. The first one is that error occurs within
 *  this function and no async connection is started. In this case, the return value
 *  is false. The error can be obtained from WIFI_GetError()
 *  
 *  The second one is an async connection is started. There are two ways to get the result.
 *  1) Call WIFI_IsConnectAsyncActive() to check if the connection has finished. Then, call
 *     WIFI_GetError() to get the error code.
 *  2) Provide a callback function async_callback. When the async connection finishes, the
 *  callback function is invoked with the error code.
 */
bool WIFI_Connect_Async(async_callback_t async_callback,const uint32_t callback_userdata){
  //Async Connect already Running?
  if (asyncConnectRunning) {
    INFO_PRINTF("WIFI_Connect_Async(): Async Connect already running. Don't start another connection.\n");
    return false;
  }
  abortRequested = false;

  //It is possible that another CPU core modifies ssid or wpakey when we connect.
  //So, we make a local copy of them first.
  char ssid[SSIDLEN+1];
  char wpakey[WPAKEYLEN+1];
  CopyWifiAuthentication(ssid,wpakey);  
  
  //Already Connected?
  if (IsWifiConnected()) {
    DEBUG_PRINTF("WIFI_Connect_Async(): WIFI already connected\n");
    assert(wifiConnectionError == WIFI_ERR_CONNECTED);  //wifiConnectionError should be WIFI_ERR_CONNECTED
    wifiConnectionError = WIFI_ERR_CONNECTED;           //In release build, set wifiConnectionError to WIFI_ERR_CONNECTED anyway
    return false;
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
    wifiConnectionError = WIFI_ERR_SSIDNOTSET;
    return false;
  } 
  INFO_PRINTF("WIFI_Connect_Async(): SSID=%s\n",ssid);  
  
  //If wpakey is empty, use CYW43_AUTH_OPEN
  uint32_t authType;
  if (wpakey[0]=='\0') {
    authType = CYW43_AUTH_OPEN;
    DEBUG_PRINTF("WPA Key is empty. Using CYW43_AUTH_OPEN\n");
  } else{
    authType = CYW43_AUTH_WPA3_WPA2_AES_PSK;
  }  
  
  const int err = cyw43_arch_wifi_connect_async(ssid, wpakey, authType);
  if (err !=0) {
    INFO_PRINTF("WIFI_Connect_Async(): cyw43_arch_wifi_connect_async() failed\n");
    return false;
  } else {
    asyncConnectRunning = true;
    wifiStatus = WIFI_CONNECTING;
    wifiConnectionError = WIFI_ERR_CONNECTING;
    state.timeout_at = make_timeout_time_ms(CONNECTION_TIMEOUT_MS);
    state.last_link_status = INVALID_LINK_STATUS;
    state.async_callback_fn = async_callback;
    state.async_callback_userdata = callback_userdata;
    connection_monitor_worker.user_data = &state;
    async_context_set_work_pending(cyw43_arch_async_context(), &connection_monitor_worker);
    TRACE_PRINTF("WIFI_Connect_Async(): connecting\n");
    return true;
  }
  //unreachable
  assert(0);
}


/**
 *  \brief Connect to WIFI. No return until WIFI connection attempt finishes.
 *  
 *  \return Error Code as defined in enum WifiConnectionError
 *  
 *  \details Don't call from async worker since cyw43_arch_poll() is used in this function.
 */
enum WifiConnectionError WIFI_Connect_Blocking(){
  //Return WIFI_ERR_CONNECTED if WIFI is already connected.
  if (IsWifiConnected()) {
    DEBUG_PRINTF("WIFI_Connect_Blocking(): WIFI already connected\n");
    assert(wifiConnectionError == WIFI_ERR_CONNECTED);  //wifiConnectionError should be WIFI_ERR_CONNECTED
    wifiConnectionError = WIFI_ERR_CONNECTED;           //In release build, set wifiConnectionError to WIFI_ERR_CONNECTED anyway
    goto exit;
  }
  
  //No need to call WIFI_Connect_Async() if it is already running
  if (!WIFI_IsConnectAsyncActive()) {
    WIFI_Connect_Async(NULL  /*callback func*/,0 /*user data*/);
  }
  
  //wait until Connect Async finishes
  while(WIFI_IsConnectAsyncActive()) {
    tight_loop_contents();
    cyw43_arch_poll();
  }

exit:;
  //Get error code and return it
  const enum WifiConnectionError error = WIFI_GetError();
  TRACE_PRINTF("WIFI_Connect_Blocking() return value = %d\n",error);
  return error; 
}


/**
 *  \brief Monitor the progress of async WIFI connection
 *  
 *  \param [in] context Associated async context
 *  \param [in] worker Associated async context worker
 *  
 *  \details It calls cyw43_tcpip_link_status() to get the current link status. There are 4 scenarios
 *  - connection succeeded.
 *  - Error or timeout
 *  - Aborted by another core
 *  - Nothing happened 
 *  
 */
static void connection_monitor_worker_fn(__unused async_context_t *context, async_when_pending_worker_t *worker){
  const int new_link_status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
  WC_T *state = (WC_T*)worker->user_data;
  bool completed = false;
  
  //Any change to link status?
  if (state->last_link_status != new_link_status) {
    state->last_link_status = new_link_status;
    DEBUG_PRINTF("connect status: %d\n", new_link_status);
  }
  
  //
  // Connected?
  //
  if (new_link_status == CYW43_LINK_UP) {
    DEBUG_PRINTF("WIFI connected\n");
    DEBUG_PRINTF("IP address: %s\n", ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])));
    DEBUG_PRINTF("Gateway: %s\n", ip4addr_ntoa(netif_ip4_gw(&cyw43_state.netif[CYW43_ITF_STA])));      
    DEBUG_PRINTF("Netmask: %s\n", ip4addr_ntoa(netif_ip4_netmask(&cyw43_state.netif[CYW43_ITF_STA])));      
    DEBUG_PRINTF("DNS Server: %s\n", ip4addr_ntoa(dns_getserver(0)));
         
    wifiStatus = WIFI_CONNECTED;
    wifiConnectionError = WIFI_ERR_CONNECTED;  //success
    TurnWifiLedOn();
    completed = true;
    TRACE_PRINTF("Posting EVENT_JUST_CONNECTED\n");
    struct event_t event={.type=EVENT_JUST_CONNECTED, .data=0};
    event_queue_push_timeout_us(&event, 10);
    goto exit;
  } 
  
  //
  //Connection Error or timeout
  //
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
  if (state->last_link_status<0 || time_reached(state->timeout_at)) {
    switch(state->last_link_status) {
      case CYW43_LINK_NONET:
        wifiConnectionError = WIFI_ERR_NONET;
        break;
      case CYW43_LINK_BADAUTH:
      case CYW43_LINK_JOIN:
      case CYW43_LINK_FAIL:
        if (state->last_link_status == CYW43_LINK_BADAUTH) INFO_PRINTF("WIFI Connect Error: BADAUTH !!!!!!!!!!!\n");
        wifiConnectionError = WIFI_ERR_BADAUTH;
        break;
      case CYW43_LINK_NOIP:
        wifiConnectionError = WIFI_ERR_NOIP;
        break;
      default:
        //WIFI Not connected due to other reasons or timeout
        wifiConnectionError = WIFI_ERR_NOTCONNECTED;
    }
    goto failed;
  }
  
  //
  //Abort Requested?
  //
  if (abortRequested) {
    abortRequested = false;
    wifiConnectionError = WIFI_ERR_ABORTED;
    goto failed;
  }
  
  //
  //Nothing happened, keep running this worker
  //
  assert(completed == false);
  goto exit;
  
failed:
    assert(wifiConnectionError != WIFI_ERR_CONNECTED);
    TurnWifiLedOff();
    ReinitCyw43();
    INFO_PRINTF("WIFI_Connect_Async() failed error=%d\n",wifiConnectionError);
    wifiStatus = WIFI_DISCONNECTED;
    TRACE_PRINTF("Posting EVENT_CONNECTION_FAILED\n");
    struct event_t event={.type=EVENT_CONNECTION_FAILED, .data=wifiConnectionError};
    event_queue_push_timeout_us(&event, 10);
    completed = true;
    //fall-through to exit:

exit:
  if (completed) {
    assert(wifiConnectionError!=WIFI_ERR_CONNECTING);
    assert(wifiStatus==WIFI_DISCONNECTED || wifiStatus==WIFI_CONNECTED);
    //Invoke the callback function with the error code
    if (state->async_callback_fn) state->async_callback_fn(wifiConnectionError, state->async_callback_userdata);
    asyncConnectRunning = false;
  } else {
    //Scheudle next run of this worker
    async_context_set_work_pending(cyw43_arch_async_context(), &connection_monitor_worker);
  }
}
/* For reference
#define CYW43_LINK_DOWN         (0)     // link is down
#define CYW43_LINK_JOIN         (1)     // Connected to wifi
#define CYW43_LINK_NOIP         (2)     // Connected to wifi, but no IP address
#define CYW43_LINK_UP           (3)     // Connect to wifi with an IP address
#define CYW43_LINK_FAIL         (-1)    // Connection failed
#define CYW43_LINK_NONET        (-2)    // No matching SSID found (could be out of range, or down)
#define CYW43_LINK_BADAUTH      (-3)    // Authentication failure
*/

/**
 *  \brief Disconnect from WIFI network
 *  
 *  \details Disconnect from WIFI and reinitialize CYW43
 */
void WIFI_Disconnect() {
  INFO_PRINTF("Disconnecting from WIFI.\n");
  ReinitCyw43();
  wifiStatus = WIFI_DISCONNECTED;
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
static void StatusMonitorFn(async_context_t *context, async_at_time_worker_t *worker) {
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
      static absolute_time_t nextCheckAt = 0;
      
      //Check if the WIFI connection is still up every LINK_CHECK_INTERVAL_MS
      if (time_reached(nextCheckAt)) {
        nextCheckAt = make_timeout_time_ms(LINK_CHECK_INTERVAL_MS);
        if (!IsWifiConnected()) {
          INFO_PRINTF("WIFI Connection dropped\n");
          ReinitCyw43();  //Re-init CYW43 for next connection
          TurnWifiLedOff();
          wifiStatus = WIFI_DISCONNECTED;
          //Post EVENT_JUST_DISCONNECTED event
          struct event_t event = {.type = EVENT_JUST_DISCONNECTED, .data = 0};
          event_queue_push_timeout_us(&event, 10);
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
// WIFI Reconnect Service
//
/////////////////////////////////////////////////////////////////////
static uint32_t failureCount = 0;
static absolute_time_t nextWifiConnectionAttemptAt = 0;

/**
 *  \brief Get delay between retrying reconnection to WIFI
 *  
 *  \return delay time in ms
 *  
 *  \details The delay time depends on failure count. If we keep failing connecting to WIFI,
 *  the delay time increase to avoid connecting to WIFI router continuously.
 *  
 *  This is the minimum delay between two WIFI connection attempts. WifiReconnectServiceEventHandler()
 *  won't start an WIFI connection until EVENT_SSID_FOUND is received.
 */
static uint32_t GetDelayBetweenRetry_ms(const uint32_t failureCount) {
  if      (failureCount<=2) return  15*1000; //delay after 1st and 2nd retry
  else if (failureCount<=4) return  30*1000; //delay after 3rd and 4th retry
  else if (failureCount<=6) return  60*1000; //delay after 5th and 6th retry
  else if (failureCount<=8) return 180*1000; //delay after 7th and 8th retry
  else                      return 600*1000; //delay thereafter
  
  /* unreachable */
  assert(0);
}

/**
 *  \brief Background Service to reconnect to WIFI network
 *  
 *  \param [in] event_type Event Type
 *  \param [in] event_data Event Data (not used)
 *  
 *  \details This service listens to various events and try to reconnect to WIFI network.
 */
void WifiReconnectServiceEventHandler(const uint32_t event_type, const uint32_t event_data) {
  switch(event_type) {
    case EVENT_JUST_CONNECTED:
      failureCount = 0;
      nextWifiConnectionAttemptAt = 0;
      break;
    case EVENT_CONNECTION_FAILED:
      ++failureCount;
      const uint32_t delay_ms = GetDelayBetweenRetry_ms(failureCount);
      nextWifiConnectionAttemptAt = make_timeout_time_ms(delay_ms);
      DEBUG_PRINTF("Earliest next Wifi Connection Attempt is in %dms\n",delay_ms);
      break;
    case EVENT_SSID_FOUND:
      if (time_reached(nextWifiConnectionAttemptAt)) WIFI_Connect_Async(NULL /*callback func*/, 0 /*user data*/);
      break;
    case EVENT_WIFISETTING_CHANGED:
      //Disconnect from current SSID
      //Reconnect to WIFI with the new setting
      WIFI_Disconnect();
      failureCount = 0;
      nextWifiConnectionAttemptAt = 0;
      if (IsSSIDConfigured()) WIFI_Connect_Async(NULL /*callback func*/, 0 /*user data*/);
      break;
  }
}

