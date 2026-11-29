#include <gtest/gtest.h>

#include <string>

#include "../../src/wifi_diag.h"

using wifi_diag::failure_hint;
using wifi_diag::Network_match;

static bool contains(const char* text, const char* part)
{
  return std::string(text).find(part) != std::string::npos;
}

TEST(Wifi_diag_test, missing_network_wins_over_reason)
{
  EXPECT_TRUE(contains(failure_hint(15, Network_match::not_found, 0), "Nie widać sieci"));
}

TEST(Wifi_diag_test, similar_name_is_reported)
{
  EXPECT_TRUE(contains(failure_hint(201, Network_match::similar_name, 0), "podobnej nazwie"));
}

TEST(Wifi_diag_test, handshake_failures_point_to_password)
{
  for (int reason : {2, 15, 202, 204})
    EXPECT_TRUE(contains(failure_hint(reason, Network_match::found, -55), "złe hasło")) << reason;
}

TEST(Wifi_diag_test, handshake_failure_with_weak_signal_mentions_signal)
{
  EXPECT_TRUE(contains(failure_hint(15, Network_match::found, -81), "słabym sygnale"));
  EXPECT_TRUE(contains(failure_hint(15, Network_match::found, -80), "złe hasło"));
}

TEST(Wifi_diag_test, handshake_failure_without_scan_still_points_to_password)
{
  EXPECT_TRUE(contains(failure_hint(15, Network_match::scan_failed, 0), "złe hasło"));
}

TEST(Wifi_diag_test, beacon_timeout)
{
  EXPECT_TRUE(contains(failure_hint(200, Network_match::found, -70), "zanika"));
}

TEST(Wifi_diag_test, no_ap_found_depends_on_scan)
{
  EXPECT_TRUE(contains(failure_hint(201, Network_match::found, -60), "WPA2"));
  EXPECT_TRUE(contains(failure_hint(201, Network_match::scan_failed, 0), "Nie znaleziono"));
}

TEST(Wifi_diag_test, no_event_with_visible_network_points_to_dhcp)
{
  EXPECT_TRUE(contains(failure_hint(0, Network_match::found, -60), "DHCP"));
}

TEST(Wifi_diag_test, unknown_cases)
{
  EXPECT_TRUE(contains(failure_hint(0, Network_match::scan_failed, 0), "Nieznana"));
  EXPECT_TRUE(contains(failure_hint(99, Network_match::found, -60), "Nieznana"));
}
