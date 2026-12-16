#ifndef _NTPSERVICE_H
#define _NTPSERVICE_H

#ifdef __cplusplus
extern "C" {
#endif

//void InitNtpService();
void StartNTPService(const bool ntpEnabled);
const char* GetNTPServerHostname();

#ifdef __cplusplus
}
#endif

#endif