/**
 * @file main.cpp
 * @brief Application entry point — initializes all subsystems and runs the main event loop.
 */

#include "RTClib.h"
#include "alarm_controller.h"
#include "alarm_model.h"
#include "alarm_trigger.h"
#include "alarm_view.h"
#include "audio.h"
#include "calendar_controller.h"
#include "calendar_model.h"
#include "calendar_view.h"
#include "clock_controller.h"
#include "clock_model.h"
#include "clock_view.h"
#include "config.h"
#include "config_storage.h"
#include "firmware_update.h"
#include "http_server.h"
#include "logger.h"
#include "lvgl.h"
#include "net_check.h"
#include "screen.h"
#include "sd_config_fs.h"
#include "ui/ui.h"
#include "weather_controller.h"
#include "weather_model.h"
#include "weather_view.h"
#include "wifi_diag.h"
#include "wifi_event_queue.h"
#include "wifi_log_filter.h"
#include "wifi_reconnect_policy.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <esp_mac.h>
#include <ESPmDNS.h>
#include <esp_wifi.h>
#include <HTTPClient.h>
#include <SD.h>
#include <SPI.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <WiFiUdp.h>
#include <time.h>
#include <vector>

enum class State
{
  alarm,
  normal,
  AP,
  welcome_screen
};

Screen screen; ///< E-ink screen driver instance.
DateTime screen_reffresh_time(2000, 1, 1, 3, 0); ///< Time of day at which a full screen clear is triggered (03:00).

SPIClass spi = SPIClass(HSPI); ///< HSPI bus instance used by the SD card.

Audio audio; ///< Audio playback driver instance.
DynamicJsonDocument docs(19508); ///< Shared JSON document buffer.

Alarm_model alarm_model; ///< Data model for alarm state.
Alarm_view alarm_view(&screen); ///< View responsible for rendering alarm information.
Alarm_controller alarm_controller(&alarm_model, &alarm_view); ///< Controller managing alarm logic.

Calendar_model calendar_model; ///< Data model for calendar events.
Calendar_view calendar_view(&screen); ///< View responsible for rendering calendar events.
Calendar_controller calendar_controller(&calendar_model, &calendar_view,
                                        &alarm_controller); ///< Controller managing calendar fetching and display.

Clock_model clock_model; ///< Data model for time and Wi-Fi configuration.
Clock_view clock_view(&screen); ///< View responsible for rendering the clock.
Clock_controller clock_controller(&clock_view, &clock_model); ///< Controller managing clock synchronization and display.

Weather_model weather_model; ///< Data model for weather forecast.
WebServer server(80); ///< HTTP server listening on port 80.
HttpServer httpServer(server, clock_model, weather_model, calendar_model, audio); ///< Application-level HTTP/MQTT server wrapper.

Weather_view weather_view(&screen); ///< View responsible for rendering weather data.
Weather_controller weather_controller(&weather_model, &weather_view, &httpServer); ///< Controller managing weather fetching and display.

State state; ///< Current application state.

static bool btn_stable_state = false; ///< Debounced (stable) button state.
static bool btn_raw_state = false; ///< Raw (non-debounced) button reading.
static unsigned long btn_change_time = 0; ///< Timestamp of the last raw button state change (ms).
static int cal_counter = 9;         ///< Counter for calendar events fetch (fires at >= 10).
static int alarm_cal_counter = 8;   ///< Counter for alarm calendar fetch, offset 1 tick from events.
static int owm_counter = 7;         ///< Counter for the OWM forecast fetch (one request for all days), offset 2 ticks from events.
static int ha_counter = 4;          ///< Counter for Home Assistant weather fetch, offset 5 ticks from events.
static uint8_t http_fail_counter = 0; ///< Consecutive failed fetch minutes; a network check runs at the threshold.

static uint8_t reset_press_count = 0; ///< Number of button presses counted within the reset window.
static unsigned long reset_window_start = 0; ///< Timestamp when the current reset press window started (ms).
static unsigned long boot_time = 0; ///< Timestamp recorded at end of setup(), used for boot-time guards (ms).

static bool alarm_auto_stop = false;       ///< If true, alarm stops automatically after the configured timeout.
static unsigned long alarm_start_ms = 0;   ///< millis() when the current alarm started ringing.

TaskHandle_t audioTaskHandle = nullptr;
static TaskHandle_t ap_task_handle = nullptr;
DNSServer dnsServer; ///< Handle for the FreeRTOS audio playback task.
volatile bool startAlarmAudio = false; ///< Flag set by the main task to start/stop audio playback on Core 1.

struct Check_adapter : Alarm_check
{
  bool check(const DateTime& now) override
  {
    return alarm_controller.check_alarm(now);
  }
} alarm_check_adapter; ///< Bridges Alarm_controller into the Alarm_trigger interface.

