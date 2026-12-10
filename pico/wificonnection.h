#ifndef _WIFI_CONNECTION_H
#define _WIFI_CONNECTION_H

#ifdef __cplusplus
extern "C" {
#endif

//Return code of ConnectWifi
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

void InitCyw43(const uint32_t WIFI_COUNTRY);
void DeinitCyw43(); 

void TurnWifiLedOn();
void TurnWifiLedOff();

void WifiConnectionRequestAbort();
enum WifiConnectionError WifiConnectionConnect(const char* ssid, const char* wpakey);


#ifdef __cplusplus
}
#endif

#endif