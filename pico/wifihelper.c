#include <stdatomic.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "wificonnection.h"
#include "wifihelper.h"
#include "misc.h"
#include "debug.h"
#include "userconfig.h"
#include "ipc.h"
#include "ipcmsgqueue.h"
#include "network.h"

/////////////////////////////////////////////////////////////////////
//
// WIFI Connection Helper Functions
//
/////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////
//
//Constants
//
//The CPU core that called cyw43_arch_init()
#define NATIVE_CORE   (0)

///////////////////////////////////////////////////////////
//
//Global Variables
//

///////////////////////////////////////////////////////////
//
//Function Prototypes
//


/**
 *  \brief Initiate WIFI Connection
 *  
 *  \details Connect to WIFI with SSID and WPA Key from user config.
 */
static void ReconnectWifi() {
  //return if WIFI is already connected and up.
  if (IsWifiConnected()) return;
  
  //ConnectToWifiBlocking() will panic if not running on native core
  if (get_core_num() != NATIVE_CORE) {
    assert(0);
    return;
  }
  
  //Try to connect to WIFI if WIFI is configured
  if (IsSSIDConfigured()) ConnectToWifiBlocking(WIFICONN_NORETRY);
}

 /**
 *  \brief IPC Implementation of ReconnectWifi
 *  
 *  \param [in] ipcMsgData Payload of IPC Msg
 *  
 *  \details Read the note in ReconnectWifiIfDown_Blocking() for more information
 */
void ReconnectWifi_IPC(const uint32_t ipcMsgData) {
  assert(get_core_num() == NATIVE_CORE);
  atomic_bool* completed = (atomic_bool*)(ipcMsgData);
  
  ReconnectWifi();
 if (completed) *completed = true;
}


/**
 *  \brief Explicitly reqeust to reconnect to WIFI if WIFI is currently disconnected.
 *  
 *  \details WIFI is connected at power on. But the WIFI connection may drop later on.
 *  This function makes its best effort to re-connect the WIFI but it does not guarantee
 *  WIFI is connected.
 *  This function is blocking and may take a few tens of seconds to complete.
 */
void ReconnectWifiIfDown_Blocking() {
  //return if WIFI is currently up.
  if (IsWifiConnected()) {
    TRACE_PRINTF("ReconnectWifiIfDown_Blocking() WIFI is up. return immediately.\n");
    return;
  }
  
  //Try to connect to WIFI by calling ReconnectWifi().
  //However, ConnectToWifiBlocking() uses cyw43_arch_poll() API call. cyw43_arch_poll()
  //is tied to the CPU core that called cyw43_arch_init(). 
  //The CPU core which called cyw43_arch_init() is defined by NATIVE_CORE macro.
  //If this function is called on NATIVE_CORE, ReconnectWifi() can be
  //called directly. Otherwise, it must be called via IPC. It sends an IPC command to
  //another core. Then, ReconnectWifi_IPC() is executed on another CPU core.
  //This function waits until another CPU core completes the operation.
  //
  if (get_core_num() == NATIVE_CORE) {
    INFO_PRINTF("ReconnectWifi() runs on native core\n");
    ReconnectWifi();
    return;
  } else {
    //Called via IPC
    INFO_PRINTF("ReconnectWifi() runs via IPC\n");
    
    //If a UDPTask is being executed, another core is busy and will not serve the new IPC command
    //Don't proceed the IPC command. Simply give up and return
    if (IsUDPTaskRunning()) {
      WARN_PRINTF("ReconnectWifiIfDown_Blocking(): Another core is running a UDPTask. Skip the IPC command\n");
      return;
    }
    
    //Ask another core to perform the task
    struct ipc_message_t msg;
    atomic_bool completed = false;
    msg.command = IPCCMD_RECONNECTWIFI;
    msg.data = (uint32_t)&completed;  //Pointer to atomic_bool completed to indicate completion of the IPC command
    const bool pushed = ipc_queue_push_timeout_us(&msg,10);
    
    if (!pushed) {
      WARN_PRINTF("ReconnectWifiIfDown_Blocking(): ipc message queue is full. Skip the IPC command\n");
      return;
    }
   
    //wait until the task is completed
    while (completed == false) {
      tight_loop_contents();
    }   
    TRACE_PRINTF("ReconnectWifiIfDown_Blocking() completed.\n");
  }
}



/////////////////////////////////////////////////////////////////////
//
// netif.input function pointer
//
/////////////////////////////////////////////////////////////////////
//REMOVE These functions are no longer used after patching u2_netif_input_wrapper()
/*
The Uthernet II MACRAW socket emulation causes a conflict with other network tasks.
Lwip has no direct support of receiving MAC frame. So, the u2 module receives MAC frames
by hooking to .input function in netif struct. i.e.

cyw43_state.netif[CYW43_ITF_STA].input = u2_netif_input_wrapper

The u2_netif_input_wrapper() then sends the received MAC frame to Apple.

It means that it blocks all other network tasks from receiving any data when MACRAW socket is active.

The .input pointer should be restored when MACRAW socket is closed. But it seems that IP65 does not bother
to close the socket. 

Here is the workaround.
lwip_net_access_init() is called right after the first initialization of cyw43. It captures the .input pointer
and saves it to netif_input_lwip.

Before a network task is executed, lwip_net_access_begin() is called. It sets the .input point back to netif_input_lwip.
After the network task, the .input pointer is restored.
 
*/

static netif_input_fn netif_input_lwip = NULL;    //LWIP original input function
static netif_input_fn netif_input_saved = NULL;   //To store .input pointer in netif struct