struct Mqtt_adapter : Alarm_mqtt
{
  void send_action() override
  {
    httpServer.send_mqtt_action();
  }
} alarm_mqtt_adapter; ///< Bridges HttpServer MQTT call into the Alarm_trigger interface.

struct Audio_adapter : Alarm_audio
{
  void start() override
  {
    audio.start();
  }
  void stop() override
  {
    audio.stop();
  }
  void wait_until_idle() override
  {
    audio.wait_until_idle();
  }
} alarm_audio_adapter; ///< Bridges Audio into the Alarm_trigger interface.

Alarm_trigger alarm_trigger(alarm_check_adapter, alarm_mqtt_adapter, alarm_audio_adapter,
                            startAlarmAudio); ///< Orchestrates the full alarm trigger sequence.

/**
 * @brief Ends a ringing alarm: moves to the next one, stops the audio and returns to the normal state.
 */
static void stop_ringing_alarm()
{
  alarm_controller.advance_alarm();
  alarm_controller.update_view();
  state = State::normal;
  alarm_trigger.stop();
  digitalWrite(config::led_pin, LOW);
}

/**
 * @brief FreeRTOS task that continuously plays alarm audio when the startAlarmAudio flag is set.
 * @param pvParameters Unused task parameter.
 */
void audioTask(void* pvParameters)
{
  for (;;)
  {
    if (startAlarmAudio)
    {
      audio.play_audio();
      vTaskDelay(100 / portTICK_PERIOD_MS);
    }
    else
    {
      vTaskDelay(10 / portTICK_PERIOD_MS);
    }
  }
}

/**
 * @brief Reads the JSON configuration file from the SD card and applies settings to all subsystem models.
 */
void read_config()
{
  Sd_config_fs sd_fs;
  std::string content;
  config_storage::Load_report report;
  const config_storage::Source source = config_storage::load(sd_fs, content, &report);
  const String files = config_storage::summary(report).c_str();
  if (source == config_storage::Source::no_file)
  {
    Logger::warn("CONFIG", "No configuration on the card");
    return;
  }
  if (source == config_storage::Source::corrupted)
  {
    Logger::error("CONFIG", "No usable configuration, check the SD card: " + files);
    httpServer.set_config_warning("Konfiguracja na karcie SD jest uszkodzona. Wpisz ją ponownie, a jeśli błąd wróci, wymień kartę.");
    return;
  }
  if (source == config_storage::Source::backup)
  {
    Logger::warn("CONFIG", "Using the backup: " + files);
    httpServer.set_config_warning("Plik konfiguracji był uszkodzony, wczytano poprzednią kopię. Sprawdź ustawienia i zapisz.");
  }
  else
  {
    Logger::info("CONFIG", "Loaded: " + files);
  }

  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, content.c_str());
  if (error)
  {
    Serial.print("Błąd parsowania JSON: ");
    Serial.println(error.c_str());
    return;
  }

  Wifi_Config wifi_config;
  wifi_config.ssid = doc["ssid"] | "";
  wifi_config.pass = doc["pass"] | "";
  wifi_config.timezone = doc["timezone"];
  clock_model.set_wifi_config(wifi_config);
  Serial.printf("[CONFIG] SSID read: '%s'\n", wifi_config.ssid.c_str());

  Open_weather_config weather_config;
  weather_config.api_key = doc["openweathermap_api_key"] | "";
  weather_config.lat = doc["lat"];
  weather_config.lon = doc["lon"];
  weather_model.set_config(weather_config);

  HA_config ha_config;
  ha_config.ha_host = doc["HA_host"] | "";
  ha_config.ha_port = doc["HA_port"];
  ha_config.ha_token = doc["HA_token"] | "";
  ha_config.ha_user = doc["HA_user"] | "";
  ha_config.ha_pass = doc["HA_pass"] | "";
  ha_config.ha_enitty_weather_name = doc["HA_weather_entity_name"] | "";
  ha_config.ha_entity_clock_name = doc["HA_clock_entity_name"] | "";
  ha_config.mqtt_port = doc["mqtt_port"];
  ha_config.weather_from_ha = doc["weather_from_HA"];
  httpServer.ha_set_config(ha_config);

  google_api_config calendar_config;
  calendar_config.ical_url = doc["ical_url"] | "";
  calendar_config.ical_alarm_url = doc["ical_alarm_url"] | "";
  calendar_model.set_config(calendar_config);

  alarm_auto_stop = doc["alarm_auto_stop"] | false;
  httpServer.set_alarm_auto_stop(alarm_auto_stop);
  bool highlight_ongoing = doc["highlight_ongoing"] | false;
  httpServer.set_highlight_ongoing(highlight_ongoing);
  calendar_view.set_highlight_ongoing(highlight_ongoing);
  bool show_next_day_after_noon = doc["show_next_day_after_noon"] | false;
  httpServer.set_show_next_day_after_noon(show_next_day_after_noon);
  calendar_controller.set_show_next_day_after_noon(show_next_day_after_noon);

  // Own alarm sound (file name in /sounds); empty = the default /ringtone.wav
  httpServer.set_own_sound(String(doc["ringtone"] | ""));

  // Audio config is hard-coded (44100 Hz, 70% volume) — not configurable via web UI
  // Audio_config audio_config;
  // audio_config.sample_rate = doc["sample_rate"];
  // audio_config.volume = doc["volume"];
  // audio.set_config(audio_config);
}

