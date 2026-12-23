#include <stdatomic.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "wificonnection.h"
#include "misc.h"
#include "debug.h"
#include "userconfig.h"
#include "eventqueue.h"
#include "network.h"

/////////////////////////////////////////////////////////////////////
//
// WIFI Scanner Service
//
// When WIFI is disconnected, this service scans WIFI network.
// If the SSID configured in user configuration is found, it posts
// EVENT_SSID_FOUND to event queue. Then, the handler can try to
// reconnect to WIFI network.
//
/////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////
//
//Constants
//
//It takes 500-1000ms to complete a WIFI scan. Check if scan is completed every 61ms (prime nubmer)
#define SCAN_MONITOR_INTERVAL_MS  (61)
#define INTERVAL_BETWEEN_SCANS_MS (20*1000) //wait 20 seconds between two scans
#define DELAY_AFTER_DISCONNECTED  (15*1000) //wait 15 seconds after WIFI is just disconnected 

///////////////////////////////////////////////////////////
//
//Global Variables
//
static bool scanning = false;
static bool configured_ssid_found = false;
static async_at_time_worker_t start_scan_worker;
static async_at_time_worker_t scan_monitor_worker;

///////////////////////////////////////////////////////////
//
//Function Prototypes
//
static void start_scan_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker);
static void scan_monitor_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker);
static int scan_callback(void *env, const cyw43_ev_scan_result_t *result);
static void StartWifiScanIn_ms(const uint32_t delay_ms);

////////////////////////////////////////////////////////////////////////////

/**
 *  \brief Event Handler of Wifi Scan Service
 *  
 *  \param [in] event_type Event Type
 *  \param [in] event_data Associated data for the event
 *  
 *  \details Should be called in event is popped from event queue.
 *  In case of EVENT_JUST_DISCONNECTED or EVENT_CONNECTION_FAILED event, it starts WIFI Scan service.
 *  In case of EVENT_JUST_CONNECTED, it stops pending WIFI Scan.
 *  No need to handle EVENT_WIFISETTING_CHANGED since the event will trigger a WIFI connection attempt.
 */
void WifiScanServiceEventHandler(const uint32_t event_type, const uint32_t event_data) {
  switch(event_type) {
    case EVENT_JUST_CONNECTED:
      //If no WIFI scan is in progress. remove start_scan_worker to stop next WIFI scan.
      //If a scan is running, do nothing. scan_monitor_worker_fn() will not schedule next scan if WIFI is connected. 
      if (!scanning) async_context_remove_at_time_worker(cyw43_arch_async_context(), &start_scan_worker);
      break;
    case EVENT_JUST_DISCONNECTED:
    case EVENT_CONNECTION_FAILED:
      #ifndef NDEBUG
      if (event_type==EVENT_JUST_DISCONNECTED) DEBUG_PRINTF("Wifi just disconnected. Start WIFI scan in %dms\n",DELAY_AFTER_DISCONNECTED);
      else                                     DEBUG_PRINTF("Wifi connection failed. Start WIFI scan in %dms\n",DELAY_AFTER_DISCONNECTED);
      #endif
      StartWifiScanIn_ms(DELAY_AFTER_DISCONNECTED);
      break;
  }
}

/**
 *  \brief Schedule next run of WIFI Scan
 *  
 *  \param [in] delay_ms Delay before execution of WIFI Scan
 *  
 *  \details Schedule next run of startScanWorker. When the worker fires,
 *  it starts WIFI Scan.
 */
static void StartWifiScanIn_ms(const uint32_t delay_ms) {
  //remove any existing startScanWorker
  async_context_remove_at_time_worker(cyw43_arch_async_context(), &start_scan_worker);
  
  //schedule a new startScanWorker
  start_scan_worker.do_work = start_scan_worker_fn;
  start_scan_worker.user_data = 0;
  async_context_add_at_time_worker_in_ms(cyw43_arch_async_context(), &start_scan_worker, delay_ms);
}

