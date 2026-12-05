// Bounded event queue with backpressure (ARCHITECTURE.md §4, ADR-006).
//
// Events are small values (12 bytes): no pointers to memory owned by someone else, so an event can never outlive
// what it refers to. The queue never allocates after construction. When it is full, post() refuses and counts the
// refusal; the sender decides what that means (retry later, drop, or coalesce). post_latest() keeps only the newest
// event of a type that is already waiting, for "latest value wins" information such as a progress figure.
//
// Portable C++17 with no ESP-IDF dependency: host tests build it with a std::mutex lock, the firmware with a FreeRTOS
// critical section (xbp/rtos_lock.hpp).
#pragma once
#include <cstddef>
#include <cstdint>

namespace xbp {

enum class EventType : uint16_t {
  None = 0,
  TouchDown,
  TouchUp,
  FrameReady,
  ServiceChanged,
  DiagCommand,
  Count
};

struct Event {
  EventType type = EventType::None;
  uint16_t source = 0;  // a service id
  uint32_t a = 0;       // meaning set by the type
  uint32_t b = 0;
};

enum class PostResult : uint8_t { Ok, Full, Replaced };

struct NoLock {
  void lock() {}
  void unlock() {}
};

template <size_t N, class Lock = NoLock>
class EventQueue {
  static_assert(N >= 2 && N <= 1024, "queue capacity out of range");

 public:
  PostResult post(const Event &e) {
    Guard g(lock_);
    if (count_ == N) {
      ++refused_;
      return PostResult::Full;
    }
    push_locked(e);
    return PostResult::Ok;
  }

  // Replaces a waiting event of the same type and source, else posts. Never grows the queue for repeated updates.
  PostResult post_latest(const Event &e) {
    Guard g(lock_);
    for (size_t i = 0, k = head_; i < count_; ++i, k = (k + 1) % N) {
      if (buf_[k].type == e.type && buf_[k].source == e.source) {
        buf_[k] = e;
        ++replaced_;
        return PostResult::Replaced;
      }
    }
    if (count_ == N) {
      ++refused_;
      return PostResult::Full;
    }
    push_locked(e);
    return PostResult::Ok;
  }

  bool pop(Event &out) {
    Guard g(lock_);
    if (count_ == 0) return false;
    out = buf_[head_];
    head_ = (head_ + 1) % N;
    --count_;
    return true;
  }

  size_t size() const { return count_; }
  static constexpr size_t capacity() { return N; }
  uint32_t refused() const { return refused_; }
  uint32_t replaced() const { return replaced_; }
  size_t high_water() const { return high_water_; }

 private:
  struct Guard {
    explicit Guard(Lock &l) : l_(l) { l_.lock(); }
    ~Guard() { l_.unlock(); }
    Lock &l_;
  };
  void push_locked(const Event &e) {
    buf_[(head_ + count_) % N] = e;
    ++count_;
    if (count_ > high_water_) high_water_ = count_;
  }

  Event buf_[N];
  size_t head_ = 0, count_ = 0, high_water_ = 0;
  uint32_t refused_ = 0, replaced_ = 0;
  Lock lock_;
};

}  // namespace xbp