/**
 * @brief Generates a unique device ID string derived from the ESP32 MAC address.
 * @return Twelve-character hexadecimal string representing the device ID.
 */
String get_device_id()
{
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);

  char id[13];
  snprintf(id, sizeof(id), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  return String(id);
}

/**
 * @brief Updates the clock view and triggers alarm state if the alarm time is reached.
 */
void update_clock()
{
  clock_controller.update_view();
  DateTime now;
  clock_controller.get_time(now);

  if (alarm_trigger.try_trigger(now, state == State::AP))
  {
    digitalWrite(config::led_pin, HIGH);
    alarm_start_ms = millis();
    state = State::alarm;
  }
}

static volatile uint8_t last_disconnect_reason = 0; ///< Reason code of the last STA disconnect event (esp_wifi reason).
static volatile uint32_t disconnect_count = 0;      ///< Number of STA disconnect events since boot.
static volatile bool wifi_link_up = false;          ///< Between "got IP" and the next disconnect.
static Wifi_event_queue wifi_events;                ///< Events waiting to be written to the log.
static portMUX_TYPE wifi_events_lock = portMUX_INITIALIZER_UNLOCKED;
static Wifi_reconnect_policy reconnect_policy;
static Disconnect_log_filter disconnect_filter; ///< Merges long series of identical disconnects in the log.
static uint16_t fetch_ok_total = 0;     ///< Successful fetches since the last status entry.
static uint16_t fetch_failed_total = 0; ///< Failed fetches since the last status entry.

/**
 * @brief Wi-Fi event callback; only stores the event (no SD/logging here: runs in the event task).
 */
static void on_wifi_event(arduino_event_id_t event, arduino_event_info_t info)
{
  Wifi_event entry = {static_cast<uint32_t>(millis()), false, 0};
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED)
  {
    entry.reason = info.wifi_sta_disconnected.reason;
    last_disconnect_reason = entry.reason;
    disconnect_count = disconnect_count + 1;
    wifi_link_up = false;
  }
  else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP)
  {
    entry.connected = true;
    wifi_link_up = true;
  }
  else
  {
    return;
  }
  portENTER_CRITICAL(&wifi_events_lock);
  wifi_events.push(entry);
  portEXIT_CRITICAL(&wifi_events_lock);
}

/**
 * @brief Writes the line that replaces a series of identical disconnects (nothing if the series had no repeats).
 */
static void log_disconnect_summary(const Disconnect_log_filter::Result& result)
{
  if (result.suppressed == 0)
    return;
  Logger::info("WIFI", "Disconnect reason " + String(result.reason) + " (" +
                           WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(result.reason)) + ") repeated " +
                           String(result.suppressed) + " more times in " + String(result.span_ms / 1000) + " s");
}

/**
 * @brief Writes the queued Wi-Fi events to the log: every disconnect with its reason and how long the link was down.
 *        Identical disconnects within a minute are counted instead of logged one by one.
 */
static void log_wifi_events()
{
  static bool down = false;
  static uint32_t down_since_ms = 0;
  Wifi_event event;
  Wifi_event next;

  log_disconnect_summary(disconnect_filter.on_tick(millis()));
  while (true)
  {
    portENTER_CRITICAL(&wifi_events_lock);
    const bool found = wifi_events.pop(event);
    uint16_t repeats = 1;
    // identical disconnects waiting one after another become one line
    while (found && !event.connected && wifi_events.peek(next) && !next.connected && next.reason == event.reason)
    {
      wifi_events.pop(next);
      ++repeats;
    }
    const uint32_t dropped = wifi_events.take_dropped();
    portEXIT_CRITICAL(&wifi_events_lock);

    if (dropped > 0)
      Logger::warn("WIFI", String(dropped) + " events not logged (queue full)");
    if (!found)
      return;

    const Disconnect_log_filter::Result filtered =
        event.connected ? disconnect_filter.on_link_up() : disconnect_filter.on_disconnect(event.reason, event.at_ms);
    log_disconnect_summary(filtered);
    if (!filtered.log_event)
      continue;

    const uint32_t age_s = (millis() - event.at_ms) / 1000;
    String msg;
    if (event.connected)
    {
      msg = "Link up, IP " + WiFi.localIP().toString();
      if (down)
        msg += ", down for " + String((event.at_ms - down_since_ms) / 1000) + " s";
      down = false;
    }
    else
    {
      msg = "Disconnect reason " + String(event.reason) + " (" +
            WiFi.disconnectReasonName(static_cast<wifi_err_reason_t>(event.reason)) + ")";
      if (repeats > 1)
        msg += " x" + String(repeats);
      if (!down)
      {
        down = true;
        down_since_ms = event.at_ms;
      }
    }
    if (age_s > 1)
      msg += ", " + String(age_s) + " s ago";
    Logger::info("WIFI", msg);
  }
}

