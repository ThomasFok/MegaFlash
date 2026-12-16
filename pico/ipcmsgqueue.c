#include "pico/stdlib.h"
#include "ipcmsgqueue.h"
#include <stdatomic.h>

/////////////////////////////////////////////////////////////////////
//
// Inter-Core Message Queue
// The multicore hardware fifo can only send one 32-bit word, which is
// too limited.  This ring queue replaces the fifo for sending commands
// from core 1 (busloop/cmdhander) to core 0 (WIFI/network).
//
// The hardware FIFO can only send message to another CPU core. But
// this software queue can send message between tasks and service on
// the same core (core 1).
//
/////////////////////////////////////////////////////////////////////


#define QUEUESIZE	8

static struct ipc_message_t buffer[QUEUESIZE];
static uint32_t head = 0;
static uint32_t tail = 0;
static atomic_uint count = 0; //number of items in the queue

////////////////////////////////////////////////////////////////////
//
// Internal helper functions
//
////////////////////////////////////////////////////////////////////

static inline bool ipc_queue_is_full() {
	return (count == QUEUESIZE);
}

static inline bool ipc_queue_is_empty() {
	return (count == 0);
}

static void ipc_queue_push(const struct ipc_message_t* src) {
  assert(!ipc_queue_is_full());

	++count; //atomic
	buffer[head] = *src;
	head = (head + 1) % QUEUESIZE;
}

static void ipc_queue_pop(struct ipc_message_t* dest) {
  assert(!ipc_queue_is_empty());

	*dest = buffer[tail];
	tail = (tail + 1) % QUEUESIZE;
	--count; //atomic
}

////////////////////////////////////////////////////////////////////
//
// Exported Functions
//
////////////////////////////////////////////////////////////////////

 void ipc_queue_push_blocking(const struct ipc_message_t* src) {
  while(ipc_queue_is_full()) {
    tight_loop_contents();
  }
  ipc_queue_push(src);
}


bool ipc_queue_push_timeout_us(const struct ipc_message_t *src,const uint64_t timeout_us) {
  absolute_time_t end_time = make_timeout_time_us(timeout_us);
  while(ipc_queue_is_full()) {
    tight_loop_contents();
    if (time_reached(end_time)) return false;
  }

  ipc_queue_push(src);
  return true;
}

void ipc_queue_pop_blocking(struct ipc_message_t* dest) {
  while(ipc_queue_is_empty()) {
    tight_loop_contents();
  }
  ipc_queue_pop(dest);
}


bool ipc_queue_pop_timeout_us(const uint64_t timeout_us, struct ipc_message_t *dest) {
  absolute_time_t end_time = make_timeout_time_us(timeout_us);
  while(ipc_queue_is_empty()) {
    tight_loop_contents();
    if (time_reached(end_time)) return false;
  }

  ipc_queue_pop(dest);
  return true;
}
