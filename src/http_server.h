/**
 * @file http_server.h
 * @brief HTTP configuration server and Home Assistant integration via MQTT.
 */

// http_server.h
#pragma once
#include "audio.h"
#include "calendar_model.h"
#include "clock_model.h"
#include "ha_parser.h"
#include "weather_model.h"

#include <PubSubClient.h>
#include <WebServer.h>
#include <WiFi.h>

struct HA_config
{
  String ha_host;
  uint16_t ha_port;
  String ha_token;
  String ha_user;
  String ha_pass;
  String ha_enitty_weather_name;
  String ha_entity_clock_name;
  uint16_t mqtt_port;
  bool weather_from_ha;
};

class HttpServer
{
  public:
  HttpServer(WebServer& server, Clock_model& clock_model, Weather_model& weather_model, Calendar_model& calendar_model, Audio& audio);

  void begin();
  void setup_captive_portal();
  void ha_set_config(HA_config& config);
  int8_t get_ha_weather();
  bool is_weather_from_ha();
  void entity_clock_setup();
  void send_mqtt_action();
  void set_device_id(const String& id)
  {
    device_id_ = id;
  }
  String get_device_id() const
  {
    return device_id_;
  }
  void set_alarm_auto_stop(bool enabled) { alarm_auto_stop_ = enabled; }
  bool get_alarm_auto_stop() const { return alarm_auto_stop_; }
  void set_highlight_ongoing(bool enabled) { highlight_ongoing_ = enabled; }
  bool get_highlight_ongoing() const { return highlight_ongoing_; }
  void set_show_next_day_after_noon(bool enabled) { show_next_day_after_noon_ = enabled; }
  bool get_show_next_day_after_noon() const { return show_next_day_after_noon_; }
  /// Message about the last failed Wi-Fi connection, shown on the config page. Must not contain user data.
  void set_wifi_error(const String& message) { wifi_error_ = message; }
  /// Called when a firmware or sound upload starts (and before an own sound is deleted), so that nothing else keeps using
  /// the SD card (e.g. a ringing alarm).
  void set_upload_start_hook(void (*hook)()) { upload_start_hook_ = hook; }
  /// Chooses the alarm sound by the file name in the sounds folder; an empty name (or an unsafe one) means the default sound.
  void set_own_sound(const String& name);
  String get_own_sound() const { return own_sound_; }
  /// Warning about a damaged configuration file, shown on the config page. Must not contain user data.
  void set_config_warning(const String& message) { config_warning_ = message; }

  private:
  WebServer& server_;
  Clock_model& clock_model_;
  Weather_model& weather_model_;
  Calendar_model& calendar_model_;
  Audio& audio_;
  HA_config ha_config;
  WiFiClient client;
  PubSubClient mqtt_client;
  String device_id_;
  bool alarm_auto_stop_ = false;
  bool highlight_ongoing_ = false;
  bool show_next_day_after_noon_ = false;
  String wifi_error_;
  String config_warning_;
  void (*upload_start_hook_)() = nullptr;
  bool upload_ok_ = false; ///< The firmware file of the current upload was written completely.
  String own_sound_; ///< Name of the chosen own sound in the sounds folder, empty for the default one.
  String sound_upload_name_; ///< Safe name of the sound being uploaded, empty when the upload is refused.
  String sound_upload_message_; ///< Reason of a refused or failed sound upload, shown to the user.
  bool sound_upload_ok_ = false; ///< The sound of the current upload was saved and checked.

  /// MQTT is used only when a Home Assistant host is entered.
  bool is_mqtt_configured() const
  {
    return ha_config.ha_host.length() > 0;
  }

  String buildWifiSection();
  // String buildTimezoneSection();
  String buildWeatherSection();
  String buildGoogleCalendarSection();
  String buildAudioSection();
  String buildHaSection();
  String buildSoundsSection();
  String buildFirmwareUpdateSection();
  String buildLogsSection();
  String buildFooter();

  void handleRoot();
  void handleSave();
  void handleLogs();
  void handleLogsClear();
  void handleUpdateCheck();
  void handleUpdateInstall();
  void handleSoundSelect();
  void handleSoundDelete();
  void handleSoundUploadData();
  void handleSoundUploadDone();
  bool storeOwnSound();

  bool loadConfigJson(JsonDocument& doc);
  bool saveConfigJson(const JsonDocument& doc);
  void updateConfigFromRequest(JsonDocument& doc);
  void mqtt_reconnect();

  String build_ha_request() const;
};
