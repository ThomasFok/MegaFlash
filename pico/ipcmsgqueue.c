#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "ipcmsgqueue.h"
#include <stdatomic.h>

/////////////////////////////////////////////////////////////////////
//
// Inter-Process Message Queue
// The multicore hardware fifo can only send one 32-bit word.
// Two 32-bit words, command and data, are needed for our command system.
// So, this ring queue is developed to replace the hardware FIFIO.
//
// Unlike the hardware FIFO, both cores can push messages so that tasks
// from core 0 can comminucate with one another via the queue. So, this
// queue becomes multi-producers, single consumer.

// The ipc_queue_push_timeout_us() is protected by critical section and
// there is no ipc_queue_push_blocking() function to avoid dead lock.
//
/////////////////////////////////////////////////////////////////////


#define QUEUESIZE	8

static struct ipc_message_t buffer[QUEUESIZE];
static uint32_t head = 0;
static uint32_t tail = 0;
static atomic_uint count = 0; //number of items in the queue

static critical_section_t cs_producer; 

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
  assert(src);

	++count; //atomic
	buffer[head] = *src;
	head = (head + 1) % QUEUESIZE;
}

static void ipc_queue_pop(struct ipc_message_t* dest) {
  assert(!ipc_queue_is_empty());
  assert(dest);

	*dest = buffer[tail];
	tail = (tail + 1) % QUEUESIZE;
	--count; //atomic
}

////////////////////////////////////////////////////////////////////
//
// Exported Functions
//
////////////////////////////////////////////////////////////////////

/**
 *  \brief Initialize IPC Message Queue
 *  
 *  \details Initialize the cs_producer critical section
 */
void InitIpcMsgQueue() {
  assert(!critical_section_is_initialized(&cs_producer));
  critical_section_init(&cs_producer);
}

/**
 *  \brief Push a message to the queue with timeout
 *  
 *  \param [in] src Pointer to message to be pushed
 *  \param [in] timeout_us Timeout in us
 *  \return =true if the message is pushed to the queue
 *  
 *  \details Both cores can push message. Critical section is needed
 *  to avoid both cores pushing message at the same time.
 */
bool ipc_queue_push_timeout_us(const struct ipc_message_t *src,const uint64_t timeout_us) {
  const absolute_time_t end_time = make_timeout_time_us(timeout_us);
  bool timeout = false;

  critical_section_enter_blocking(&cs_producer);
  while(ipc_queue_is_full()) {
    tight_loop_contents();
    if (time_reached(end_time)) {
      timeout = true;
      break;
    }
  }
  
  if (!timeout) {
      ipc_queue_push(src);
  }

  critical_section_exit(&cs_producer);
  return !timeout;
}

/**
 *  \brief Wait and pop a message from the queue
 *  
 *  \param [out] dest Pointer to struct ipc_message_t to receive the message
 *  
 *  \details There is only one consumer. So, no critical section is needed.
 */
void ipc_queue_pop_blocking(struct ipc_message_t* dest) {
  while(ipc_queue_is_empty()) {
    tight_loop_contents();
  }
  ipc_queue_pop(dest);
}

/**
 *  \brief Pop a message from the queue with timeout
 *  
 *  \param [in] timeout_us Timeout in us
 *  \param [out] dest Pointer to struct ipc_message_t to receive the message
 *  \return =true if a message is received.
 *  
 *  \details There is only one consumer. So, no critical section is needed.
 */
bool ipc_queue_pop_timeout_us(const uint64_t timeout_us, struct ipc_message_t *dest) {
  const absolute_time_t end_time = make_timeout_time_us(timeout_us);
  while(ipc_queue_is_empty()) {
    tight_loop_contents();
    if (time_reached(end_time)) return false;
  }

  ipc_queue_pop(dest);
  return true;
}
