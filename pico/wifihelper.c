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
  
  //WifiConnectionConnect() will panic if not running on native core
  if (get_core_num() != NATIVE_CORE) {
    assert(0);
    return;
  }
  
  //Try to connect to WIFI if WIFI is configured
  if (IsSSIDConfigured()) WifiConnectionConnect(GetSSID(),GetWPAKey());
}

/**
 *  \brief IPC Implementation of ReconnectWifi
 *  
 *  \param [out] completed Pointer to bool to tell another core the operation has completed
 *  
 *  \details Read the note in ReconnectWifiIfDown() for more information
 */
void ReconnectWifi_IPC(atomic_bool* completed) {
  assert(get_core_num() == NATIVE_CORE);
  ReconnectWifi();
  *completed = true;
}


/**
 *  \brief Reconnect to WIFI if WIFI is currently disconnected.
 *  
 *  \details WIFI is connected at power on. But the WIFI connection may drop later on.
 *  This function makes its best effort to re-connect the WIFI but it does not guarantee
 *  WIFI is connected.
 */
void ReconnectWifiIfDown() {
  //return if WIFI is currently up.
  if (IsWifiConnected()) {
    TRACE_PRINTF("ReconnectWifiIfDown() WIFI is up. return immediately.\n");
    return;
  }
  
  //Try to connect to WIFI by calling ReconnectWifi().
  //However, WifiConnectionConnect() uses cyw43_arch_poll() API call. cyw43_arch_poll()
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
    //Don't proceed the IPC command. Simply do nothing and return
    if (IsUDPTaskRunning()) {
      WARN_PRINTF("ReconnectWifiIfDown(): Another core is running a UDPTask. Skip the IPC command\n");
      return;
    }
    
    //Ask another core to perform the task
    struct IpcMsg msg;
    atomic_bool completed;
    completed = false;
    msg.command = IPCCMD_ENSUREWIFI;
    msg.data = (uint32_t)&completed;  //Pointer to bool completed to indicate completion of the IPC command
    const bool pushed = multicore_fifo_push_timeout_us((uint32_t)&msg,10);
    if (!pushed) {
      WARN_PRINTF("ReconnectWifiIfDown(): multicore FIFO is full. Skip the IPC command\n");
      return;
    }
   
    //wait until the task is completed
    while (completed == false) {
      tight_loop_contents();
    }   
    TRACE_PRINTF("ReconnectWifiIfDown() completed.\n");
  }
}


