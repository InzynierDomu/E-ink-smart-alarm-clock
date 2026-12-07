/**
 * @file weather_controller.h
 * @brief Weather controller for fetching forecast data and updating the weather view.
 */

#pragma once
#include "RTClib.h"
#include "http_server.h"
#include "weather_model.h"
#include "weather_view.h"

class Weather_controller
{
  public:
  Weather_controller(Weather_model* model, Weather_view* view, HttpServer* _http_server);
  bool fetch_weather(DateTime& now);
  void update_view();

  private:
  void check_day_part(DateTime& now);

  Weather_model* model;
  Weather_view* view;
  HttpServer* http_server;
};