/**
 * @brief Describes the access point the station is connected to: the last 3 bytes of its address, the security mode and the
 *        channel width. A changing address tail shows a switch between access points (mesh, repeater); the whole address is
 *        not logged because the log may be sent to someone else.
 * @return Text starting with ", AP ", or an empty string when not connected.
 */
static String describe_access_point()
{
  wifi_ap_record_t ap;
  if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK)
    return "";
  const char* security = "?";
  switch (ap.authmode)
  {
    case WIFI_AUTH_OPEN:
      security = "OPEN";
      break;
    case WIFI_AUTH_WEP:
      security = "WEP";
      break;
    case WIFI_AUTH_WPA_PSK:
      security = "WPA";
      break;
    case WIFI_AUTH_WPA2_PSK:
      security = "WPA2";
      break;
    case WIFI_AUTH_WPA_WPA2_PSK:
      security = "WPA/WPA2";
      break;
    case WIFI_AUTH_WPA3_PSK:
      security = "WPA3";
      break;
    case WIFI_AUTH_WPA2_WPA3_PSK:
      security = "WPA2/WPA3";
      break;
    default:
      break;
  }
  const char* width = ap.second == WIFI_SECOND_CHAN_NONE ? "HT20" : (ap.second == WIFI_SECOND_CHAN_ABOVE ? "HT40+" : "HT40-");
  char text[64];
  snprintf(text, sizeof(text), ", AP ..:%02X:%02X:%02X %s %s", ap.bssid[3], ap.bssid[4], ap.bssid[5], security, width);
  return String(text);
}

/**
 * @brief Writes Wi-Fi signal quality and heap state to the log (RSSI, channel, disconnect count/reason, free heap, access point).
 * @param why Short label of the situation that triggered the entry.
 */
static void log_wifi_status(const String& why)
{
  String msg = why + " | RSSI " + String(WiFi.RSSI()) + " dBm, ch " + String(WiFi.channel()) + ", disc " +
               String((uint32_t)disconnect_count) + " (last reason " + String((uint8_t)last_disconnect_reason) + "), heap " +
               String(ESP.getFreeHeap()) + " (min " + String(ESP.getMinFreeHeap()) + ")" + describe_access_point();
  Logger::info("WIFI", msg);
}

/**
 * @brief Switches the Wi-Fi radio off and on again and reconnects with the stored credentials.
 *        For a stuck driver, which a plain reconnect does not cure.
 */
static void restart_wifi_radio()
{
  Wifi_Config wifi_config;
  clock_model.get_wifi_config(wifi_config);
  if (wifi_config.ssid.length() == 0)
    return;
  WiFi.disconnect(true, false);
  delay(1000);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(wifi_config.ssid.c_str(), wifi_config.pass.c_str());
}

/**
 * @brief Carries out what the reconnect policy decided.
 * @param link_up Whether the link was reported as up when the decision was made.
 */
static void apply_reconnect_action(Wifi_reconnect_policy::Action action, bool link_up)
{
  if (action == Wifi_reconnect_policy::Action::reconnect)
  {
    log_wifi_status(link_up ? "Gateway silent, reconnecting" : "No connection for 5 min, reconnecting");
    WiFi.reconnect();
  }
  else if (action == Wifi_reconnect_policy::Action::reset_radio)
  {
    log_wifi_status("No working link for 15 min, restarting Wi-Fi");
    restart_wifi_radio();
  }
}

/**
 * @brief LVGL timer callback (every 2 min): checks that the gateway answers while the link is up, steps in when the link
 *        or the gateway stays silent, and logs the signal quality every 10 min.
 * @param timer Pointer to the LVGL timer that fired this callback.
 */
static void wifi_watchdog(lv_timer_t* timer)
{
  static uint8_t status_tick = 0;
  if (state == State::AP || state == State::welcome_screen || state == State::alarm)
  {
    return;
  }
  const bool connected = WiFi.status() == WL_CONNECTED && wifi_link_up;
  Wifi_reconnect_policy::Action action;
  if (connected)
  {
    const bool gateway_replied = gateway_answers();
    if (!gateway_replied && reconnect_policy.gateway_known())
      Logger::warn("WIFI", "Gateway does not answer ping");
    action = reconnect_policy.on_gateway_check(gateway_replied, millis());
  }
  else
  {
    action = reconnect_policy.on_link_down(millis());
  }
  apply_reconnect_action(action, connected);

  // Watchdog runs every 2 min; log signal quality every 10 min to keep the log small.
  if (++status_tick >= 5)
  {
    status_tick = 0;
    log_wifi_status(String(connected ? "status" : "status (no connection)") + ", fetch ok " + String(fetch_ok_total) + " failed " +
                    String(fetch_failed_total));
    fetch_ok_total = 0;
    fetch_failed_total = 0;
  }
}

