/**
 * @file weather_parser.h
 * @brief Parsing of the OpenWeather One Call 3.0 response (daily forecast) into the weather model structures.
 */

#pragma once
#include "weather_model.h"

#include <stddef.h>

/**
 * @brief Parses the "daily" array of a One Call 3.0 response (requested with units=metric).
 *        Mapping: temp.night/morn/day/eve -> night/morning/afternoon/evening, clouds -> cloud_cover,
 *        rain + snow (mm) -> precipitation (rounded, limited to 255).
 * @param json Response body.
 * @param out Array that receives the forecast for consecutive days, starting with today.
 * @param days Number of days to read (the array must hold at least that many entries).
 * @return true when the body is valid JSON and "daily" holds at least `days` entries with temperatures.
 */
bool parse_onecall_daily(const char* json, Simple_weather* out, size_t days);
