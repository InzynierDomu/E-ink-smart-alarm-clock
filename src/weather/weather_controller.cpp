/**
 * @file weather_controller.cpp
 * @brief Implementation of the weather controller — fetching OpenWeather forecast and updating the model and view.
 */

#include "weather_controller.h"

#include "logger.h"
#include "weather_parser.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

/**
 * @brief Initializes the controller with pointers to the model, view, and HTTP server.
 * @param _model Pointer to the weather model.
 * @param _view Pointer to the weather view.
 * @param _http_server Pointer to the HTTP server used for Home Assistant weather queries.
 */
Weather_controller::Weather_controller(Weather_model* _model, Weather_view* _view, HttpServer* _http_server)
: model(_model)
, view(_view)
, http_server(_http_server)
{}

/**
 * @brief Fetches the forecast for all days with one One Call 3.0 request (daily data only) and updates the model.
 *        With Home Assistant as the source, today's morning/afternoon/evening temperature comes from HA.
 * @param now Reference to the current RTC time used to choose the part of the day.
 * @return true when the forecast was fetched and parsed (or no weather source is configured).
 */
bool Weather_controller::fetch_weather(DateTime& now)
{
  Open_weather_config config;
  model->get_config(config);
  const bool from_ha = http_server->is_weather_from_ha();
  if (config.api_key.isEmpty() && !from_ha)
    return true;

  Simple_weather forecast[WEATHER_DAYS] = {};
  if (config.api_key.isEmpty())
  {
    // only Home Assistant is configured: keep the stored forecast for the other days
    for (size_t i = 0; i < WEATHER_DAYS; i++)
      model->get_forecast(forecast[i], i);
  }
  else
  {
    const String server_path = "https://api.openweathermap.org/data/3.0/onecall?lat=" + String(config.lat, 4) +
                               "&lon=" + String(config.lon, 4) + "&exclude=current,minutely,hourly,alerts&appid=" +
                               config.api_key + "&units=metric";

    // own client, so that a TLS handshake stalled by a bad link ends after 15 s (the default 120 s freezes the whole clock)
    static WiFiClientSecure wifi_client;
    wifi_client.setInsecure();
    wifi_client.setHandshakeTimeout(15);
    HTTPClient http;
    http.setConnectTimeout(8000);
    http.setTimeout(9000);
    http.begin(wifi_client, server_path);
    const unsigned long request_start = millis();
    const int code = http.GET();

    if (code != HTTP_CODE_OK)
    {
      Logger::error("OWM", "HTTP " + String(code) + " after " + String(millis() - request_start) + " ms");
      http.end();
      check_day_part(now);
      return false;
    }

    const String response = http.getString();
    http.end();

    if (!parse_onecall_daily(response.c_str(), forecast, WEATHER_DAYS))
    {
      Logger::error("OWM", "Response is not a valid forecast (" + String(response.length()) + " B)");
      check_day_part(now);
      return false;
    }
  }

  if (from_ha)
  {
    const int8_t ha_temperature = http_server->get_ha_weather();
    forecast[0].temperature_morning = ha_temperature;
    forecast[0].temperature_afternoon = ha_temperature;
    forecast[0].temperature_evening = ha_temperature;
  }

  for (size_t i = 0; i < WEATHER_DAYS; i++)
    model->update_at(i, forecast[i]);

  check_day_part(now);
  return true;
}

/**
 * @brief Refreshes the weather view based on the current model state.
 */
void Weather_controller::update_view()
{
  view->show(*model);
}

/**
 * @brief Determines the current part of the day and updates the model accordingly.
 * @param now Reference to the current RTC time.
 */
void Weather_controller::check_day_part(DateTime& now)
{
  if (now.hour() < config::day_part_morning_from)
    model->set_day_part(Day_part::night);
  else if (now.hour() >= config::day_part_night_next_from)
    model->set_day_part(Day_part::night_next_day);
  else if (now.hour() > config::day_part_afternoon_until)
    model->set_day_part(Day_part::evening);
  else if (now.hour() > config::day_part_morning_until)
    model->set_day_part(Day_part::afternoon);
  else
    model->set_day_part(Day_part::morning);
}