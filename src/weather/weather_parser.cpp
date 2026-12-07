/**
 * @file weather_parser.cpp
 * @brief Implementation of the One Call 3.0 daily forecast parser.
 */

#include "weather_parser.h"

#include <ArduinoJson.h>
#include <math.h>

static int8_t to_int8(float value)
{
  const float rounded = roundf(value);
  if (rounded > 127.0f)
    return 127;
  if (rounded < -128.0f)
    return -128;
  return static_cast<int8_t>(rounded);
}

static uint8_t to_uint8(float value)
{
  if (value <= 0.0f)
    return 0;
  const float rounded = roundf(value);
  return rounded > 255.0f ? 255 : static_cast<uint8_t>(rounded);
}

bool parse_onecall_daily(const char* json, Simple_weather* out, size_t days)
{
  if (json == nullptr || out == nullptr || days == 0)
    return false;

  // keep only what is used; the rest of the response (alerts, hourly data) is dropped while parsing
  JsonDocument filter;
  JsonObject day_filter = filter["daily"].add<JsonObject>();
  day_filter["temp"] = true;
  day_filter["clouds"] = true;
  day_filter["rain"] = true;
  day_filter["snow"] = true;

  JsonDocument doc;
  if (deserializeJson(doc, json, DeserializationOption::Filter(filter)))
    return false;

  JsonArray daily = doc["daily"].as<JsonArray>();
  if (daily.isNull() || daily.size() < days)
    return false;

  Simple_weather parsed[16] = {};
  if (days > 16)
    return false;

  for (size_t i = 0; i < days; ++i)
  {
    JsonObject day = daily[i];
    JsonObject temp = day["temp"];
    if (temp["night"].isNull() || temp["morn"].isNull() || temp["day"].isNull() || temp["eve"].isNull())
      return false;

    parsed[i].temperature_night = to_int8(temp["night"].as<float>());
    parsed[i].temperature_morning = to_int8(temp["morn"].as<float>());
    parsed[i].temperature_afternoon = to_int8(temp["day"].as<float>());
    parsed[i].temperature_evening = to_int8(temp["eve"].as<float>());
    parsed[i].cloud_cover = to_uint8(day["clouds"].as<float>());
    parsed[i].precipitation = to_uint8(day["rain"].as<float>() + day["snow"].as<float>());
  }

  // the model is touched only after the whole response was read correctly
  for (size_t i = 0; i < days; ++i)
    out[i] = parsed[i];
  return true;
}
