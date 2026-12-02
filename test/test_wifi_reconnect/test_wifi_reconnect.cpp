#include <gtest/gtest.h>

#include <utility>
#include <vector>

#include "../../src/wifi_event_queue.h"
#include "../../src/wifi_log_filter.h"
#include "../../src/wifi_reconnect_policy.h"

using Action = Wifi_reconnect_policy::Action;
static constexpr uint32_t minute_ms = 60000;

static uint32_t minutes(uint32_t count)
{
  return count * minute_ms;
}

TEST(Wifi_reconnect_policy_test, answering_gateway_never_causes_action)
{
  Wifi_reconnect_policy policy;
  for (uint32_t i = 0; i < 10; ++i)
    EXPECT_EQ(Action::none, policy.on_gateway_check(true, minutes(2 * i)));
}

TEST(Wifi_reconnect_policy_test, silence_before_the_gateway_ever_answered_is_ignored)
{
  Wifi_reconnect_policy policy;
  for (uint32_t i = 0; i < 20; ++i)
    EXPECT_EQ(Action::none, policy.on_gateway_check(false, minutes(2 * i)));
  EXPECT_FALSE(policy.gateway_known());
}

TEST(Wifi_reconnect_policy_test, second_silent_check_reconnects)
{
  Wifi_reconnect_policy policy;
  policy.on_gateway_check(true, 0);
  EXPECT_TRUE(policy.gateway_known());
  EXPECT_EQ(Action::none, policy.on_gateway_check(false, minutes(2)));
  EXPECT_EQ(Action::reconnect, policy.on_gateway_check(false, minutes(4)));
}

TEST(Wifi_reconnect_policy_test, reply_between_silent_checks_restarts_the_count)
{
  Wifi_reconnect_policy policy;
  policy.on_gateway_check(true, 0);
  EXPECT_EQ(Action::none, policy.on_gateway_check(false, minutes(2)));
  EXPECT_EQ(Action::none, policy.on_gateway_check(true, minutes(4)));
  EXPECT_EQ(Action::none, policy.on_gateway_check(false, minutes(6)));
  EXPECT_EQ(Action::reconnect, policy.on_gateway_check(false, minutes(8)));
}

TEST(Wifi_reconnect_policy_test, successful_fetch_restarts_the_count)
{
  Wifi_reconnect_policy policy;
  policy.on_gateway_check(true, 0);
  EXPECT_EQ(Action::none, policy.on_gateway_check(false, minutes(2)));
  policy.on_fetch_success();
  EXPECT_EQ(Action::none, policy.on_gateway_check(false, minutes(4)));
  EXPECT_EQ(Action::reconnect, policy.on_gateway_check(false, minutes(6)));
}

TEST(Wifi_reconnect_policy_test, silent_gateway_escalates_with_pauses)
{
  Wifi_reconnect_policy policy;
  policy.on_gateway_check(true, 0);
  std::vector<std::pair<uint32_t, Action>> actions;
  for (uint32_t t = 2; t <= 34; t += 2)
  {
    const Action action = policy.on_gateway_check(false, minutes(t));
    if (action != Action::none)
      actions.push_back({t, action});
  }
  const std::vector<std::pair<uint32_t, Action>> expected = {
      {4, Action::reconnect},  {10, Action::reconnect}, {16, Action::reconnect}, {18, Action::reset_radio},
      {24, Action::reconnect}, {30, Action::reconnect}, {34, Action::reset_radio}};
  EXPECT_EQ(expected, actions);
}

TEST(Wifi_reconnect_policy_test, link_down_is_left_to_the_library_for_five_minutes)
{
  Wifi_reconnect_policy policy;
  std::vector<std::pair<uint32_t, Action>> actions;
  for (uint32_t t = 0; t <= 16; t += 2)
  {
    const Action action = policy.on_link_down(minutes(t));
    if (action != Action::none)
      actions.push_back({t, action});
  }
  const std::vector<std::pair<uint32_t, Action>> expected = {{6, Action::reconnect}, {12, Action::reconnect}, {16, Action::reset_radio}};
  EXPECT_EQ(expected, actions);
}

