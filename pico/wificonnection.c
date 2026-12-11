#include <stdatomic.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/async_context_poll.h"
#include "lwip/dns.h"
#include "wificonnection.h"
#include "misc.h"
#include "debug.h"
#include "uthernet2_net.h"

/////////////////////////////////////////////////////////////////////
//
// CYW43 initialization and WIFI connection
//
/////////////////////////////////////////////////////////////////////


//
//Constants
//
static const int WIFI_MAX_ATTEMPT = 3;

//
//Global Variables
//
static uint32_t last_wifi_country = CYW43_COUNTRY_WORLDWIDE;
static bool hasInitedCyw43 = false;
static bool wifiConnected = false;
static atomic_bool abortRequested = false;
static async_context_poll_t async_ctx;



/**
 *  \brief Initialize CYW43 Library
 *  
 *  \param [in] WIFI_COUNTRY Country Code (see CYW43_COUNTRY_)
 *  
 *  \details This function can be called multiple times. Subsequent calls have no effect.
 *  cyw43_arch_deinit() destorys its async context. A custom context is used so that our
 *  workers can survive after cyw43_deinit();
 */
static void InitCyw43(const uint32_t wifi_country) {
  if (!CheckPicoW()) return;
  
  TRACE_PRINTF("InitCyw43()\n");
  if (!hasInitedCyw43) {
    last_wifi_country = wifi_country; //save wifi_country
    hasInitedCyw43 = true;
    cyw43_arch_set_async_context(&async_ctx.core); //must be called before cyw43_arch_init()
    cyw43_arch_init_with_country(wifi_country);
    cyw43_arch_enable_sta_mode();  
  }
}

/**
 *  \brief Deinit CYW43 Library
 *  
 *  \details Disconnect any active WIFI connection and deinit CYW43 library.
 *  cyw43_arch_deinit() removes all its workers from async context.
 */
static void DeinitCyw43() {
  if (hasInitedCyw43) {
    //Disconnect WIFI
    TRACE_PRINTF("Disconnecting WIFI\n");
    cyw43_arch_disable_sta_mode();  //Disconnect any WIFI Connection
    wifiConnected = false;
    TurnWifiLedOff();
    
    TRACE_PRINTF("cyw43_arch_deinit()\n");
    cyw43_arch_deinit();    
    hasInitedCyw43 = false;
  }
}

/**
 *  \brief Deinit and then Init CYW43 library
 *  
 *  \details CYW43 Library will go crazy if we keep on connecting and disconnecting WIFI
 *  deinit then re-init the library seems to fix the problem.
 */
static void ReinitCyw43() {
  DeinitCyw43();
  InitCyw43(last_wifi_country);
}

void InitWifiConnection(const uint32_t wifi_country) {
    async_context_poll_init_with_defaults(&async_ctx);
    InitCyw43(wifi_country);
}

/**
 *  \brief Turn on LED on Pico Board
 *  
 *  \details Turn on LED on Pico Board
 */
void TurnWifiLedOn() {
  if (hasInitedCyw43) cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN,1); //Turn on LED
}

/**
 *  \brief Turn off LED on Pico Board
 *  
 *  \details Turn off LED on Pico Board
 */
void TurnWifiLedOff() {
  if (hasInitedCyw43) cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN,0); //Turn off LED
}

/**
 *  \brief Replacement of cyw43_arch_wifi_connect_timeout_ms()
 *  
 *  \param [in] ssid ssid string
 *  \param [in] pw WPA key string
 *  \param [in] auth Authentication Type
 *  \param [in] Connection Timeout in ms
 *  \param [out] Set to true if the connection is aborted by abortRequested flag
 *  
 *  \return Return PICO_OK if connection is successful.
 *  
 *  \details This function is modified from cyw43_arch_wifi_connect_timeout_ms()
 *  The original function fails to report CYW43_LINK_NONET
 */