/**
 * @brief Counts a fetch result.
 * @return The result, unchanged.
 */
static bool note_fetch(bool ok)
{
  if (ok)
  {
    ++fetch_ok_total;
    reconnect_policy.on_fetch_success();
  }
  else
  {
    ++fetch_failed_total;
  }
  return ok;
}

/**
 * @brief Writes the state of the network after a whole series of failed fetches, to find the failing step.
 *        Diagnostic only: the watchdog decides about a reconnect.
 */
static void handle_failed_series()
{
  log_wifi_status("5 failed fetches in a row");
  if (WiFi.status() != WL_CONNECTED || !wifi_link_up)
    return; // the library and the watchdog take care of a dropped link

  static bool check_weather_host = false;
  check_weather_host = !check_weather_host; // alternate between the two servers
  check_network(check_weather_host ? "api.openweathermap.org" : "inzynierdomu.pl");
}

/**
 * @brief LVGL timer callback that updates the clock and periodically fetches weather and calendar data.
 * @param timer Pointer to the LVGL timer that fired this callback.
 */
static void update_date(lv_timer_t* timer)
{
  if (state == State::welcome_screen || state == State::AP)
  {
    return;
  }
  update_clock();
  if (state == State::alarm)
    return;

  DateTime now;
  clock_controller.get_time(now);

  bool fetch_ok = true;

  if (cal_counter >= 10)
  {
    if (!note_fetch(calendar_controller.fetch_events(now)))
      fetch_ok = false;
    calendar_controller.update_view(now);
    cal_counter = 0;
  }
  else
  {
    cal_counter++;
  }

  if (alarm_cal_counter >= 10)
  {
    if (!note_fetch(calendar_controller.fetch_alarms(now)))
      fetch_ok = false;
    alarm_controller.update_view();
    alarm_cal_counter = 0;
  }
  else
  {
    alarm_cal_counter++;
  }

  if (owm_counter >= 10)
  {
    if (!note_fetch(weather_controller.fetch_weather(now)))
      fetch_ok = false;
    weather_controller.update_view();
    owm_counter = 0;
  }
  else
  {
    owm_counter++;
  }

  if (ha_counter >= 10 && httpServer.is_weather_from_ha())
  {
    httpServer.get_ha_weather();
    ha_counter = 0;
  }
  else
  {
    ha_counter++;
  }

  if (!fetch_ok)
  {
    http_fail_counter++;
    if (http_fail_counter >= 5)
    {
      http_fail_counter = 0;
      handle_failed_series();
    }
  }
  else
  {
    http_fail_counter = 0;
  }
}

/**
 * @brief Initializes serial port, SD card, logger, and logs the reset reason.
 */
static void init_hardware()
{
  Serial.begin(115200);
  delay(3000); // DEBUG: wait for serial monitor
  Serial.println("=== SETUP START ===");

  pinMode(config::sd_power_pin, OUTPUT);
  digitalWrite(config::sd_power_pin, HIGH);
  delay(10);
  spi.begin(39, 13, 40);
  if (!SD.begin(config::sd_cs_pin, spi, 80000000))
    Serial.println("no SD card");
  else
    Serial.println("SD card ok");

  Logger::setup("/logs.txt", 150);
  // set before the first entry: after a software reset the system time survives, the time zone does not
  setenv("TZ", config::time_zone, 1);
  tzset();

  esp_reset_reason_t reset_reason = esp_reset_reason();
  {
    const char* reset_str = "UNKNOWN";
    switch (reset_reason)
    {
      case ESP_RST_POWERON:
        reset_str = "POWERON";
        break;
      case ESP_RST_SW:
        reset_str = "SW_RESET";
        break;
      case ESP_RST_PANIC:
        reset_str = "PANIC";
        break;
      case ESP_RST_INT_WDT:
        reset_str = "INT_WDT";
        break;
      case ESP_RST_TASK_WDT:
        reset_str = "TASK_WDT";
        break;
      case ESP_RST_WDT:
        reset_str = "WDT";
        break;
      case ESP_RST_BROWNOUT:
        reset_str = "BROWNOUT";
        break;
      case ESP_RST_SDIO:
        reset_str = "SDIO";
        break;
      default:
        break;
    }
    bool is_error = (reset_reason == ESP_RST_PANIC || reset_reason == ESP_RST_INT_WDT || reset_reason == ESP_RST_TASK_WDT ||
                     reset_reason == ESP_RST_WDT || reset_reason == ESP_RST_BROWNOUT);
    String msg = String(reset_str) + " | version: " + config::version;
    if (is_error)
      Logger::error("BOOT", msg);
    else
      Logger::info("BOOT", msg);
  }
}

