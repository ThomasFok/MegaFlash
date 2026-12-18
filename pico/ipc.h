#ifndef _IPC_H
#define _IPC_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  EVENT_JUST_CONNECTED,
  EVENT_JUST_DISCONNECTED,
  EVENT_CONNECTION_FAILED,  //An attempt to connect WIFI has failed.
  EVENT_SSID_FOUND,
  
  
  IPCCMD_WIFITEST,
  IPCCMD_TFTP,
  IPCCMD_RECONNECTWIFI,
  EVENT_NTPENABLED_CHANGED, //Tell core 0 NTP Enabled user configuration is changed.
} IpcCmd;


#ifdef __cplusplus
}
#endif

#endif