static int wifi_connect_timeout_ms(const char *ssid, const char *pw, uint32_t auth, uint32_t timeout_ms,bool* aborted_out) {
  const absolute_time_t timeout = make_timeout_time_ms(timeout_ms);

  int err = cyw43_arch_wifi_connect_bssid_async(ssid, NULL, pw, auth);
  if (err) return err;

  int status = CYW43_LINK_UP + 1;
  while(status >= 0 && status != CYW43_LINK_UP) {
      int new_status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
      if (new_status != status) {
          status = new_status;
          DEBUG_PRINTF("connect status: %d\n", status);
      }
      
      if (status <0) {
        break; //error occured. stop waiting
      }        
      
      if (time_reached(timeout)) {
          return PICO_ERROR_TIMEOUT;  //-2
      }
      
      if (abortRequested) {
        INFO_PRINTF("Aborted in wifi_connect_timeout_ms()\n"); 
        *aborted_out = true;
        return PICO_ERROR_CONNECT_FAILED;
      }
      
      cyw43_arch_poll();
      
      /* Keep the Uthernet II serviced. This loop can run for 15 seconds. */
      //replacement of cyw43_arch_wait_for_work_until()
      //Call U2_Net_ServicePoll() and wait at most 2ms
      //to keep the Uthernet II serviced.
      U2_Net_WaitForWork(timeout);
  }
  
  if (status == CYW43_LINK_UP) {
      return PICO_OK; // success
  } else if (status == CYW43_LINK_BADAUTH) {
      INFO_PRINTF("WIFI Connect Error: BADAUTH !!!!!!!!!!!\n");
      return PICO_ERROR_BADAUTH;    //-7
  } else {
      return PICO_ERROR_CONNECT_FAILED;
  }
}

/**
 *  \brief Abort ongoing WIFI connection
 *  
 *  \details Called by another core to abort an ongoing connection
 */
void WifiConnectionRequestAbort() {
  abortRequested = true;
}


/**
 *  \brief WifiConnectionConnect() implementation
 *  
 *  \param [in] ssid WIFI SSID
 *  \param [in] wpakey WIFI Authentication Key
 *  \return ERR_NONE if WIFI is connected. Otherwise, error code asctime
 *  defined in enum WifiConnectionError
 *  
 *  \details This function is originally a member function of CUDPTask. To implement Uthernet-II emulation,
 *  this function becomes a separate C function so that Uthernet-II code can also call it.
 */
static enum WifiConnectionError WifiConnectionConnectImpl(const char* ssid, const char* wpakey) {
  int errorcode, link_status;
  uint32_t delay;
  int attempt=0;  
  
  //Reset abortRequest flag
  abortRequested = false;
    
  //Already connected?
  if (cyw43_tcpip_link_status(&cyw43_state,CYW43_ITF_STA )==CYW43_LINK_UP) {
    assert(wifiConnected);
    return ERR_NONE;
  } else {
    //Have we connected to WIFI before?
    if (wifiConnected) {
      //Previous WIFI connection is dropped. Reset CYW43 before re-connect WIFI
      DEBUG_PRINTF("Resetting CYW43 and reconnect to WIFI\n");
      ReinitCyw43();
      TurnWifiLedOn();
    }
  }

  //If SSID is empty, don't proceed
  if (ssid[0]=='\0') {
    INFO_PRINTF("SSID not set\n");
    return ERR_SSIDNOTSET;
  } else {
    DEBUG_PRINTF("SSID=%s\n",ssid);  
  }
  
  //If wpakey is empty, use CYW43_AUTH_OPEN
  uint32_t authType;
  if (wpakey[0]=='\0') {
    authType = CYW43_AUTH_OPEN;
    DEBUG_PRINTF("WPA Key is empty. Using CYW43_AUTH_OPEN\n");
  } else{
    authType = CYW43_AUTH_WPA3_WPA2_AES_PSK;
  }  
  
