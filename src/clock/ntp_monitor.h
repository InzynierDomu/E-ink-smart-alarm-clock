/**
 * @file ntp_monitor.h
 * @brief Decides whether a requested NTP synchronization really happened.
 *
 * The system clock keeps a valid date without any network (also across a software reset), so reading it says nothing about
 * NTP. Only the SNTP notification counts as a synchronization.
 */

#pragma once
#include <stdint.h>

class Ntp_monitor
{
  public:
  enum class Event
  {
    none,
    synced,     ///< a server answered, the system time can be copied to the RTC
    no_response ///< reported once when a request was not answered in time
  };

  static constexpr uint32_t response_timeout_ms = 60000;

  /// Remembers that a synchronization was requested at the given millis() value.
  void request(uint32_t now_ms)
  {
    pending_ = true;
    requested_at_ms_ = now_ms;
  }

  /**
   * @brief Evaluates the state, to be called periodically.
   * @param sync_received True if the SNTP notification arrived since the previous call.
   * @param now_ms Current millis() value.
   */
  Event poll(bool sync_received, uint32_t now_ms)
  {
    if (sync_received)
    {
      pending_ = false;
      return Event::synced;
    }
    if (pending_ && now_ms - requested_at_ms_ >= response_timeout_ms)
    {
      pending_ = false;
      return Event::no_response;
    }
    return Event::none;
  }

  private:
  bool pending_ = false;
  uint32_t requested_at_ms_ = 0;
};
