/**
 * @file wifi_log_filter.h
 * @brief Keeps a long series of identical disconnects from filling the log.
 *
 * The first disconnect of a series is logged at once. The same reason repeated within a minute is only counted, and one line
 * with the count is written when the series ends, changes or a minute has passed. The log is deleted completely when it
 * reaches its size limit, so a loop that logs every 10 s would soon erase the earlier history.
 */

#pragma once
#include <stdint.h>

class Disconnect_log_filter
{
  public:
  static constexpr uint32_t window_ms = 60000;

  struct Result
  {
    bool log_event;      ///< the event that was just reported should be logged
    uint16_t suppressed; ///< if not 0: write a summary line about this many earlier events first
    uint8_t reason;      ///< reason of the summarized events
    uint32_t span_ms;    ///< time between the first and the last summarized event
  };

  /// A disconnect with the given reason happened at at_ms.
  Result on_disconnect(uint8_t reason, uint32_t at_ms)
  {
    Result result = {true, 0, 0, 0};
    if (open_ && reason == reason_ && at_ms - first_ms_ < window_ms)
    {
      if (suppressed_ < 0xFFFF)
        ++suppressed_;
      last_ms_ = at_ms;
      result.log_event = false;
      return result;
    }
    close(result);
    open_ = true;
    reason_ = reason;
    first_ms_ = at_ms;
    last_ms_ = at_ms;
    return result;
  }

  /// The link came back: closes the series.
  Result on_link_up()
  {
    Result result = {true, 0, 0, 0};
    close(result);
    return result;
  }

  /// To be called regularly: closes a series that has lasted a whole window.
  Result on_tick(uint32_t now_ms)
  {
    Result result = {false, 0, 0, 0};
    if (open_ && suppressed_ > 0 && now_ms - first_ms_ >= window_ms)
      close(result);
    return result;
  }

  private:
  void close(Result& result)
  {
    if (open_ && suppressed_ > 0)
    {
      result.suppressed = suppressed_;
      result.reason = reason_;
      result.span_ms = last_ms_ - first_ms_;
    }
    open_ = false;
    suppressed_ = 0;
  }

  bool open_ = false;
  uint8_t reason_ = 0;
  uint16_t suppressed_ = 0;
  uint32_t first_ms_ = 0;
  uint32_t last_ms_ = 0;
};
