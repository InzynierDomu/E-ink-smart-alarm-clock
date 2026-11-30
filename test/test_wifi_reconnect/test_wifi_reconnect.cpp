#include <gtest/gtest.h>

#include "../../src/wifi_event_queue.h"
#include "../../src/wifi_reconnect_policy.h"

static constexpr uint32_t down_ms = Wifi_reconnect_policy::down_time_before_reconnect_ms;

TEST(Wifi_reconnect_policy_test, answering_gateway_never_causes_reconnect)
{
  Wifi_reconnect_policy policy;
  for (int i = 0; i < 10; ++i)
    EXPECT_FALSE(policy.on_failed_series(true));
}

TEST(Wifi_reconnect_policy_test, third_silent_check_causes_one_reconnect)
{
  Wifi_reconnect_policy policy;
  EXPECT_FALSE(policy.on_failed_series(false));
  EXPECT_FALSE(policy.on_failed_series(false));
  EXPECT_TRUE(policy.on_failed_series(false));
  EXPECT_FALSE(policy.on_failed_series(false));
}

TEST(Wifi_reconnect_policy_test, success_or_reply_restarts_the_count)
{
  Wifi_reconnect_policy policy;
  policy.on_failed_series(false);
  policy.on_failed_series(false);
  policy.on_fetch_success();
  EXPECT_FALSE(policy.on_failed_series(false));
  EXPECT_FALSE(policy.on_failed_series(false));
  EXPECT_FALSE(policy.on_failed_series(true));
  EXPECT_FALSE(policy.on_failed_series(false));
}

TEST(Wifi_reconnect_policy_test, short_outage_is_left_to_the_library)
{
  Wifi_reconnect_policy policy;
  EXPECT_FALSE(policy.on_watchdog(false, 1000));
  EXPECT_FALSE(policy.on_watchdog(false, 1000 + down_ms - 1));
  EXPECT_FALSE(policy.on_watchdog(true, 1000 + down_ms));
  EXPECT_FALSE(policy.on_watchdog(false, 1000 + down_ms + 1));
}

TEST(Wifi_reconnect_policy_test, long_outage_reconnects_and_repeats)
{
  Wifi_reconnect_policy policy;
  EXPECT_FALSE(policy.on_watchdog(false, 0));
  EXPECT_TRUE(policy.on_watchdog(false, down_ms));
  EXPECT_FALSE(policy.on_watchdog(false, down_ms + 1000));
  EXPECT_TRUE(policy.on_watchdog(false, 2 * down_ms));
}

TEST(Wifi_reconnect_policy_test, outage_across_millis_overflow)
{
  Wifi_reconnect_policy policy;
  EXPECT_FALSE(policy.on_watchdog(false, 0xFFFFFF00u));
  EXPECT_FALSE(policy.on_watchdog(false, 0x00000100u));
  EXPECT_TRUE(policy.on_watchdog(false, 0xFFFFFF00u + down_ms));
}

TEST(Wifi_event_queue_test, keeps_order_and_wraps_around)
{
  Wifi_event_queue queue;
  Wifi_event event;
  for (uint32_t i = 0; i < 3 * Wifi_event_queue::capacity; ++i)
  {
    queue.push({i, false, 8});
    queue.push({i + 1000, true, 0});
    ASSERT_TRUE(queue.pop(event));
    EXPECT_EQ(i, event.at_ms);
    ASSERT_TRUE(queue.pop(event));
    EXPECT_TRUE(event.connected);
  }
  EXPECT_FALSE(queue.pop(event));
  EXPECT_EQ(0u, queue.take_dropped());
}

TEST(Wifi_event_queue_test, counts_dropped_events_when_full)
{
  Wifi_event_queue queue;
  for (uint32_t i = 0; i < Wifi_event_queue::capacity + 5; ++i)
    queue.push({i, false, 203});
  EXPECT_EQ(5u, queue.take_dropped());
  EXPECT_EQ(0u, queue.take_dropped());
  Wifi_event event;
  ASSERT_TRUE(queue.peek(event));
  EXPECT_EQ(0u, event.at_ms);
}
