#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "core0loop.h"
#include "misc.h"
#include "debug.h"
#include "ipc.h"
#include "network.h"
#include "wificonnection.h"
#include "uthernet2.h"
#include "uthernet2_net.h"
#include "u2_monitor.h"
#include "u2_busaudit.h"

/////////////////////////////////////////////////////////////////////
//
// Main Execution Loop of Core 0
//
/////////////////////////////////////////////////////////////////////

//cmdhandler.c can set updateNTPNow to true
volatile bool updateNTPNow = false;

static void PicoW_DispatchIpc(uint32_t param) {
  struct IpcMsg* msg = (struct IpcMsg*)param;
  if (msg->command == IPCCMD_WIFITEST) {
    TestWifi((TestResult_t*)msg->data);
  } else if (msg->command == IPCCMD_TFTP) {
    ExecuteTFTP(msg->data /*taskid*/);
  }
}

static void PicoW_ServiceU2(void) {
  U2_Net_Poll();
  U2_MonPollFlush();
  uint32_t param;
  while (multicore_fifo_pop_timeout_us(0, &param))
    PicoW_DispatchIpc(param);
}


//
//Use Core 0 to run background task such as TFTP or NTP Time sync
//
void Core0Loop() {
  const uint32_t NEXTUPDATE_SUCCESS = (24*60*60*1000);  //If last NTP update is successful, re-sync in 24hr
  const uint32_t NEXTUPDATE_FAILED  = (5*60*1000);      //If last NTP update failed, try again in 5 min
  absolute_time_t nextUpdateTime;
 
  //Initialize CYW43 library
  InitWifiConnection(CYW43_COUNTRY_WORLDWIDE); 
  
  if (CheckPicoW()) {
    do {
      /* Leave NTP alone while the Apple is using the Uthernet II window. */
      bool ntpForced = updateNTPNow;
      updateNTPNow = false;
      while (!ntpForced && U2_BusActiveRecently(60u * 1000u)) {
        PicoW_ServiceU2();
        ntpForced = updateNTPNow;
      }
      updateNTPNow = false;
      U2_MonPollFlush();
      int err = GetNetworkTime(); //Get current time from NTP Server
      DEBUG_PRINTF("GetNTP err=%d (%d=NETERR_NONE)\n",err,NETERR_NONE);
      if (err==NETERR_NONE) nextUpdateTime = make_timeout_time_ms(NEXTUPDATE_SUCCESS);
      else nextUpdateTime = make_timeout_time_ms(NEXTUPDATE_FAILED);

        do {
          PicoW_ServiceU2();
        } while (!time_reached(nextUpdateTime) && !updateNTPNow);

    } while(1);
  } else {
    //Not running on PicoW
    //Keep popping fifo queue to avoid blocking
    while(1) multicore_fifo_pop_blocking();
  }
}