/**
 * @brief Starts the device as a Wi-Fi access point with a fixed SSID and password.
 */
static void start_ap_mode()
{
  WiFi.mode(WIFI_AP);
  delay(100);
  bool ap_ok = WiFi.softAP("EInkClock-AP", "inzynier_domu");
  WiFi.setSleep(false);
  dnsServer.start(53, "*", WiFi.softAPIP());
  Serial.print("AP started: ");
  Serial.println(ap_ok ? "YES" : "NO");
  Serial.print("AP IP: ");
  Serial.println(WiFi.softAPIP());
  state = State::AP;
}

/**
 * @brief Collects data about a failed STA connection (disconnect reason, network scan) and logs it with a hint.
 *        SSID and password are never written to the log, only their lengths.
 * @param config Wi-Fi credentials used for the failed attempt.
 */
static void diagnose_wifi_failure(const Wifi_Config& config)
{
  const uint8_t reason = last_disconnect_reason; // read first: our own disconnect() raises a new event
  const bool ssid_spaces = config.ssid.startsWith(" ") || config.ssid.endsWith(" ");
  const bool pass_spaces = config.pass.startsWith(" ") || config.pass.endsWith(" ");
  Logger::warn("WIFI", "Connect failed: reason " + String(reason) + ", ssid len " + String(config.ssid.length()) +
                           (ssid_spaces ? " (outer space)" : "") + ", pass len " + String(config.pass.length()) +
                           (pass_spaces ? " (outer space)" : ""));

  WiFi.disconnect();
  delay(100);
  const int count = WiFi.scanNetworks(false, true);

  wifi_diag::Network_match match = count < 0 ? wifi_diag::Network_match::scan_failed : wifi_diag::Network_match::not_found;
  int rssi = 0;
  int channel = 0;
  int auth = 0;
  String wanted = config.ssid;
  wanted.trim();
  for (int i = 0; i < count; ++i)
  {
    String name = WiFi.SSID(i);
    if (name == config.ssid)
    {
      // several access points may share a name: report the strongest one
      if (match != wifi_diag::Network_match::found || WiFi.RSSI(i) > rssi)
      {
        rssi = WiFi.RSSI(i);
        channel = WiFi.channel(i);
        auth = static_cast<int>(WiFi.encryptionType(i));
      }
      match = wifi_diag::Network_match::found;
    }
    else if (match == wifi_diag::Network_match::not_found)
    {
      name.trim();
      if (name.equalsIgnoreCase(wanted))
        match = wifi_diag::Network_match::similar_name;
    }
  }
  WiFi.scanDelete();

  String scan;
  if (match == wifi_diag::Network_match::found)
    scan = "Scan: network visible, RSSI " + String(rssi) + " dBm, ch " + String(channel) + ", auth " + String(auth);
  else if (match == wifi_diag::Network_match::scan_failed)
    scan = "Scan failed: " + String(count);
  else if (match == wifi_diag::Network_match::similar_name)
    scan = "Scan: only a similar name visible (" + String(count) + " networks)";
  else
    scan = "Scan: network not visible (" + String(count) + " networks)";
  Logger::warn("WIFI", scan);

  const char* hint = wifi_diag::failure_hint(reason, match, rssi);
  Logger::warn("WIFI", hint);
  httpServer.set_wifi_error(hint);
}

/**
 * @brief Connects to Wi-Fi in STA mode using stored credentials, or falls back to AP mode on timeout or missing SSID.
 */
static void init_wifi()
{
  Wifi_Config wifi_config;
  clock_model.get_wifi_config(wifi_config);

  if (wifi_config.ssid.length() == 0)
  {
    Serial.println("Brak SSID, uruchamiam AP");
    start_ap_mode();
    return;
  }

  Serial.println("SSID ustawione, lacze jako STA");
  WiFi.onEvent(on_wifi_event);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false); // modem sleep adds latency and packet loss (ping); the device is mains powered
  WiFi.setAutoReconnect(true);
  WiFi.begin(wifi_config.ssid.c_str(), wifi_config.pass.c_str());
  unsigned long wifi_start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifi_start < 60000)
  {
    delay(500);
    Serial.print(".");
    log_wifi_events();
  }

  if (WiFi.status() == WL_CONNECTED)
  {
    Serial.println("WiFi connected");
    Serial.print("IP:");
    Serial.println(WiFi.localIP());
    log_wifi_status("connected");
    state = State::welcome_screen;
    return;
  }

  Logger::warn("WIFI", "Connection timeout, falling back to AP mode");
  diagnose_wifi_failure(wifi_config);
  start_ap_mode();
}

