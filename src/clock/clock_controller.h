/**
 * @file clock_controller.h
 * @brief Clock controller handling NTP synchronization, RTC management, and view updates.
 */

#pragma once
#include "RTClib.h"
#include "clock_model.h"
#include "clock_view.h"
#include "ntp_monitor.h"

class Clock_controller
{
  public:
  Clock_controller(Clock_view* _view, Clock_model* _model);
  void setup_clock();
  void sync_ntp_to_rtc();
  void poll_ntp();
  void get_time(DateTime& dt);
  void update_view();
  bool is_it_now(DateTime& dt);

  private:
  void start_ntp();
  const char* get_date_string(DateTime dt, uint8_t offset);
  bool check_date_change();
  bool is_valid_time(const DateTime& dt);

  uint8_t last_day;
  Clock_view* view;
  Clock_model* model;
  RTC_DS1307 rtc; ///< DS1307 RTC
  Ntp_monitor ntp_monitor;
};
