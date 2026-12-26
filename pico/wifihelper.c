#include <stdatomic.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "defines.h"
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


///////////////////////////////////////////////////////////
//
//Global Variables
//

///////////////////////////////////////////////////////////
//
//Function Prototypes
//


/**
 *  \brief Helper Function for Uthernet II code running on Command Core to connect
 *  to WIFI before opening socket.
 *  
 *  \details WIFI is connected at power on. But the WIFI connection may drop later on.
 *  This function makes its best effort to re-connect the WIFI but it does not guarantee
 *  WIFI is connected. 
 *  This function is blocking and may take a few tens of seconds to complete.
 *  Command Core have limited access to network functions. It requires event message
 *  to ask Network Core to do the actual job. Read the note below.
 * 
 */
void U2_EnsureWifi_CmdCore_Blocking() {
  //Should be called from Command Core Only.
  //Simply return on release build.
  if (get_core_num()!=COMMAND_CORE) {
    ERROR_PRINTF("U2_EnsureWifi_CmdCore_Blocking is not called from Command Core");
    assert(0);
    return;
  }

  //return if WIFI is currently up.
  if (IsWifiConnected()) {
    TRACE_PRINTF("U2_EnsureWifi_CmdCore_Blocking() WIFI is up. return immediately.\n");
    return;
  }
  
  //Try to connect to WIFI by calling WIFI_Connect_Async().
  //However, WIFI_Connect_Async() uses cyw43_arch_poll() API call. cyw43_arch_poll()
  //is tied to the CPU core that called cyw43_arch_init(). 
  //i.e. It can only be called from Network Core.
  //
  //This function call must be made via event queue. It sends an event to
  //Network Core. Then, U2_EnsureWifi_Async() is executed on Network Core.
  //This function waits until Network core completes the operation.
  //i.e. This function blocks Command Core but not Network Core.
  //
    
  //If a UDPTask is being executed, Network Core is busy and will not serve the new event
  //Don't proceed. Simply give up and return
  if (IsUDPTaskRunning()) {
    WARN_PRINTF("U2_EnsureWifi_CmdCore_Blocking(): Network core is running a UDPTask. Skip the event command\n");
    return;
  }
  
  //Ask another core to perform the task
  atomic_bool completed = false;
  struct event_t event;
  event.type = EVENT_RUN_U2_ENSUREWIFI;
  event.data = (uint32_t)&completed;  //Pointer to atomic_bool completed to indicate completion of the task
  const bool pushed = event_queue_push_timeout_us(&event,10);
  
  if (!pushed) {
    WARN_PRINTF("U2_EnsureWifi_CmdCore_Blocking(): event queue is full. Skip the event\n");
    return;
  }
  
  //wait until the task is completed
  while (completed == false) {
    tight_loop_contents();
  }   
  TRACE_PRINTF("U2_EnsureWifi_CmdCore_Blocking() completed.\n");
}

#if 0 /* Not Used*/
 /**
 *  \brief Event Implementation of WIFI_Connect_Blocking()
 *  
 *  \param [in] event_data Payload of event
 *  
 *  \details Read the note in U2_EnsureWifi_CmdCore_Blocking() for more information
 */
void U2_EnsureWifi_Blocking(const uint32_t event_data) {
  assert(get_core_num() == NETWORK_CORE);
  atomic_bool* completed = (atomic_bool*)(event_data);
  
  //Try to connect to WIFI if WIFI is configured
  if (IsSSIDConfigured()) WIFI_Connect_Blocking();

  if (completed!=NULL) *completed = true;
}
#endif

/**
 *  \brief Callback function of WIFI_Connect_Async()
 *  
 *  \param [in] error Wifi Connection Error Code
 *  \param [in] userdata Pointer to atomic_bool to signal the caller completion of WIFI connection
 *  
 *  \details U2_EnsureWifi_Async() starts WIFI connection asynchronously and signal the completion
 *  of WIFI connection via this callback function.
 */
void U2_EnsureWifi_Async_Callback(enum WifiConnectionError error,uint32_t userdata){
  TRACE_PRINTF("U2_EnsureWifi_Async_Callback() invoked error=%d userdata=%d\n",error,userdata);
  atomic_bool* completed = (atomic_bool*)(userdata);
  if (completed!=NULL) *completed = true;
}

 /**
 *  \brief Event Implementation of WIFI_Connect_Async()
 *  
 *  \param [in] event_data Payload of event
 *  
 *  \details Call WIFI_Connect_Async() to connect to WIFI. If error occurs and
 *  the async connection is not started. This function signals another core the operation 
 *  has compeleted by setting *completed to true.
 *  If the async connection is started, the callback function is responsible to
 *  signal another core.
 *  
 *  Read the note in U2_EnsureWifi_CmdCore_Blocking() for more information
 */
void U2_EnsureWifi_Async(const uint32_t event_data) {
  assert(get_core_num() == NETWORK_CORE);
  atomic_bool* completed = (atomic_bool*)(event_data);
  
  const bool async = WIFI_Connect_Async(&U2_EnsureWifi_Async_Callback,event_data);
  if (!async) {
    //no async connection started. The operation has completed.
    if (completed!=NULL) *completed = true;   
  } else {
    //Otherwise, the callback function is responsible to signal the end of connection.
    TRACE_PRINTF("U2_EnsureWifi_Async() async connection started\n");
  }
}