TEST(Wifi_reconnect_policy_test, a_working_gateway_ends_the_episode)
{
  Wifi_reconnect_policy policy;
  EXPECT_EQ(Action::none, policy.on_link_down(0));
  EXPECT_EQ(Action::none, policy.on_link_down(minutes(2)));
  EXPECT_EQ(Action::none, policy.on_gateway_check(true, minutes(4)));
  EXPECT_EQ(Action::none, policy.on_link_down(minutes(8)));  // a new episode starts here
  EXPECT_EQ(Action::none, policy.on_link_down(minutes(12))); // only 4 minutes
  EXPECT_EQ(Action::reconnect, policy.on_link_down(minutes(14)));
}

TEST(Wifi_reconnect_policy_test, works_across_millis_overflow)
{
  Wifi_reconnect_policy policy;
  const uint32_t base = 0xFFFFFFFFu - minutes(3);
  policy.on_gateway_check(true, base);
  EXPECT_EQ(Action::none, policy.on_gateway_check(false, base + minutes(2)));
  EXPECT_EQ(Action::reconnect, policy.on_gateway_check(false, base + minutes(4)));
  EXPECT_EQ(Action::none, policy.on_gateway_check(false, base + minutes(6)));
}

TEST(Disconnect_log_filter_test, first_event_is_logged)
{
  Disconnect_log_filter filter;
  const auto result = filter.on_disconnect(204, 1000);
  EXPECT_TRUE(result.log_event);
  EXPECT_EQ(0u, result.suppressed);
}

TEST(Disconnect_log_filter_test, repeats_are_counted_and_summarized_after_a_window)
{
  Disconnect_log_filter filter;
  filter.on_disconnect(204, 0);
  for (uint32_t i = 1; i <= 5; ++i)
  {
    const auto result = filter.on_disconnect(204, i * 10000);
    EXPECT_FALSE(result.log_event);
    EXPECT_EQ(0u, result.suppressed);
  }
  EXPECT_EQ(0u, filter.on_tick(59999).suppressed);
  const auto summary = filter.on_tick(60000);
  EXPECT_FALSE(summary.log_event);
  EXPECT_EQ(5u, summary.suppressed);
  EXPECT_EQ(204, summary.reason);
  EXPECT_EQ(50000u, summary.span_ms);
  EXPECT_EQ(0u, filter.on_tick(61000).suppressed); // the summary is written once
}

TEST(Disconnect_log_filter_test, other_reason_closes_the_series)
{
  Disconnect_log_filter filter;
  filter.on_disconnect(204, 0);
  filter.on_disconnect(204, 10000);
  const auto result = filter.on_disconnect(201, 20000);
  EXPECT_TRUE(result.log_event);
  EXPECT_EQ(1u, result.suppressed);
  EXPECT_EQ(204, result.reason);
  EXPECT_EQ(10000u, result.span_ms);
}

TEST(Disconnect_log_filter_test, link_up_closes_the_series)
{
  Disconnect_log_filter filter;
  filter.on_disconnect(204, 0);
  filter.on_disconnect(204, 10000);
  filter.on_disconnect(204, 20000);
  const auto result = filter.on_link_up();
  EXPECT_TRUE(result.log_event);
  EXPECT_EQ(2u, result.suppressed);
  EXPECT_EQ(0u, filter.on_link_up().suppressed);
}

TEST(Disconnect_log_filter_test, same_reason_after_the_window_starts_a_new_series)
{
  Disconnect_log_filter filter;
  filter.on_disconnect(204, 0);
  filter.on_disconnect(204, 10000);
  const auto result = filter.on_disconnect(204, 70000);
  EXPECT_TRUE(result.log_event);
  EXPECT_EQ(1u, result.suppressed);
}

TEST(Disconnect_log_filter_test, nothing_to_summarize_without_repeats)
{
  Disconnect_log_filter filter;
  filter.on_disconnect(204, 0);
  EXPECT_EQ(0u, filter.on_tick(120000).suppressed);
  EXPECT_EQ(0u, filter.on_link_up().suppressed);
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
