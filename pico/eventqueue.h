#ifndef _EVENTQUEUE_H
#define _EVENTQUEUE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

//
// Event Types
//
typedef enum {
  EVENT_JUST_CONNECTED,
  EVENT_JUST_DISCONNECTED,
  EVENT_CONNECTION_FAILED,  //An attempt to connect WIFI has failed.
  EVENT_SSID_FOUND,
  
  EVENT_RUN_WIFITEST,
  EVENT_RUN_TFTP,
  EVENT_RUN_U2_ENSUREWIFI,   //Ask core 0 to run U2_EnsureWifi_Blocking() function
  EVENT_NTPENABLED_CHANGED,  //Tell core 0 NTP Enabled user configuration is changed.
  EVENT_WIFISETTING_CHANGED, //Tell core 0 WIFI Setting user configuration is changed.
} EventType_t;


struct event_t {
	uint32_t type;
	uint32_t data;
};

#ifndef COGS
//Regular Build
void InitEventQueue();
bool event_queue_push_timeout_us(const struct event_t *src,const uint64_t timeout_us);
void event_queue_pop_blocking(struct event_t* dest);
bool event_queue_pop_timeout_us(const uint64_t timeout_us, struct event_t *dest);
#else
//CoGS Build - No Op functions
inline void InitEventQueue() {}
inline bool event_queue_push_timeout_us(const struct event_t *src,const uint64_t timeout_us) {return false;}
inline void event_queue_pop_blocking(struct event_t* dest) {}
inline bool event_queue_pop_timeout_us(const uint64_t timeout_us, struct event_t *dest) {return false;} 
#endif


#ifdef __cplusplus
}
#endif

#endif
