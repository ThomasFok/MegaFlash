#include <stdatomic.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "wificonnection.h"
#include "wifihelper.h"
#include "misc.h"
#include "debug.h"
#include "userconfig.h"
#include "eventqueue.h"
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
static void ReconnectWifiBlocking() {
  //return if WIFI is already connected and up.
  if (IsWifiConnected()) return;
  
  //WIFI_Connect_Blocking() will panic if not running on native core
  if (get_core_num() != NATIVE_CORE) {
    assert(0);
    return;
  }
  
  //Try to connect to WIFI if WIFI is configured
  if (IsSSIDConfigured()) WIFI_Connect_Blocking();
}

 /**
 *  \brief Event Implementation of ReconnectWifiBlocking
 *  
 *  \param [in] event_data Payload of event
 *  
 *  \details Read the note in ReconnectWifiIfDownBlocking() for more information
 */
void ReconnectWifiViaEventBlocking(const uint32_t event_data) {
  assert(get_core_num() == NATIVE_CORE);
  atomic_bool* completed = (atomic_bool*)(event_data);
  
  ReconnectWifiBlocking();
  if (completed!=NULL) *completed = true;
}


/**
 *  \brief Explicitly request to reconnect to WIFI if WIFI is currently disconnected.
 *  
 *  \details WIFI is connected at power on. But the WIFI connection may drop later on.
 *  This function makes its best effort to re-connect the WIFI but it does not guarantee
 *  WIFI is connected.
 *  This function is blocking and may take a few tens of seconds to complete.
 */
void ReconnectWifiIfDownBlocking() {
  //return if WIFI is currently up.
  if (IsWifiConnected()) {
    TRACE_PRINTF("ReconnectWifiIfDownBlocking() WIFI is up. return immediately.\n");
    return;
  }
  
  //Try to connect to WIFI by calling ReconnectWifiBlocking().
  //However, WIFI_Connect_Blocking() uses cyw43_arch_poll() API call. cyw43_arch_poll()
  //is tied to the CPU core that called cyw43_arch_init(). 
  //The CPU core which called cyw43_arch_init() is defined by NATIVE_CORE macro.
  //If this function is called on NATIVE_CORE, ReconnectWifiBlocking() can be
  //called directly. Otherwise, it must be called via event queue. It sends an event to
  //another core. Then, ReconnectWifiViaEventBlocking() is executed on another CPU core.
  //This function waits until another CPU core completes the operation.
  //
  if (get_core_num() == NATIVE_CORE) {
    INFO_PRINTF("ReconnectWifiBlocking() runs on native core\n");
    ReconnectWifiBlocking();
    return;
  } else {
    //Called via event queue
    INFO_PRINTF("ReconnectWifiBlocking() runs via event queue\n");
    
    //If a UDPTask is being executed, another core is busy and will not serve the new event
    //Don't proceed. Simply give up and return
    if (IsUDPTaskRunning()) {
      WARN_PRINTF("ReconnectWifiIfDownBlocking(): Another core is running a UDPTask. Skip the IPC command\n");
      return;
    }
    
    //Ask another core to perform the task
    atomic_bool completed = false;
    struct event_t event;
    event.type = EVENT_RUN_RECONNECTWIFI_CORE0;
    event.data = (uint32_t)&completed;  //Pointer to atomic_bool completed to indicate completion of the IPC command
    const bool pushed = event_queue_push_timeout_us(&event,10);
    
    if (!pushed) {
      WARN_PRINTF("ReconnectWifiIfDownBlocking(): event queue is full. Skip the event\n");
      return;
    }
   
    //wait until the task is completed
    while (completed == false) {
      tight_loop_contents();
    }   
    TRACE_PRINTF("ReconnectWifiIfDownBlocking() completed.\n");
  }
}