  //Try to connect
  do {
    DEBUG_PRINTF("\nConnecting to Wifi Attempt:#%d\n",attempt+1);
    
    bool aborted = false;
    errorcode = wifi_connect_timeout_ms(ssid, wpakey, authType, 15000,&aborted);

    //wifi_connect_timeout_ms() aborted by abortRequested flag?
    if (aborted) {
      abortRequested = false;
      return ERR_ABORTED;
    }
    
    link_status = cyw43_tcpip_link_status (&cyw43_state, CYW43_ITF_STA);
    DEBUG_PRINTF("link_status=%d\n",link_status);
    
    if (errorcode ==0 && link_status==CYW43_LINK_UP) {
      DEBUG_PRINTF("WIFI connected\n");
      DEBUG_PRINTF("IP address: %s\n", ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])));
      DEBUG_PRINTF("Gateway: %s\n", ip4addr_ntoa(netif_ip4_gw(&cyw43_state.netif[CYW43_ITF_STA])));      
      DEBUG_PRINTF("Netmask: %s\n", ip4addr_ntoa(netif_ip4_netmask(&cyw43_state.netif[CYW43_ITF_STA])));      
      DEBUG_PRINTF("DNS Server: %s\n", ip4addr_ntoa(dns_getserver(0)));
           
      TurnWifiLedOn();
      return ERR_NONE;  //success
    } else {
      DEBUG_PRINTF("wifi_connect errorcode = %d\n",errorcode);
    }
    
    //Delay between retries varies. 
    if (attempt ==0) delay = 1000;
    else delay = 15000;
    ++attempt;
    
    if (attempt<WIFI_MAX_ATTEMPT) {
      DEBUG_PRINTF("Delaying %d\n",delay);
      absolute_time_t until = make_timeout_time_ms(delay);
      
      do {
        sleep_ms(1);
        U2_Net_ServicePoll(); 
        cyw43_arch_poll();
        if (abortRequested) {
          INFO_PRINTF("WifiConnectionConnect() aborted during delay between connection attempts\n");
          abortRequested = false;
          return ERR_ABORTED;
        }
      }while(!time_reached(until));
    }

  }while(attempt<WIFI_MAX_ATTEMPT);


  //Test Result:
  //On TP-Link TL-WR741 Router
  //If AuthType is incorrect, CYW43_LINK_FAIL is returned. 
  //If WPA Key is incorrect, CYW43_LINK_BADAUTH is returned.
  //If DHCP is disabled, CYW43_LINK_NOIP is returned.
  //
  //On Asus RT-AC59U V2
  //If AuthType is incorrect, CYW43_LINK_FAIL is returned. 
  //If WPA Key is incorrect, it does not constantly return CYW43_LINK_BADAUTH.
  //In most cases, it returns CYW43_LINK_JOIN, occasionally CYW43_LINK_BADAUTH.
  //If DHCP is disabled, CYW43_LINK_NOIP is returned.  
  //
  //So, we map CYW43_LINK_BADAUTH, CYW43_LINK_JOIN and CYW43_LINK_FAIL to ERRBADAUTH

  if (link_status == CYW43_LINK_NONET) {
    return ERR_NONET;
  } else if (link_status == CYW43_LINK_BADAUTH || link_status == CYW43_LINK_JOIN || link_status == CYW43_LINK_FAIL) {
    return ERR_BADAUTH;
  } else if (link_status == CYW43_LINK_NOIP) {
    return ERR_NOIP;
  } 

  //WIFI Not connected due to other reasons
  return ERR_WIFINOTCONNECTED;
}

/* For reference
#define CYW43_LINK_DOWN         (0)     ///< link is down
#define CYW43_LINK_JOIN         (1)     ///< Connected to wifi
#define CYW43_LINK_NOIP         (2)     ///< Connected to wifi, but no IP address
#define CYW43_LINK_UP           (3)     ///< Connect to wifi with an IP address
#define CYW43_LINK_FAIL         (-1)    ///< Connection failed
#define CYW43_LINK_NONET        (-2)    ///< No matching SSID found (could be out of range, or down)
#define CYW43_LINK_BADAUTH      (-3)    ///< Authenticatation failure
*/


/**
 *  \brief Connect to WIFI network
 *  
 *  \param [in] ssid WIFI SSID
 *  \param [in] wpakey WIFI Authentication Key
 *  \return ERR_NONE if WIFI is connected. Otherwise, error code asctime
 *  defined in enum WifiConnectionError
 *  
 *  \details This is a wrapper function of WifiConnectionConnectImpl. It turns WIFI LED on
 *  to indicate WIFI is being connected. After calling WifiConnectionConnectImpl(), it sets
 *  wifiConnected to true if WIFI is connected. Otherwise, it sets wifiConnected to false
 *  and turn off WIFI LED.
 */
enum WifiConnectionError WifiConnectionConnect(const char* ssid, const char* wpakey) {
  TurnWifiLedOn();
  enum WifiConnectionError result = WifiConnectionConnectImpl(ssid, wpakey);
  if (result == ERR_NONE) wifiConnected = true;
  else {
    wifiConnected = false;
    TurnWifiLedOff();
  }
}