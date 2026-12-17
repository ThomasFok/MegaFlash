#ifndef _WIFI_CONNECTION_H
#define _WIFI_CONNECTION_H

#ifdef __cplusplus
extern "C" {
#endif

//Return code of ConnectToWifiBlocking()
//see udptask.h
enum WifiConnectionError {
  ERR_NONE,             //WIFI is connected
  ERR_SSIDNOTSET,       //SSID string is empty
  ERR_NONET,            //No matching SSID
  ERR_BADAUTH,          //Authentication Problem
  ERR_NOIP,             //DHCP problem
  ERR_WIFINOTCONNECTED, //Other Problems
  ERR_ABORTED           //Aborted during delay between connection attempts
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

void InitWifiConnection(const uint32_t wifi_country);
enum WifiConnectionStatus GetWifiStatus();
bool IsWifiConnected();

void RequestAbortOngoingWifiConnection();
enum WifiConnectionError ConnectToWifiBlocking(const enum WifiConnectionRetry retry);

void ResetWifiConnectionPoll();
void WifiConnectionPoll_Blocking();


#ifdef __cplusplus
}
#endif

#endif