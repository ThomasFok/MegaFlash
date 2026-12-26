#ifndef _WIFI_CONNECTION_H
#define _WIFI_CONNECTION_H

#ifdef __cplusplus
extern "C" {
#endif

//Return code of WIFI_Connect_Blocking() and WIFI_GetError()
//see udptask.h
enum WifiConnectionError {
  WIFI_ERR_NONE,             //WIFI is connected
  WIFI_ERR_SSIDNOTSET,       //SSID string is empty
  WIFI_ERR_NONET,            //No matching SSID
  WIFI_ERR_BADAUTH,          //Authentication Problem
  WIFI_ERR_NOIP,             //DHCP problem
  WIFI_ERR_NOTCONNECTED,     //Other Problems
  WIFI_ERR_ABORTED,          //Aborted during delay between connection attempts
  WIFI_ERR_CONNECTING,       //Connecting to WIFI networks.
  
  //Alias of WIFI_ERR_NONE
  WIFI_ERR_CONNECTED=WIFI_ERR_NONE
};

enum WifiConnectionStatus {
  WIFI_DISCONNECTED,
  WIFI_CONNECTING,
  WIFI_CONNECTED
};

enum WifiConnectionRetry {
  WIFICONN_NORETRY,
  WIFICONN_RETRY
};

//Callback Function of WIFI_Connect_Async()
typedef void (*async_callback_t)(enum WifiConnectionError error,uint32_t userdata);

void InitWifiConnection(const uint32_t wifi_country);
enum WifiConnectionStatus WIFI_GetStatus();
enum WifiConnectionError WIFI_GetError();
bool WIFI_Connect_Async(async_callback_t async_callback,const uint32_t async_callback_userdata); 
bool WIFI_IsConnectAsyncActive();
enum WifiConnectionError WIFI_Connect_Blocking();
void WIFI_Disconnect();

bool IsWifiConnected();
void RequestAbortOngoingWifiConnection();

void WifiReconnectServiceEventHandler(const uint32_t event_type, const uint32_t event_data);


#ifdef __cplusplus
}
#endif

#endif