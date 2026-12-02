/**
 * @file wifi_reconnect_policy.h
 * @brief Decides when the firmware should force a Wi-Fi reconnect or restart the Wi-Fi radio.
 *
 * The Wi-Fi library reconnects on its own after a dropped link. A link that is reported as up while the gateway does not
 * answer is not noticed by the library at all, and a stuck driver may need more than a reconnect. The firmware steps in only
 * when the gateway stays silent or the link stays down, with a pause between actions so that it never makes things worse.
 */

#pragma once
#include <stdint.h>

class Wifi_reconnect_policy
{
  public:
  enum class Action
  {
    none,
    reconnect,  ///< WiFi.reconnect()
    reset_radio ///< switch the Wi-Fi radio off and on again
  };

  static constexpr uint8_t silent_checks_before_reconnect = 2;
  static constexpr uint32_t down_time_before_reconnect_ms = 5UL * 60UL * 1000UL;
  static constexpr uint32_t bad_time_before_radio_reset_ms = 15UL * 60UL * 1000UL;
  static constexpr uint32_t min_gap_between_reconnects_ms = 5UL * 60UL * 1000UL;
  static constexpr uint32_t min_gap_between_radio_resets_ms = 15UL * 60UL * 1000UL;

  /**
   * @brief Called periodically while the link is reported as up.
   * @param gateway_replied Whether the gateway answered a ping.
   * @param now_ms Current millis() value.
   */
  Action on_gateway_check(bool gateway_replied, uint32_t now_ms)
  {
    if (gateway_replied)
    {
      gateway_known_ = true;
      mark_good();
      return Action::none;
    }
    if (!gateway_known_)
      return Action::none; // some routers never answer a ping, so silence proves nothing
    mark_bad(now_ms);
    if (silent_checks_ < 255)
      ++silent_checks_;
    return decide(now_ms, silent_checks_ >= silent_checks_before_reconnect);
  }

  /**
   * @brief Called periodically while the link is down.
   *        The library tries to reconnect by itself, so the first calls only start the clock.
   */
  Action on_link_down(uint32_t now_ms)
  {
    const bool first = !bad_;
    mark_bad(now_ms);
    if (first)
      return Action::none;
    return decide(now_ms, now_ms - bad_since_ms_ >= down_time_before_reconnect_ms);
  }

  /// A successful fetch proves that the link works.
  void on_fetch_success()
  {
    mark_good();
  }

  /// True once the gateway has answered a ping since the start.
  bool gateway_known() const
  {
    return gateway_known_;
  }

  private:
  void mark_good()
  {
    bad_ = false;
    silent_checks_ = 0;
  }

  void mark_bad(uint32_t now_ms)
  {
    if (bad_)
      return;
    bad_ = true;
    bad_since_ms_ = now_ms;
  }

  static bool gap_passed(bool done_before, uint32_t last_ms, uint32_t gap_ms, uint32_t now_ms)
  {
    return !done_before || now_ms - last_ms >= gap_ms;
  }

  Action decide(uint32_t now_ms, bool want_reconnect)
  {
    if (now_ms - bad_since_ms_ >= bad_time_before_radio_reset_ms &&
        gap_passed(has_reset_, last_reset_ms_, min_gap_between_radio_resets_ms, now_ms))
    {
      has_reset_ = true;
      last_reset_ms_ = now_ms;
      has_reconnect_ = true;
      last_reconnect_ms_ = now_ms;
      return Action::reset_radio;
    }
    if (want_reconnect && gap_passed(has_reconnect_, last_reconnect_ms_, min_gap_between_reconnects_ms, now_ms))
    {
      has_reconnect_ = true;
      last_reconnect_ms_ = now_ms;
      return Action::reconnect;
    }
    return Action::none;
  }

  bool gateway_known_ = false;
  bool bad_ = false;
  uint8_t silent_checks_ = 0;
  uint32_t bad_since_ms_ = 0;
  bool has_reconnect_ = false;
  uint32_t last_reconnect_ms_ = 0;
  bool has_reset_ = false;
  uint32_t last_reset_ms_ = 0;
};