/**
 * @brief Derives the device ID from the MAC address and propagates it to the HTTP server and calendar model.
 */
static void apply_device_id()
{
  String deviceId = get_device_id();
  httpServer.set_device_id(deviceId);

  google_api_config calendar_config;
  calendar_model.get_config(calendar_config); // preserve ical_url from read_config()
  calendar_config.device_id = deviceId;
  calendar_model.set_config(calendar_config);

  Serial.print("Device ID: ");
  Serial.println(deviceId);
}

/**
 * @brief Initializes the clock, screen, calendar and clock views, and registers LVGL periodic timers.
 */
static void init_subsystems()
{
  clock_controller.setup_clock();
  screen.setup_screen();
  calendar_view.setup_calendar_list();
  clock_view.setup_calendar_list();

  lv_timer_create(update_date, 60000, NULL);
  lv_timer_create(wifi_watchdog, 120000, NULL);
  delay(1000);
}

/**
 * @brief Configures GPIO pins for the alarm button, main button, and LED; initialises debounce state variables.
 */
static void init_gpio()
{
  pinMode(config::alarm_enable_button_pin, INPUT);
  pinMode(config::btn_pin, INPUT_PULLDOWN);
  pinMode(config::led_pin, OUTPUT);
  digitalWrite(config::led_pin, LOW);

  btn_stable_state = digitalRead(config::btn_pin);
  btn_raw_state = btn_stable_state;
  btn_change_time = millis();
  reset_press_count = 0;
  reset_window_start = 0;
  boot_time = millis();
  cal_counter = 8;
  alarm_cal_counter = 7;
  owm_counter = 6;
  ha_counter = 3;
}

/**
 * @brief Initializes the audio driver and launches the audio playback task on Core 1.
 */
static void init_audio()
{
  if (state == State::AP)
    return;
  audio.setup();
  xTaskCreatePinnedToCore(audioTask, "audioTask", 4096, nullptr, 1, &audioTaskHandle, 1);
}

/**
 * @brief FreeRTOS task that handles DNS and HTTP in AP mode.
 * Runs independently so the main loop does not need to poll handleClient().
 */
