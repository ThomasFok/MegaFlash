#ifndef _IPC_H
#define _IPC_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  IPCCMD_WIFITEST,
  IPCCMD_TFTP,
  IPCCMD_RECONNECTWIFI,
  IPCCMD_SETNTPENABLED, //Tell core 0 NTP Enabled user configuration is changed.
} IpcCmd;


struct IpcMsg {
  uint32_t command;
  uint32_t data;
};

#ifdef __cplusplus
}
#endif

#endif
