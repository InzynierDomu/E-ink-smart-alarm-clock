/**
 * @file clock_controller.cpp
 * @brief Implementation of the clock controller — NTP/RTC initialization and time display.
 */

#include "clock_controller.h"
#include "../logger.h"
#include <esp_sntp.h>

/**
 * @brief Initializes the controller with pointers to the view and model.
 * @param _view Pointer to the clock view.
 * @param _model Pointer to the clock model.
 */
Clock_controller::Clock_controller(Clock_view* _view, Clock_model* _model)
: view(_view)
, model(_model)
{
  last_day = -1;
}

static volatile bool ntp_sync_received = false; ///< Set by the SNTP task when a server answered.

static void on_ntp_sync(struct timeval*)
{
  ntp_sync_received = true;
}

/**
 * @brief (Re)starts SNTP, which sends a new request to the time server, and sets the time zone.
 */
void Clock_controller::start_ntp()
{
  ntp_sync_received = false;
  sntp_set_time_sync_notification_cb(on_ntp_sync);
  configTzTime(config::time_zone, config::time_server);
  ntp_monitor.request(millis());
}

/**
 * @brief Initializes the RTC and waits a few seconds for NTP. Without an answer the RTC keeps its time.
 */
void Clock_controller::setup_clock()
{
  // Wifi_Config wifi_config;
  // model->get_wifi_config(wifi_config);
  Wire.begin(config::sda_pin, config::scl_pin);

  if (!rtc.begin())
  {
    Serial.println("Couldn't find RTC");
  }

  start_ntp();
  const unsigned long start = millis();
  while (!ntp_sync_received && millis() - start < 5000)
    delay(10);
  poll_ntp();
}

/**
 * @brief Requests a new NTP synchronization without blocking; poll_ntp() updates the RTC when the server answers.
 *        Assumes Wi-Fi is connected and Wire already initialized.
 */
void Clock_controller::sync_ntp_to_rtc()
{
  start_ntp();
}

/**
 * @brief Copies the time to the RTC after a confirmed NTP answer and logs a missing one.
 *        The first answer stops SNTP, so the server is asked only after boot and at night. Until then SNTP keeps retrying.
 */
void Clock_controller::poll_ntp()
{
  const bool received = ntp_sync_received;
  if (received)
    ntp_sync_received = false;

  switch (ntp_monitor.poll(received, millis()))
  {
    case Ntp_monitor::Event::synced:
    {
      sntp_stop(); // otherwise SNTP repeats the request every 3 h; start_ntp() starts it again
      const time_t now = time(nullptr);
      tm time_info;
      localtime_r(&now, &time_info);
      const DateTime ntp_time(time_info.tm_year + 1900, time_info.tm_mon + 1, time_info.tm_mday, time_info.tm_hour, time_info.tm_min,
                              time_info.tm_sec);
      const long offset_s = static_cast<long>(ntp_time.unixtime()) - static_cast<long>(rtc.now().unixtime());
      rtc.adjust(ntp_time);
      char text[96];
      const int length =
          snprintf(text, sizeof(text), "Server answered: %02d:%02d:%02d", time_info.tm_hour, time_info.tm_min, time_info.tm_sec);
      if (offset_s > 86400 || offset_s < -86400)
        snprintf(text + length, sizeof(text) - length, ", RTC was far off");
      else
        snprintf(text + length, sizeof(text) - length, ", RTC was off by %ld s", offset_s);
      Logger::info("NTP", text);
      break;
    }
    case Ntp_monitor::Event::no_response:
      Logger::warn("NTP", "No answer from the time server, RTC not changed");
      break;
    default:
      break;
  }
}

/**
 * @brief Reads the current time from the RTC.
 * @param dt Reference to the DateTime structure that will receive the current time.
 */
void Clock_controller::get_time(DateTime& dt)
{
  dt = rtc.now();
}

/**
 * @brief Returns true if the DateTime contains plausible RTC values.
 */
bool Clock_controller::is_valid_time(const DateTime& dt)
{
  return dt.hour() <= 23 && dt.minute() <= 59 && dt.second() <= 59 && dt.year() >= 2024;
}

/**
 * @brief Updates the clock view — time and date (on day change).
 */
void Clock_controller::update_view()
{
  static uint8_t bad_reads = 0;
  DateTime now = rtc.now();
  if (!is_valid_time(now))
  {
    if (++bad_reads >= 3)
      Logger::error("RTC", "3 consecutive invalid time reads (h=" + String(now.hour()) + " m=" + String(now.minute()) + " y=" + String(now.year()) + ")");
    return;
  }
  bad_reads = 0;
  view->show_time(now);
  if (last_day != now.day())
  {
    view->show_date(get_date_string(now, 0), 0);
    for (size_t i = 0; i < 3; ++i)
    {
      view->show_date(get_date_string(now, i), i + 1);
    }
    last_day = now.day();
  }
}

/**
 * @brief Checks whether the given time (hour and minute) matches the current RTC time.
 * @param dt Reference to the DateTime with the time to compare.
 * @return true if the hour and minute match the current time.
 */
bool Clock_controller::is_it_now(DateTime& dt)
{
  DateTime now = rtc.now();
  if (now.hour() == dt.hour() && now.minute() == dt.minute())
  {
    return true;
  }
  return false;
}

/**
 * @brief Returns the date in "DD-MM" format offset by the given number of days.
 * @param dt Base date.
 * @param offset Number of days to add to the base date.
 * @return Pointer to a static buffer containing the date in "DD-MM" format.
 */
const char* Clock_controller::get_date_string(DateTime dt, uint8_t offset)
{
  static char dateStr[11];
  DateTime dt_sum = dt + TimeSpan(offset, 0, 0, 0);
  snprintf(dateStr, sizeof(dateStr), "%02d.%02d", dt_sum.day(), dt_sum.month());
  return dateStr;
}