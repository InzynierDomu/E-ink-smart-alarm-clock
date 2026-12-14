/**
 * @file calendar_controller.cpp
 * @brief Implementation of iCal calendar fetching via proxy and updating the model and alarm.
 */

#include "calendar_controller.h"

#include "calendar_parser.h"
#include "calendar_view.h"
#include "logger.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>


static const char* PROXY_BASE_URL = "https://inzynierdomu.pl/calendar_proxy/calendar.php";

/**
 * @brief Initializes the controller with pointers to the model, view, and alarm controller.
 * @param _model Pointer to the calendar model.
 * @param _view Pointer to the calendar view.
 * @param _alarm_controller Pointer to the alarm controller.
 */
Calendar_controller::Calendar_controller(Calendar_model* _model, Calendar_view* _view, Alarm_setter* _alarm_controller)
: model(_model)
, view(_view)
, alarm_controller(_alarm_controller)
{}

/**
 * @brief Encodes a string using percent-encoding (URL encoding).
 * @param str The input string to encode.
 * @return The URL-encoded string.
 */
static String url_encode(const String& str)
{
  String encoded;
  for (size_t i = 0; i < str.length(); i++)
  {
    char c = str[i];
    if (isAlphaNumeric(c) || c == '-' || c == '_' || c == '.' || c == '~')
    {
      encoded += c;
    }
    else
    {
      char buf[4];
      snprintf(buf, sizeof(buf), "%%%02X", (unsigned char)c);
      encoded += buf;
    }
  }
  return encoded;
}

/**
 * @brief Fetches and processes an iCal calendar through the HTTP proxy.
 * @param ical_url URL of the iCal calendar to fetch.
 * @param is_alarm true if the calendar is used for alarm setting, false for regular events.
 * @param now Current time used to find the next upcoming alarm (ignored when is_alarm is false).
 * @param date Optional date string "YYYY-MM-DD" to request events for a specific day; empty = today.
 */
bool Calendar_controller::fetch_ical(const String& ical_url, bool is_alarm, const DateTime& now, const String& date)
{
  static WiFiClientSecure wifiClient;
  wifiClient.setInsecure();
  wifiClient.setHandshakeTimeout(15); // seconds; the default 120 s freezes the whole clock when the link stalls
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(9000);
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);

  String proxy_url = String(PROXY_BASE_URL) + "?url=" + url_encode(ical_url);
  if (date.length() > 0)
    proxy_url += "&date=" + date;

  const String tag = is_alarm ? "CAL_ALARM" : "CAL";

  if (!http.begin(wifiClient, proxy_url))
  {
    Logger::error(tag, "Cannot connect to proxy");
    return false;
  }

  const unsigned long request_start = millis();
  int httpCode = http.GET();
  if (httpCode != 200)
  {
    String detail = "Proxy HTTP " + String(httpCode) + " after " + String(millis() - request_start) + " ms";
    char tls_text[64];
    const int tls_error = wifiClient.lastError(tls_text, sizeof(tls_text));
    if (httpCode < 0 && tls_error != 0) // may be left over from an earlier request if this one failed before TLS
      detail += ", last TLS error " + String(tls_error) + " " + tls_text;
    Logger::error(tag, detail);
    http.end();
    return false;
  }

  String payload = http.getString();
  http.end();

  std::vector<Calendar_event> events;
  if (!parse_ical_response(payload, events))
  {
    Logger::error(tag, is_alarm ? "No calendar data, alarm left unchanged" : "No calendar data, events left unchanged");
    return false;
  }

  if (is_alarm)
    apply_alarm_response(*alarm_controller, events, now);
  else
    apply_event_response(*model, events);
  return true;
}

/**
 * @brief Fetches calendar events and updates the model.
 * @param now Current time used to determine which day's events to fetch.
 */
bool Calendar_controller::fetch_events(const DateTime& now)
{
  google_api_config config;
  model->get_config(config);
  if (config.ical_url.length() == 0)
    return true;

  DateTime target = (show_next_day_after_noon_ && now.hour() >= 12)
                    ? now + TimeSpan(1, 0, 0, 0)
                    : now;
  char date_buf[11];
  snprintf(date_buf, sizeof(date_buf), "%04d-%02d-%02d", target.year(), target.month(), target.day());
  return fetch_ical(config.ical_url, false, now, String(date_buf));
}

/**
 * @brief Fetches alarm calendar and sets the next upcoming alarm.
 * @param now Current time used to select the next upcoming alarm.
 */
bool Calendar_controller::fetch_alarms(const DateTime& now)
{
  google_api_config config;
  model->get_config(config);
  if (config.ical_alarm_url.length() > 0)
    return fetch_ical(config.ical_alarm_url, true, now);
  return true;
}

/**
 * @brief Refreshes the calendar view based on the current model state.
 */
void Calendar_controller::update_view(const DateTime& now)
{
  view->show(*model, now);
}
