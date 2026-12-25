#ifndef _WIFI_HELPER_H
#define _WIFI_HELPER_H

#ifdef __cplusplus
extern "C" {
#endif


void U2_EnsureWifi_CmdCore_Blocking();
void U2_EnsureWifi_Blocking(const uint32_t event_data);
void U2_EnsureWifi_Async(const uint32_t event_data);


#ifdef __cplusplus
}
#endif

#endif