static netif_input_fn GetNetifInput() {
  return cyw43_state.netif[CYW43_ITF_STA].input;
}

static void SetNetifInput(netif_input_fn f) {
  cyw43_state.netif[CYW43_ITF_STA].input = f;
}

/**
 *  \brief Initialize netif_input_lwip variable
 *  
 *  \details Should be called upon the first initialization of cyw43
 */
void lwip_net_access_init() {
  assert(netif_input_lwip == NULL);
  netif_input_lwip = GetNetifInput();
}

/**
 *  \brief Must be called before running a network task
 *  
 *  \details Restore netif.input function pointer to LWIP implementation
 */
void lwip_net_access_begin() {
  assert(netif_input_saved == NULL);
  netif_input_saved = GetNetifInput();
  SetNetifInput(netif_input_lwip);
}

/**
 *  \brief Must be called after running a network task
 *  
 *  \details Restore netif.input function pointer to custom value
 */
void lwip_net_access_end() {
  assert(netif_input_saved != NULL);
  SetNetifInput(netif_input_saved);
  netif_input_saved = NULL;
}

////////////////////////////////////////////////////////////////////////////
#if 0

//It takes 500-1000ms to complete a WIFI scan. Check if scan is completed every 61ms (prime nubmer)
#define SCAN_MONITOR_INTERVAL_MS  (61)
#define INTERVAL_BETWEEN_SCANS_MS (20*1000) //wait 20 seconds between two scans
#define DELAY_AFTER_DISCONNECTED  (10*1000) //wait 10 seconds after WIFI is disconnected 

static bool scanning = false;
static bool target_ssid_found = false;
async_at_time_worker_t start_scan_worker;
async_at_time_worker_t scan_monitor_worker;
static void start_scan_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker);
static void scan_monitor_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker);

//scan_callback may report the same SSID multiple time. So, if the SSID configured is found,
//a flag is set. EVENT_SSID_FOUND is sent when the scan process finishes.
static int scan_callback(void *env, const cyw43_ev_scan_callback_t *result) {
  if (SSID_strcmp(result->ssid)==0) {
    target_ssid_found = true;
  }
  return 0;
}


static void start_scan_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker){
  if (scanning) {
    INFO_PRINTF("A WIFI scan is running. Don't start a new wifi scan.\n");
    return;
  }
  
  if (IsWifiConnected()) {
    DEBUG_PRINTF("WIFI is connected. Don't start wifi scan.\n");
    return;
  }
  
  cyw43_wifi_scan_options_t scan_options = {0};
  target_ssid_found = false;
  int err = cyw43_wifi_scan(&cyw43_state, &scan_options, NULL, scan_callback);
  if (err !=0) {
    ERROR_PRINTF("cyw43_wifi_scan() failed\n");
    return;
  } else {
    DEBUG_PRINTF("WIFI Scan started\n");
  }
   
  //schedule scan_monitor_worker   
  scanning = true;

  scan_monitor_worker.do_work = scan_monitor_worker_fn;
  scan_monitor_worker.user_data = 0;
  async_context_add_at_time_worker_in_ms(cyw43_arch_async_context(), &scan_monitor_worker, SCAN_MONITOR_INTERVAL_MS);
  
}

static void scan_monitor_worker_fn(__unused async_context_t *context, async_at_time_worker_t *worker) {
  if (cyw43_wifi_scan_active(&cyw43_state)) {
    //scan is still running
    //schedule next run
    async_context_add_at_time_worker_in_ms(cyw43_arch_async_context(), &scan_monitor_worker, SCAN_MONITOR_INTERVAL_MS);
    return;
  } else {
    DEBUG_PRINTF("WIFI Scan Completed\n");
    scanning = false;
    if (target_ssid_found) {
      DEBUG_PRINTF("Configured SSID is found. Posting EVENT_SSID_FOUND\n");
      struct ipc_message_t msg = {.command = EVENT_SSID_FOUND, .data = 0};
      ipc_queue_push_timeout_us(&msg, 10);
    }
    //schedule next scan
    if (!IsWifiConnected()) {
      StartWifiScanIn_ms(INTERVAL_BETWEEN_SCANS_MS);
    } else {
      DEBUG_PRINTF("WIFI is connected(). Don't schedule a new wifi scan.");
    }
  }
}


static void StartWifiScanIn_ms(const uint32_t delay_ms) {
  //remove any existing startScanWorker
  async_context_remove_at_time_worker(cyw43_arch_async_context(), &start_scan_worker);
  
  //schedule a new startScanWorker
  start_scan_worker.do_work = start_scan_worker_fn;
  start_scan_worker.user_data = 0;
  async_context_add_at_time_worker_in_ms(cyw43_arch_async_context(), &start_scan_worker, delay_ms);
}



void WifiScanServiceEventHandler(const uint32_t event, const uint32_t event_data) {
  switch(event) {
    case EVENT_JUST_CONNECTED:
      //If no WIFI scan is in progress. remove start_scan_worker to stop next WIFI scan.
      //If a scan is running, do nothing. scan_monitor_worker_fn() will not schedule next scan if WIFI is connected. 
      if (!scanning) async_context_remove_at_time_worker(cyw43_arch_async_context(), &start_scan_worker);
      break;
    case EVENT_JUST_DISCONNECTED:
      DEBUG_PRINTF("Wifi just disconnected. Start WIFI scan in %dms\n",DELAY_AFTER_DISCONNECTED);
      StartWifiScanIn_ms(DELAY_AFTER_DISCONNECTED);
      break;
  }
}

#endif

//It takes 630ms to finish




