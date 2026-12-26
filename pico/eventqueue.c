#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "eventqueue.h"
#include <stdatomic.h>

/////////////////////////////////////////////////////////////////////
//
// Core 0 Event Queue
// Events can be sent to Core 0 (Network Core). The main loop of core 0
// disptaches the events to handlers.
//
// The multicore hardware fifo can only send one 32-bit word.
// Two 32-bit words, type and data, are needed for our event system.
// So, this ring queue is developed to replace the hardware FIFIO.
//
// Unlike the hardware FIFO, both cores can push events so that tasks
// from core 0 can comminucate with one another via the queue. So, this
// queue becomes multi-producers, single consumer.

// The event_queue_push_timeout_us() is protected by critical section and
// there is no event_queue_push_blocking() function to avoid dead lock.
//
/////////////////////////////////////////////////////////////////////

#ifndef COGS  //Regular Build Only

#define QUEUESIZE	8

static struct event_t buffer[QUEUESIZE];
static uint32_t head = 0;
static uint32_t tail = 0;
static atomic_uint count = 0; //number of items in the queue

static critical_section_t cs_producer; 

////////////////////////////////////////////////////////////////////
//
// Internal helper functions
//
////////////////////////////////////////////////////////////////////

static inline bool event_queue_is_full() {
	return (count == QUEUESIZE);
}

static inline bool event_queue_is_empty() {
	return (count == 0);
}

static void event_queue_push(const struct event_t* src) {
  assert(!event_queue_is_full());
  assert(src);

  //Put new item to the queue
	buffer[head] = *src;
	head = (head + 1) % QUEUESIZE;

  //Then, inform consumer there is new item
  //if count previously equals zero.
	++count; //atomic
}

static void ipc_queue_pop(struct event_t* dest) {
  assert(!event_queue_is_empty());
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
 *  \brief Initialize Event Queue
 *  
 *  \details Initialize the cs_producer critical section
 */
void InitEventQueue() {
  assert(!critical_section_is_initialized(&cs_producer));
  critical_section_init(&cs_producer);
}

/**
 *  \brief Push an event to the queue with timeout
 *  
 *  \param [in] src Pointer to event to be pushed
 *  \param [in] timeout_us Timeout in us
 *  \return =true if the message is pushed to the queue
 *  
 *  \details Both cores can push event. Critical section is needed
 *  to avoid both cores pushing event at the same time.
 */
bool event_queue_push_timeout_us(const struct event_t *src,const uint64_t timeout_us) {
  const absolute_time_t end_time = make_timeout_time_us(timeout_us);
  bool timeout = false;

  critical_section_enter_blocking(&cs_producer);
  while(event_queue_is_full()) {
    tight_loop_contents();
    if (time_reached(end_time)) {
      timeout = true;
      break;
    }
  }
  
  if (!timeout) {
      event_queue_push(src);
  }

  critical_section_exit(&cs_producer);
  return !timeout;
}

/**
 *  \brief Wait and pop an event from the queue
 *  
 *  \param [out] dest Pointer to struct event_t to receive the event
 *  
 *  \details There is only one consumer. So, no critical section is needed.
 */
void event_queue_pop_blocking(struct event_t* dest) {
  while(event_queue_is_empty()) {
    tight_loop_contents();
  }
  ipc_queue_pop(dest);
}

/**
 *  \brief Pop an event from the queue with timeout
 *  
 *  \param [in] timeout_us Timeout in us
 *  \param [out] dest Pointer to struct event_t to receive the event
 *  \return =true if a event is received.
 *  
 *  \details There is only one consumer. So, no critical section is needed.
 */
bool event_queue_pop_timeout_us(const uint64_t timeout_us, struct event_t *dest) {
  const absolute_time_t end_time = make_timeout_time_us(timeout_us);
  while(event_queue_is_empty()) {
    tight_loop_contents();
    if (time_reached(end_time)) return false;
  }

  ipc_queue_pop(dest);
  return true;
}

#endif  /* #ifndef COGS */
