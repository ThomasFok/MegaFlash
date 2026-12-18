#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "core0loop.h"
#include "misc.h"
#include "debug.h"
#include "ipc.h"
#include "ipcmsgqueue.h"
#include "network.h"
#include "wificonnection.h"
#include "wifihelper.h"
#include "wifiscannerservice.h"
#include "rtc.h"
#include "ntpservice.h"
#include "userconfig.h"
#include "uthernet2.h"
#include "uthernet2_net.h"
#include "u2_monitor.h"
#include "u2_busaudit.h"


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
static void DispatchIpc(const struct ipc_message_t* msg);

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
 *  Without WIFI, core 0 has nothing to do. It keeps draining the multicore
 *  FIFO to avoid blocking another core.
 */
static void Core0LoopPico() {
  while(true) {
    multicore_fifo_pop_blocking();
  }
}

/**
 *  \brief Core0Loop for Pico W Board
 *  
 *  \details Connect to WIFI if WIFI is configured. Then, run a loop
 *  to serve Uthernet II and IPC command from another core.
 */
 void start_wifi_scan() ;
static void Core0LoopPicoW() {
  //Initialize CYW43 library and NTP Service
  InitWifiConnection(CYW43_COUNTRY_WORLDWIDE); 
   
  //Connect to WIFI if WIFI is configured
  if (IsSSIDConfigured()) {
    const enum WifiConnectionError err = ConnectToWifiBlocking(WIFICONN_RETRY);
    if (err != ERR_NONE) INFO_PRINTF("Failed to connect to WIFI. err = %d\n", err);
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
    
    //WIFI Connection
    //WifiConnectionPoll_Blocking();
    
    //IPC Commands
    struct ipc_message_t msg;
    if (ipc_queue_pop_timeout_us(0, &msg)) {
      DispatchIpc(&msg);
    }
  }
  
  /* unreachable */
  assert(0);
}

/**
 *  \brief Dispatch and execute IPC commands
 *  
 *  \param [in] msg Pointer to IPC message
 *  
 *  \details Execute IPC command. Does not return until
 *  the command finishes.  
 *  
 *  For WifiTest and TFTP tasks, both of them are executed from Control Panel
 *  and no Apple program can access Uthernet II at the same time. So, it is
 *  ok to not serve Uthernet II  while executing the IPC command.
 *  
 *  For ReconnectWifi, all network access will fail anyway if WIFI is not connected
 *  So, it is also ok not to serve the Uthernet while execute IPCCMD_RECONNECTWIFI command.
 *  
 */
static void DispatchIpc(const struct ipc_message_t* msg) {
  //These events are related to one single handler
  switch(msg->command) {
    case IPCCMD_WIFITEST:
      TestWifi((TestResult_t*)msg->data);
      return;
    case IPCCMD_TFTP:
      ExecuteTFTP(msg->data /*taskid*/);
      return;
    case IPCCMD_RECONNECTWIFI:
      ReconnectWifi_IPC(msg->data);
      return;
    case EVENT_SSID_FOUND:
      //Todo: Use WifiConnectionPoll_Blocking()
      ReconnectWifiIfDown_Blocking();
      return;
    default:
      break;
  }

  //These Handlers responses to multiple events.
  //Pass all unhandled events to these handler.
  WifiScanServiceEventHandler(msg->command, msg->data);
  NtpServiceEventHandler(msg->command, msg->data);
}







