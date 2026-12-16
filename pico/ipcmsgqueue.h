#ifndef _IPCMSGQUEUE_H
#define _IPCMSGQUEUE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ipc_message_t {
	uint32_t command;
	uint32_t data;
};

void ipc_queue_push_blocking(const struct ipc_message_t* src);
bool ipc_queue_push_timeout_us(const struct ipc_message_t *src,const uint64_t timeout_us);
void ipc_queue_pop_blocking(struct ipc_message_t* dest);
bool ipc_queue_pop_timeout_us(const uint64_t timeout_us, struct ipc_message_t *dest);
	


#ifdef __cplusplus
}
#endif

#endif
