/**
 * @file wifi_event_queue.h
 * @brief Small FIFO that carries Wi-Fi events from the event task to the main loop, which writes them to the log.
 *        Not thread safe on its own: the caller locks around every call.
 */

#pragma once
#include <stddef.h>
#include <stdint.h>

struct Wifi_event
{
  uint32_t at_ms; ///< millis() when the event happened
  bool connected; ///< true: got an IP address, false: disconnected
  uint8_t reason; ///< disconnect reason, 0 for connected
};

class Wifi_event_queue
{
  public:
  static constexpr size_t capacity = 32;

  /// Adds an event; when full the new event is dropped and counted.
  void push(const Wifi_event& event)
  {
    if (size_ == capacity)
    {
      ++dropped_;
      return;
    }
    events_[(head_ + size_) % capacity] = event;
    ++size_;
  }

  bool peek(Wifi_event& event) const
  {
    if (size_ == 0)
      return false;
    event = events_[head_];
    return true;
  }

  bool pop(Wifi_event& event)
  {
    if (!peek(event))
      return false;
    head_ = (head_ + 1) % capacity;
    --size_;
    return true;
  }

  /// Returns the number of dropped events since the previous call.
  uint32_t take_dropped()
  {
    const uint32_t dropped = dropped_;
    dropped_ = 0;
    return dropped;
  }

  private:
  Wifi_event events_[capacity] = {};
  size_t head_ = 0;
  size_t size_ = 0;
  uint32_t dropped_ = 0;
};
