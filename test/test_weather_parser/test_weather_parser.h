#pragma once

#include <Arduino.h>
#include "weather_parser.h"

#include "gtest/gtest.h"

struct Weather_parser_test : public ::testing::Test
{
  protected:
  Weather_parser_test() {}

  Simple_weather out[3] = {};
};
