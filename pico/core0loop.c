#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "core0loop.h"
#include "misc.h"
#include "debug.h"
#include "ipc.h"
#include "network.h"
#include "wificonnection.h"
#include "wifihelper.h"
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
static void DispatchIpc(const uint32_t param);


//cmdhandler.c can set updateNTPNow to true
//Note: NTP is currently not implemented.
volatile bool updateNTPNow = false;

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
static void Core0LoopPicoW() {
  //Initialize CYW43 library
  InitWifiConnection(CYW43_COUNTRY_WORLDWIDE); 
  lwip_net_access_init();
  
  //Connect to WIFI if WIFI is configured
  if (IsSSIDConfigured()) {
    const enum WifiConnectionError err = WifiConnectionConnect(GetSSID(),GetWPAKey());
    if (err != ERR_NONE) INFO_PRINTF("Failed to connect to WIFI. err = %d\n", err);
  } else {
    TRACE_PRINTF("SSID Not Configured. Not connecting to WIFI\n");
  }
  
  //Serve Uthernet II and IPC commands from another core
  while(true) {
    //Uthernet II
    U2_Net_Poll();
    U2_MonPollFlush();  //For debug. No-op in release build
    
    //IPC Command from another core
    uint32_t param;
    while (multicore_fifo_pop_timeout_us(0, &param)) {
      DispatchIpc(param);
    }
  }
  
  /* unreachable */
  assert(0);
}

/**
 *  \brief Dispatch and execute IPC commands
 *  
 *  \param [in] param Payload of IPC message
 *  
 *  \details Execute IPC command. Does not return until
 *  the command finishes.  
 *  
 *  For WifiTest and TFTP tasks, both of them are executed from Control Panel
 *  and no Apple program can access Uthernet II at the same time. So, it is
 *  ok to not serve Uthernet II  while executing the IPC command.
 *  
 *  For EnsureWifi, all network access will fail anyway if WIFI is not connected
 *  So, it is also ok not to serve the Uthernet while execute IPCCMD_ENSUREWIFI command.
 *  
 */
static void DispatchIpc(const uint32_t param) {
  struct IpcMsg* msg = (struct IpcMsg*)param;
  switch(msg->command) {
    case IPCCMD_WIFITEST:
      lwip_net_access_begin();
      TestWifi((TestResult_t*)msg->data);
      lwip_net_access_end();
      break;
    case IPCCMD_TFTP:
      lwip_net_access_begin();
      ExecuteTFTP(msg->data /*taskid*/);
      lwip_net_access_end();
      break;
    case IPCCMD_ENSUREWIFI:
      lwip_net_access_begin();
      ReconnectWifi_IPC((atomic_bool*)(msg->data));
      lwip_net_access_end();
      break;
    default:
      assert(0);  //unknown command
  }
}




