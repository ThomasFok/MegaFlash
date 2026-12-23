#ifndef _RINGQUEUE_H
#define _RINGQUEUE_H

#ifndef __cplusplus
#error "C++ only"
#endif

#include <utility>
#include <cassert>
#include <type_traits>
#include <atomic>

/******************************************************************************************
Queue template class

Implement a queue with a ring buffer. Currently, LWIP is running in Polling mode. But
compatiblity with background mode (interrupt driven) is desired. The class does not manage the 
lifetime of stored data by move sematic. 

The data type being stored must support move semantics.

Usage:
QUEUESIZE is the capacity of the queue. QUEUESIZE must be a power of 2 to improve the 
performance. ( %QUEUESIZE should be optimized to bitwise AND).

To add an item to the queue, first check if the queue is full by full(). If it is not,
call push() method to add the item.

To read from the queue, empty() method must be called first. Wait until empty() returns
false. Then, read the first element at the queue by front() method. It returns a reference to
the first packet. After processing the packet data, call pop() method to remove it from
the queue.

The implementation uses a count_ variable to store number of items in the queue and
determines the queue is full or empty. The count_ variable is atomic. It should be
thread-safe for single-producer, single consumer usage.

Reference:
https://embeddedartistry.com/blog/2017/05/17/creating-a-circular-buffer-in-c-and-c/
https://www.downtowndougbrown.com/2013/01/microcontrollers-interrupt-safe-ring-buffers/
******************************************************************************************/
template<typename  T, size_t QUEUESIZE>
class ringqueue {
    static_assert((QUEUESIZE&(QUEUESIZE - 1)) == 0, "QUEUESIZE should be power of 2");
    static_assert(std::is_move_assignable<T>::value, "Type T must be move assignable");
public:
  ringqueue():head_(0), tail_(0), count_(0) {}

  //Disable copy and move semantics
  ringqueue(const ringqueue&) = delete;
  ringqueue& operator=(const ringqueue&) = delete;
  ringqueue(ringqueue&&) = delete;
  ringqueue& operator=(ringqueue&&) = delete;

  //Push new item with move semantics
  //Caller must ensure full() is false before calling
  void push(T&& newitem) {
    assert(!full());
    
    //Put new item to the queue first
    buf_[head_] = std::move(newitem);
    head_ = (head_ + 1) % QUEUESIZE;  //calculate newhead

    //Then, inform consumer there is new item
    //if count previously equals zero.
    ++count_;   //atomic
  }

  //Returns a reference to the first element in the queue
  //If the queue is empty, it returns garbage.
  T& front() {
    assert(!empty());
    return buf_[tail_];
  }
  
  const T& front() const {
    assert(!empty());
    return buf_[tail_];
  }

  //Remove the first element in the queue.
  //Caller must ensure empty() is false before calling
  void pop() {
    assert(!empty());

    //Move the first element to a dummy variable to destroy the content
    //if the type is not trivially move assignable.
    if constexpr(!std::is_trivially_move_assignable<T>::value){
      T destroy_me = std::move(buf_[tail_]);
    }

    tail_ = (tail_ + 1) % QUEUESIZE;
    --count_; //atomic
  }

  bool empty() const {
    return (count_ == 0);
  }

  bool full() const {
    return (count_ == QUEUESIZE);
  }

private:
  T buf_[QUEUESIZE];
  size_t head_;
  size_t tail_;
  std::atomic_uint32_t count_;  //Number of items in the queue

public:
  //A RAII helper class to call pop() method.
  //When the object goes out of scope, the pop() method of the queue is called.
  //Example:
  //
  // PacketQueue::Popper popper(mypacketqueue); 
  //    mypacketqueue.pop() is called when popper goes out of scope
  //
  class Popper {
  public:
      Popper(ringqueue& q) :q_(q) {}
      ~Popper() { if (!q_.empty()) q_.pop(); }
  private:
      ringqueue& q_;
  };
};


#endif
