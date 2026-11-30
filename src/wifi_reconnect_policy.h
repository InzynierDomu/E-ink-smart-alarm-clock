/**
 * @file wifi_reconnect_policy.h
 * @brief Decides when the firmware should force a Wi-Fi reconnect.
 *
 * The Wi-Fi library reconnects on its own after a dropped link. Forcing a reconnect on top of that, or while the link is
 * fine but a server fails, interrupts attempts and can start a long series of failures, so the firmware only steps in when
 * the gateway stays silent or the link stays down.
 */

#pragma once
#include <stdint.h>

class Wifi_reconnect_policy
{
  public:
  static constexpr uint8_t silent_checks_before_reconnect = 3;
  static constexpr uint32_t down_time_before_reconnect_ms = 5UL * 60UL * 1000UL;

  /**
   * @brief Called after a whole series of fetches failed while the link was up.
   * @param gateway_replied Whether the gateway answered the check made after that series.
   * @return true if a reconnect should be done now.
   */
  bool on_failed_series(bool gateway_replied)
  {
    if (gateway_replied)
    {
      silent_checks_ = 0;
      return false;
    }
    if (++silent_checks_ < silent_checks_before_reconnect)
      return false;
    silent_checks_ = 0;
    return true;
  }

  /// A successful fetch proves that the link works.
  void on_fetch_success()
  {
    silent_checks_ = 0;
  }

  /**
   * @brief Called periodically with the link state.
   * @return true if the link has been down long enough to force a reconnect; repeats after the same time.
   */
  bool on_watchdog(bool connected, uint32_t now_ms)
  {
    if (connected)
    {
      down_ = false;
      return false;
    }
    if (!down_)
    {
      down_ = true;
      down_since_ms_ = now_ms;
      return false;
    }
    if (now_ms - down_since_ms_ < down_time_before_reconnect_ms)
      return false;
    down_since_ms_ = now_ms;
    return true;
  }

  private:
  uint8_t silent_checks_ = 0;
  bool down_ = false;
  uint32_t down_since_ms_ = 0;
};
