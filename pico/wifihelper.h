#ifndef _U2_HELPER_H
#define _U2_HELPER_H

#ifdef __cplusplus
extern "C" {
#endif



void ReconnectWifiIfDown();

//ReconnectWifi_IPC() is for C only because <stdatomic.h> is a C header file.
#ifndef __cplusplus
#include <stdatomic.h>
void ReconnectWifi_IPC(atomic_bool* completed);
#endif

void lwip_net_access_init();
void lwip_net_access_begin();
void lwip_net_access_end();


#ifdef __cplusplus
}
#endif

#endif