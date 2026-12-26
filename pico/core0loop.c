#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "core0loop.h"
#include "misc.h"
#include "debug.h"
#include "eventqueue.h"
#include "network.h"
#include "wificonnection.h"
#include "wifihelper.h"
#include "wifiscannerservice.h"
#include "rtc.h"
#include "ntpservice.h"
#include "userconfig.h"
#include "u2/uthernet2.h"
#include "u2/uthernet2_net.h"
#include "u2/u2_monitor.h"
#include "u2/u2_busaudit.h"


/////////////////////////////////////////////////////////////////////
//
// Main Execution Loop of Core 0
//
/////////////////////////////////////////////////////////////////////

//
// Function Prototypes
//
static void Core0LoopPico();
static void Core0LoopPicoW();
static void WifiConnectCallback(enum WifiConnectionError error,uint32_t userdata);
static void DispatchEvent(const struct event_t* event);

/**
 *  \brief Entry of Core0Loop
 *  
 *  \details Dispatch to Core0LoopPicoW() or Core0LoopPico()
 */
void Core0Loop() {
  if (CheckPicoW()) Core0LoopPicoW(); //no return
  else              Core0LoopPico();  //no return
  
  /* unreachable */
  assert(0);
}

/**
 *  \brief Core0Loop for Non-W Pico Board
 *  
 *  \details Currently, core 0 is only responsible for network related tasks.
 *  Without WIFI, core 0 has nothing to do. It keeps draining the event queue
 *  to avoid blocking another core.
 */
static void Core0LoopPico() {
  struct event_t event;
  while(true) {
    event_queue_pop_blocking(&event);
  }
}



/**
 *  \brief Core0Loop for Pico W Board
 *  
 *  \details Connect to WIFI if WIFI is configured. Then, run a loop
 *  to serve Uthernet II and event handlers
 */
static void Core0LoopPicoW() {
  //Initialize CYW43 library and NTP Service
  InitWifiConnection(CYW43_COUNTRY_WORLDWIDE); 

  //Connect to WIFI if WIFI is configured
  if (IsSSIDConfigured()) {
    const bool async = WIFI_Connect_Async(&WifiConnectCallback, 0/*user data*/);
    if (!async) {
      INFO_PRINTF("Core0LoopPicoW(): Failed to connect to WIFI. err = %d\n", WIFI_GetError());
    }
  } else {
    TRACE_PRINTF("SSID Not Configured. Not connecting to WIFI\n");
  }
  
  //Initialize NTP Service
  InitNtpService(GetNTPClientEnabled());
  
  //Run a tight loop to do all kinds of tasks/works.
  while(true) {
    //Uthernet II
    U2_Net_Poll();
    U2_MonPollFlush();  //For debug. No-op in release build
    
    //Event Queue
    struct event_t event;
    if (event_queue_pop_timeout_us(0, &event)) {
      DispatchEvent(&event);
    }
  }
  
  /* unreachable */
  assert(0);
}

/**
 *  \brief Callback function for WIFI_Connect_Async()
 *  
 *  \param [in] error Error code (enum WifiConnectionError)
 *  \param [in] userdata Not used
 *  
 *  \details If error, show error message to UART in Debug build
 */
static void WifiConnectCallback(enum WifiConnectionError error,uint32_t userdata){
  if (error != WIFI_ERR_CONNECTED) {
    WARN_PRINTF("WifiConnectCallback(): Failed to connect to WIFI. err = %d\n", error);
  } 
}


/**
 *  \brief Dispatch and handle events
 *  
 *  \param [in] event Pointer to event_t
 *  
 *  \details Handle the event. Don't return until the handlers finish.
 *  
 *  TestWifi() and ExecuteTFTP() do not return until the task finishes.
 *  They block event queue processing but not async context worker.
 */
static void DispatchEvent(const struct event_t* event) {
  //These events are related to one single handler
  switch(event->type) {
    case EVENT_RUN_WIFITEST:
      TestWifi((TestResult_t*)event->data);
      return;
    case EVENT_RUN_TFTP:
      ExecuteTFTP(event->data /*taskid*/);
      return;
    case EVENT_RUN_U2_ENSUREWIFI:
      U2_EnsureWifi_Async(event->data);
      return;
    default:
      break;
  }

  //These Handlers response to multiple events.
  //Pass all unhandled events to these handler.
  WifiScanServiceEventHandler(event->type, event->data);
  WifiReconnectServiceEventHandler(event->type, event->data);
  NtpServiceEventHandler(event->type, event->data);
}







