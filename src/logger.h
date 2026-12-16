/**
 * @file logger.h
 * @brief Logger interface for writing messages to an SD card with INFO/WARN/ERROR levels.
 */

#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

enum class LogLevel
{
  INFO,
  WARN,
  ERROR
};

class Logger
{
  public:
  static void setup(const String& path = "/logs.txt", size_t max_kb = 50);
  static void info(const String& tag, const String& msg);
  static void warn(const String& tag, const String& msg);
  static void error(const String& tag, const String& msg);
  static const String& path();
  /// File with the previous log: the current file moves here when it gets full, the older history is deleted.
  static const String& old_path();

  private:
  static void write(LogLevel level, const String& tag, const String& msg);
  static void rotate_if_needed();
  static void flush_buffer();
  static String timestamp();

  static String _path;
  static String _old_path;
  static size_t _max_bytes;
  static SemaphoreHandle_t _sd_mutex;
};
