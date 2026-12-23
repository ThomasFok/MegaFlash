#ifndef _NTPSERVICE_H
#define _NTPSERVICE_H

#ifdef __cplusplus
extern "C" {
#endif

void InitNtpService(const bool ntpEnabled);
void NtpServiceEventHandler(const uint32_t event_type, const uint32_t event_data);
const char* GetNTPServerHostname();

#ifdef __cplusplus
}
#endif

#endif