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
  
  //ConnectToWifiBlocking() will panic if not running on native core
  if (get_core_num() != NATIVE_CORE) {
    assert(0);
    return;
  }
  
  //Try to connect to WIFI if WIFI is configured
  if (IsSSIDConfigured()) ConnectToWifiBlocking(GetSSID(),GetWPAKey(),WIFICONN_NORETRY);
}

 /**
 *  \brief IPC Implementation of ReconnectWifi
 *  
 *  \param [in] ipcMsgData Payload of IPC Msg
 *  
 *  \details Read the note in ReconnectWifiIfDownBlocking() for more information
 */
void ReconnectWifi_IPC(const uint32_t ipcMsgData) {
  assert(get_core_num() == NATIVE_CORE);
  atomic_bool* completed = (atomic_bool*)(ipcMsgData);
  
  ReconnectWifi();
  *completed = true;
}


/**
 *  \brief Explicitly reqeust to reconnect to WIFI if WIFI is currently disconnected.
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
      WARN_PRINTF("ReconnectWifiIfDownBlocking(): Another core is running a UDPTask. Skip the IPC command\n");
      return;
    }
    
    //Ask another core to perform the task
    struct IpcMsg msg;
    atomic_bool completed;
    completed = false;
    msg.command = IPCCMD_ENSUREWIFI;
    msg.data = (uint32_t)&completed;  //Pointer to atomic_bool completed to indicate completion of the IPC command
    const bool pushed = multicore_fifo_push_timeout_us((uint32_t)&msg,10);
    if (!pushed) {
      WARN_PRINTF("ReconnectWifiIfDownBlocking(): multicore FIFO is full. Skip the IPC command\n");
      return;
    }
   
    //wait until the task is completed
    while (completed == false) {
      tight_loop_contents();
    }   
    TRACE_PRINTF("ReconnectWifiIfDownBlocking() completed.\n");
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







