#ifndef _WIFI_HELPER_H
#define _WIFI_HELPER_H

#ifdef __cplusplus
extern "C" {
#endif

void WifiScanServiceEventHandler(const uint32_t event_type, const uint32_t event_data);

void ReconnectWifiIfDownBlocking();
void ReconnectWifiViaEventBlocking(const uint32_t ipcMsgData);

void lwip_net_access_init();
void lwip_net_access_begin();
void lwip_net_access_end();


#ifdef __cplusplus
}
#endif

#endif