static void ap_server_task(void*)
{
  for (;;)
  {
    dnsServer.processNextRequest();
    server.handleClient();
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

/**
 * @brief Silences the alarm before a firmware upload, so that audio does not read the SD card while the file is written.
 */
static void stop_alarm_for_upload()
{
  if (state != State::alarm)
    return;
  Logger::info("ALARM", "Stopped by firmware upload");
  stop_ringing_alarm();
}

/**
 * @brief Makes the config page reachable by name (http://budzik.local), in the home network and in AP mode.
 *        Android does not resolve .local names, so the address on the screen stays the universal way in.
 */
static void init_mdns()
{
  if (!MDNS.begin(config::mdns_hostname))
  {
    Logger::warn("MDNS", "Could not start mDNS");
    return;
  }
  MDNS.addService("http", "tcp", 80);
  Logger::info("MDNS", String("Config page at http://") + config::mdns_hostname + ".local");
}

/**
 * @brief Registers the HA clock entity (when not in AP mode) and starts the HTTP server.
 */
static void init_http_server()
{
  init_mdns();
  httpServer.set_upload_start_hook(stop_alarm_for_upload);
  if (state == State::AP)
  {
    httpServer.setup_captive_portal();
    httpServer.begin();
    xTaskCreatePinnedToCore(ap_server_task, "apTask", 4096, nullptr, 2, &ap_task_handle, 1);
  }
  else
  {
    httpServer.entity_clock_setup();
    httpServer.begin();
  }
}

/**
 * @brief Sets the initial Wi-Fi status label, flushes the LVGL frame, and turns on the boot LED.
 */
static void init_ui_status()
{
  if (state == State::welcome_screen)
  {
    String ip = "IP: " + WiFi.localIP().toString();
    lv_label_set_text(ui_labwifistatus, ip.c_str());
  }
  else if (state == State::AP)
  {
    lv_label_set_text(ui_labwifistatus, "Access point");
  }

  lv_timer_handler(); // flush pending lv_screen_load(ui_Screen2) before loop starts
  digitalWrite(config::led_pin, HIGH);
}

void setup()
{
  init_hardware();

  if (checkAndPerformUpdateFromSD())
    return;

  read_config();
  init_wifi();
  apply_device_id();
  init_subsystems();
  init_gpio();
  init_audio();
  init_http_server();
  init_ui_status();
}

/**
 * @brief Reads the button state with debounce filtering and reports a stable edge.
 * @return true when a debounced button edge is detected, false otherwise.
 */
bool check_button()
{
  bool reading = digitalRead(config::btn_pin);
  if (reading != btn_raw_state)
  {
    btn_raw_state = reading;
    btn_change_time = millis();
  }
  if (btn_raw_state != btn_stable_state && millis() - btn_change_time > config::btn_debounce_ms)
  {
    btn_stable_state = btn_raw_state;
    Serial.printf("[BTN] edge detected, stable=%d t=%lu\n", btn_stable_state, millis());
    return true;
  }
  return false;
}

/**
 * @brief Checks whether the button has been pressed enough times within the reset window to trigger a config reset.
 * @return true if the reset threshold was reached, false otherwise.
 */
bool check_reset_sequence()
{
  if (millis() - boot_time < 3000)
  {
    Serial.printf("[RST] blocked (boot protection), t=%lu boot=%lu\n", millis(), boot_time);
    return false;
  }

  unsigned long now = millis();
  if (reset_press_count == 0 || (now - reset_window_start > config::reset_window_ms))
  {
    reset_press_count = 1;
    reset_window_start = now;
    Serial.println("[RST] count=1 (new window)");
    return false;
  }
  reset_press_count++;
  Serial.printf("[RST] count=%d\n", reset_press_count);
  if (reset_press_count >= config::reset_press_count_threshold)
  {
    reset_press_count = 0;
    Serial.println("[RST] TRIGGERED - clearing config!");
    return true;
  }
  return false;
}

/**
 * @brief Clears only the Wi-Fi credentials (ssid, pass) from the config file, leaving all other
 *        settings intact. This allows the device to enter AP mode for re-pairing without losing
 *        calendar URLs, API keys, and other configuration.
 */
void clear_config()
{
  Sd_config_fs sd_fs;
  std::string content;
  config_storage::load(sd_fs, content); // empty when there is nothing usable
  JsonDocument doc;
  deserializeJson(doc, content.c_str()); // ignore errors, fields will just be absent
  doc["ssid"] = "";
  doc["pass"] = "";

  std::string cleared;
  serializeJson(doc, cleared);
  // saved twice so that the backup cannot bring the old Wi-Fi credentials back
  config_storage::Save_error error = config_storage::Save_error::none;
  if (config_storage::save(sd_fs, cleared, &error) && config_storage::save(sd_fs, cleared, &error))
    Serial.println("Config cleared (WiFi credentials only)");
  else
    Logger::error("CONFIG", String("Failed to clear Wi-Fi credentials, check the SD card: ") + config_storage::describe(error));
}

void loop()
{
  log_wifi_events();
  if (state == State::AP)
  {
    vTaskDelay(pdMS_TO_TICKS(100)); // ap_server_task handles DNS and HTTP
    return;
  }

  bool btn_edge = check_button();

  lv_timer_handler();
  clock_controller.poll_ntp();
  taskYIELD();
  if (state == State::alarm)
  {
    bool auto_stop_fired = alarm_auto_stop && (millis() - alarm_start_ms >= config::alarm_auto_stop_ms);
    if (btn_edge || auto_stop_fired)
    {
      if (auto_stop_fired)
        Logger::info("ALARM", "Auto-stop after 5 min");
      stop_ringing_alarm();
      Audio_error audio_err = audio.take_last_error();
      if (audio_err == Audio_error::file_not_found)
        Logger::error("AUDIO", "Alarm file not found on SD");
      else if (audio_err == Audio_error::mutex_timeout)
        Logger::error("AUDIO", "SD mutex timeout during alarm");
      else if (audio_err == Audio_error::own_sound_missing)
        Logger::warn("AUDIO", "Chosen own sound not found, the default sound was played");
    }
  }
  else if (state == State::welcome_screen)
  {
    if (btn_edge)
    {
      if (check_reset_sequence())
      {
        Logger::warn("BOOT", "Config cleared by button");
        clear_config();
        ESP.restart();
      }
      else
      {
        digitalWrite(config::led_pin, LOW);
        lv_scr_load(ui_Screen1);
        state = State::normal;
      }
    }
  }
  else if (state == State::normal)
  {
    if (btn_edge)
    {
      if (check_reset_sequence())
      {
        Logger::warn("BOOT", "Config cleared by button");
        clear_config();
        ESP.restart();
      }
      else
      {
        digitalWrite(config::led_pin, HIGH);
        alarm_controller.toggle_alarm();
        alarm_controller.update_view();
        digitalWrite(config::led_pin, LOW);
      }
    }
  }

  if (clock_controller.is_it_now(screen_reffresh_time))
  {
    // The 03:00 minute lasts 60 s and loop() runs many times in it: run the nightly tasks once per day,
    // whether or not the NTP sync succeeds (a failure is logged and retried the next night).
    static uint32_t last_nightly_date = 0;
    DateTime today;
    clock_controller.get_time(today);
    const uint32_t today_key = today.year() * 10000UL + today.month() * 100UL + today.day();
    if (today_key != last_nightly_date)
    {
      last_nightly_date = today_key;
      screen.full_clear();
      clock_controller.sync_ntp_to_rtc();
    }
  }
  server.handleClient();
}
