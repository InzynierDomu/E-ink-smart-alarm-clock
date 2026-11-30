#include <gtest/gtest.h>

#include "../../src/clock/ntp_monitor.h"

using Event = Ntp_monitor::Event;

TEST(Ntp_monitor_test, silent_without_request)
{
  Ntp_monitor monitor;
  EXPECT_EQ(Event::none, monitor.poll(false, 1000000));
}

TEST(Ntp_monitor_test, answer_in_time_is_a_sync)
{
  Ntp_monitor monitor;
  monitor.request(1000);
  EXPECT_EQ(Event::none, monitor.poll(false, 2000));
  EXPECT_EQ(Event::synced, monitor.poll(true, 3000));
  EXPECT_EQ(Event::none, monitor.poll(false, 100000));
}

TEST(Ntp_monitor_test, missing_answer_is_reported_once)
{
  Ntp_monitor monitor;
  monitor.request(1000);
  EXPECT_EQ(Event::none, monitor.poll(false, 1000 + Ntp_monitor::response_timeout_ms - 1));
  EXPECT_EQ(Event::no_response, monitor.poll(false, 1000 + Ntp_monitor::response_timeout_ms));
  EXPECT_EQ(Event::none, monitor.poll(false, 1000 + 2 * Ntp_monitor::response_timeout_ms));
}

TEST(Ntp_monitor_test, late_and_unrequested_answers_still_count)
{
  Ntp_monitor monitor;
  monitor.request(0);
  EXPECT_EQ(Event::no_response, monitor.poll(false, Ntp_monitor::response_timeout_ms));
  EXPECT_EQ(Event::synced, monitor.poll(true, 2 * Ntp_monitor::response_timeout_ms));
}

TEST(Ntp_monitor_test, timeout_survives_millis_overflow)
{
  Ntp_monitor monitor;
  monitor.request(0xFFFFFF00u);
  EXPECT_EQ(Event::none, monitor.poll(false, 0x00000100u));
  EXPECT_EQ(Event::no_response, monitor.poll(false, 0xFFFFFF00u + Ntp_monitor::response_timeout_ms));
}
