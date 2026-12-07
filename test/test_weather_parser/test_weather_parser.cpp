#include "test_weather_parser.h"

#include "weather_parser.cpp"

static const char* sample =
    "{\"lat\":50.0,\"lon\":19.0,\"timezone\":\"Europe/Warsaw\","
    "\"daily\":["
    "{\"dt\":1,\"summary\":\"x\",\"temp\":{\"day\":5.4,\"min\":-1.0,\"max\":6.0,\"night\":-0.6,\"eve\":3.5,\"morn\":0.4},"
    "\"clouds\":82,\"pop\":0.9,\"rain\":2.4,\"snow\":0.3},"
    "{\"dt\":2,\"temp\":{\"day\":-3.5,\"night\":-8.2,\"eve\":-5.0,\"morn\":-9.6},\"clouds\":0},"
    "{\"dt\":3,\"temp\":{\"day\":20.0,\"night\":10.0,\"eve\":15.0,\"morn\":12.0},\"clouds\":100,\"rain\":300.0},"
    "{\"dt\":4,\"temp\":{\"day\":1,\"night\":1,\"eve\":1,\"morn\":1},\"clouds\":1}"
    "],\"alerts\":[{\"event\":\"wind\"}]}";

TEST_F(Weather_parser_test, maps_temperatures_of_the_first_day)
{
  ASSERT_TRUE(parse_onecall_daily(sample, out, 3));
  EXPECT_EQ(out[0].temperature_night, -1);
  EXPECT_EQ(out[0].temperature_morning, 0);
  EXPECT_EQ(out[0].temperature_afternoon, 5);
  EXPECT_EQ(out[0].temperature_evening, 4);
}

TEST_F(Weather_parser_test, rounds_negative_temperatures_away_from_zero_at_half)
{
  ASSERT_TRUE(parse_onecall_daily(sample, out, 3));
  EXPECT_EQ(out[1].temperature_afternoon, -4);
  EXPECT_EQ(out[1].temperature_night, -8);
  EXPECT_EQ(out[1].temperature_morning, -10);
}

TEST_F(Weather_parser_test, cloud_cover_and_precipitation)
{
  ASSERT_TRUE(parse_onecall_daily(sample, out, 3));
  EXPECT_EQ(out[0].cloud_cover, 82);
  EXPECT_EQ(out[0].precipitation, 3); // rain 2.4 + snow 0.3
  EXPECT_EQ(out[1].precipitation, 0); // no rain or snow field
}

TEST_F(Weather_parser_test, precipitation_is_limited_to_255)
{
  ASSERT_TRUE(parse_onecall_daily(sample, out, 3));
  EXPECT_EQ(out[2].precipitation, 255);
  EXPECT_EQ(out[2].cloud_cover, 100);
}

TEST_F(Weather_parser_test, reads_only_requested_number_of_days)
{
  ASSERT_TRUE(parse_onecall_daily(sample, out, 2));
  EXPECT_EQ(out[1].temperature_evening, -5);
  EXPECT_EQ(out[2].temperature_evening, 0); // untouched
}

TEST_F(Weather_parser_test, too_few_days_fails_and_keeps_output)
{
  out[0].temperature_night = 42;
  EXPECT_FALSE(parse_onecall_daily(sample, out, 5));
  EXPECT_EQ(out[0].temperature_night, 42);
}

TEST_F(Weather_parser_test, invalid_json_fails)
{
  EXPECT_FALSE(parse_onecall_daily("<html>504 Gateway Time-out</html>", out, 3));
  EXPECT_FALSE(parse_onecall_daily("{\"daily\":[", out, 3));
  EXPECT_FALSE(parse_onecall_daily("", out, 3));
  EXPECT_FALSE(parse_onecall_daily(nullptr, out, 3));
}

TEST_F(Weather_parser_test, error_object_without_daily_fails)
{
  EXPECT_FALSE(parse_onecall_daily("{\"cod\":401,\"message\":\"Invalid API key\"}", out, 3));
}

TEST_F(Weather_parser_test, missing_temperature_field_fails_and_keeps_output)
{
  const char* body = "{\"daily\":[{\"temp\":{\"day\":1,\"night\":1,\"eve\":1,\"morn\":1}},{\"temp\":{\"day\":1}}]}";
  out[0].temperature_night = 42;
  EXPECT_FALSE(parse_onecall_daily(body, out, 2));
  EXPECT_EQ(out[0].temperature_night, 42);
}