/**
 *  \brief Worker Function to start a WIFI Scan
 *  
 *  \param [in] context Associated async context
 *  \param [in] worker Associated aysnc context worker
 *  
 *  \details It starts WIFI scan by calling cyw43_wifi_scan(). The results are returned
 *  via callback. It starts scan_monitor_worker. The worker check regularly if the scan
 *  has completed.
 *  
 *  Do not start WIFI scan if WIFI scan is running or WIFI is already connected or SSID is
 *  not configured.
 *  
 */
static void start_scan_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker){
  if (scanning) {
    INFO_PRINTF("A WIFI scan is running. Don't start a new wifi scan.\n");
    return;
  }
  
  if (IsWifiConnected()) {
    INFO_PRINTF("WIFI is connected. Don't start wifi scan.\n");
    return;
  }
  
  if (!IsSSIDConfigured()) {
    TRACE_PRINTF("SSID not configured. Don't start wifi scan.\n");
    return;
  }
  
  cyw43_wifi_scan_options_t scan_options = {0}; //must be zero-initialized.  
  configured_ssid_found = false;
  int err = cyw43_wifi_scan(&cyw43_state, &scan_options, NULL /*user supplied pointer passed to callback*/, scan_callback);
  if (err !=0) {
    ERROR_PRINTF("cyw43_wifi_scan() failed\n");
    return;
  } else {
    TRACE_PRINTF("WIFI Scan started\n");
    scanning = true;
  }
   
  //schedule scan_monitor_worker to check if the scan has completed. 
  scan_monitor_worker.do_work = scan_monitor_worker_fn;
  scan_monitor_worker.user_data = 0;
  async_context_add_at_time_worker_in_ms(cyw43_arch_async_context(), &scan_monitor_worker, SCAN_MONITOR_INTERVAL_MS);
}

/**
 *  \brief WIFI Scan callback
 *  
 *  \param [in] env Pointer provided in cyw43_wifi_scan()
 *  \param [in] result Scan Result
 *  \return Return always 0
 *  
 *  \details scan_callback may report the same SSID multiple time. So, if the SSID configured
 *  is found, a flag is set. EVENT_SSID_FOUND is sent when the scan process finishes.
 */
static int scan_callback(void *env, const cyw43_ev_scan_result_t *result) {
  if (SSID_strcmp(result->ssid)==0) {
    configured_ssid_found = true;
  }
  return 0;
}

/**
 *  \brief Scan Monitor Worker
 *  
 *  \param [in] context Associated async context
 *  \param [in] worker Associated async context worker
 *  
 *  \details It checks if the scan has completed. If not, it schedule itself to run again.
 *  If completed, if configured SSID is found, it posts EVENT_SSID_FOUND to event queue.
 */
static void scan_monitor_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker) {
  if (cyw43_wifi_scan_active(&cyw43_state)) {
    //scan is still running
    //schedule next run of scan_monitor_worker
    async_context_add_at_time_worker_in_ms(cyw43_arch_async_context(), &scan_monitor_worker, SCAN_MONITOR_INTERVAL_MS);
    return;
  } else {
    //
    // Scan Completed
    //
    DEBUG_PRINTF("WIFI Scan Completed\n");
    scanning = false;
    if (configured_ssid_found) {
      DEBUG_PRINTF("WifiScanner:Configured SSID is found. Posting EVENT_SSID_FOUND\n");
      struct event_t event = {.type = EVENT_SSID_FOUND, .data = 0};
      event_queue_push_timeout_us(&event, 10);
      configured_ssid_found = false;
    }
    //schedule next scan if WIFI is not connected.
    if (!IsWifiConnected()) {
      StartWifiScanIn_ms(INTERVAL_BETWEEN_SCANS_MS);
    } else {
      DEBUG_PRINTF("WIFI is connected(). Don't schedule next wifi scan.");
    }
  }
}


