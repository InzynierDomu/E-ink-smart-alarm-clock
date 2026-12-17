/**
 * @file http_server.cpp
 * @brief Implementation of the HTTP server — configuration page, settings persistence, logging, and HA/MQTT integration.
 */

#include "http_server.h"
#include "online_update.h"

#include "config.h"
#include "config_page_style.h"
#include "html_escape.h"
#include "logger.h"
#include "sd_config_fs.h"
#include "sound_files.h"

#include <ArduinoJson.h>
#include <SD.h>
#include <algorithm>
#include <freertos/semphr.h>
#include <memory>
#include <vector>


extern SemaphoreHandle_t g_sd_mutex;

namespace
{
const char* const sound_tmp_path = "/sounds/.upload.tmp"; ///< Where an uploaded sound is written until it is checked.

/// Holds the SD card mutex for the lifetime of the object.
class Sd_lock
{
  public:
  explicit Sd_lock(uint32_t wait_ms = 5000)
  : taken_(xSemaphoreTake(g_sd_mutex, pdMS_TO_TICKS(wait_ms)) == pdTRUE)
  {}
  ~Sd_lock()
  {
    if (taken_)
      xSemaphoreGive(g_sd_mutex);
  }
  Sd_lock(const Sd_lock&) = delete;
  Sd_lock& operator=(const Sd_lock&) = delete;
  bool ok() const
  {
    return taken_;
  }

  private:
  bool taken_;
};

String own_sound_path(const String& name)
{
  return String(sound_files::folder) + "/" + name;
}

/// True for a name that is already in the form produced by sound_files::sanitize_name.
bool is_safe_sound_name(const String& name)
{
  return !name.isEmpty() && sound_files::sanitize_name(name.c_str()) == name.c_str();
}
} // namespace


/**
 * @brief Initializes the HTTP server with references to models and the audio object.
 * @param server Reference to the WebServer object.
 * @param clock_model Reference to the clock model.
 * @param weather_model Reference to the weather model.
 * @param calendar_model Reference to the calendar model.
 * @param audio Reference to the Audio object.
 */
HttpServer::HttpServer(WebServer& server, Clock_model& clock_model, Weather_model& weather_model, Calendar_model& calendar_model,
                       Audio& audio)
: server_(server)
, clock_model_(clock_model)
, weather_model_(weather_model)
, calendar_model_(calendar_model)
, audio_(audio)
, mqtt_client(client)
{}

/**
 * @brief Registers HTTP handlers and starts the web server.
 */
void HttpServer::begin()
{
  server_.on("/", HTTP_GET, [this]() { this->handleRoot(); });
  server_.on("/save", HTTP_POST, [this]() { this->handleSave(); });
  server_.on("/config_page_style.css", HTTP_GET, [this]() { server_.send(200, "text/css", config_page_style_css); });
  server_.on("/logs", HTTP_GET, [this]() { this->handleLogs(); });
  server_.on("/logs/clear", HTTP_POST, [this]() { this->handleLogsClear(); });
  server_.on("/sounds/select", HTTP_POST, [this]() { this->handleSoundSelect(); });
  server_.on("/sounds/delete", HTTP_POST, [this]() { this->handleSoundDelete(); });
  server_.on(
      "/sounds/upload", HTTP_POST, [this]() { this->handleSoundUploadDone(); }, [this]() { this->handleSoundUploadData(); });

  server_.on("/update/check", HTTP_POST, [this]() { this->handleUpdateCheck(); });
  server_.on("/update/install", HTTP_POST, [this]() { this->handleUpdateInstall(); });
  server_.on(
      "/upload_firmware",
      HTTP_POST,
      [this]() {
        const bool ok = upload_ok_;
        upload_ok_ = false;
        if (!ok)
        {
          Logger::error("OTA", "Firmware upload failed, file not saved");
          server_.send(500,
                       "text/plain; charset=utf-8",
                       "Nie udało się zapisać pliku na karcie SD. Sprawdź kartę i spróbuj ponownie. Firmware nie został zmieniony.");
          return;
        }
        Logger::info("OTA", "Firmware file saved, restarting");
        server_.send(200, "text/plain; charset=utf-8", "OK");
        delay(500);
        ESP.restart();
      },
      [this]() {
        HTTPUpload& upload = server_.upload();
        static File uploadFile;

        if (upload.status == UPLOAD_FILE_START)
        {
          if (upload_start_hook_)
          {
            upload_start_hook_();
          }
          if (SD.exists("/firmware.bin"))
          {
            SD.remove("/firmware.bin");
          }
          uploadFile = SD.open("/firmware.bin", FILE_WRITE);
          upload_ok_ = static_cast<bool>(uploadFile);
          if (!upload_ok_)
          {
            Serial.println("Nie mozna otworzyc /firmware.bin do zapisu");
          }
          else
          {
            Serial.printf("Start uploadu firmware: %s\n", upload.filename.c_str());
          }
        }
        else if (upload.status == UPLOAD_FILE_WRITE)
        {
          if (upload_ok_ && uploadFile.write(upload.buf, upload.currentSize) != upload.currentSize)
          {
            upload_ok_ = false;
            Serial.println("Blad zapisu /firmware.bin");
          }
        }
        else if (upload.status == UPLOAD_FILE_END)
        {
          if (uploadFile)
          {
            uploadFile.close();
          }
          if (upload_ok_)
          {
            // read the size back: a failing card can accept writes and still lose data
            File saved = SD.open("/firmware.bin", FILE_READ);
            upload_ok_ = saved && upload.totalSize > 0 && saved.size() == upload.totalSize;
            if (saved)
            {
              saved.close();
            }
          }
          if (!upload_ok_ && SD.exists("/firmware.bin"))
          {
            SD.remove("/firmware.bin");
          }
          Serial.printf("Firmware upload finished: %s, size=%u, ok=%d\n", upload.filename.c_str(), upload.totalSize, upload_ok_);
        }
        else if (upload.status == UPLOAD_FILE_ABORTED)
        {
          upload_ok_ = false;
          if (uploadFile)
          {
            uploadFile.close();
          }
          if (SD.exists("/firmware.bin"))
          {
            SD.remove("/firmware.bin");
          }
          Serial.println("Upload firmware przerwany");
        }
      });

  server_.begin();
}

/**
 * @brief Registers a catch-all redirect handler for captive portal detection on iOS, Android and Windows.
 */
void HttpServer::setup_captive_portal()
{
  server_.on("/redirect", HTTP_GET, [this]() {
    server_.sendHeader("Location", "http://192.168.4.1/");
    server_.send(302, "text/html", "<a href='http://192.168.4.1/'>Konfiguracja</a>");
  });

  server_.onNotFound([this]() {
    server_.sendHeader("Location", "http://192.168.4.1/");
    server_.send(302, "text/html", "<a href='http://192.168.4.1/'>Konfiguracja</a>");
  });
}

/**
 * @brief Stores the Home Assistant configuration in the HTTP server.
 * @param config Reference to the HA_config structure with configuration data.
 */
void HttpServer::ha_set_config(HA_config& config)
{
  ha_config = config;
}

/**
 * @brief Retrieves the current temperature from a Home Assistant weather entity via HTTP.
 * @return Temperature in degrees Celsius, or 0 on error.
 */
/**
 * @brief Builds an HTTP GET request string for the HA weather entity.
 * @return Full HTTP/1.1 GET request string including authorization header.
 */
String HttpServer::build_ha_request() const
{
  String url = "/api/states/" + String(ha_config.ha_enitty_weather_name);
  return String("GET ") + url + " HTTP/1.1\r\n" + "Host: " + String(ha_config.ha_host) + "\r\n" + "Authorization: Bearer " +
         String(ha_config.ha_token) + "\r\n" + "Connection: close\r\n\r\n";
}

/**
 * @brief Retrieves the current temperature from a Home Assistant weather entity via HTTP.
 * @return Temperature in degrees Celsius, or 0 on error.
 */
int8_t HttpServer::get_ha_weather()
{
  Serial.println("=== updateHaMeasurement ===");

  if (ha_config.ha_host.isEmpty())
  {
    return 0;
  }
  if (WiFi.status() != WL_CONNECTED)
  {
    Logger::warn("HA", "WiFi not connected, skipping weather fetch");
    return 0;
  }

  Serial.printf("[HA] Connecting to %s:%u\n", ha_config.ha_host, ha_config.ha_port);
  if (!client.connect(ha_config.ha_host.c_str(), ha_config.ha_port, 10000))
  {
    Logger::error("HA", "Connection failed to " + ha_config.ha_host + ":" + String(ha_config.ha_port));
    return 0;
  }

  client.setTimeout(10);
  client.print(build_ha_request());

  String headers;
  while (client.connected())
  {
    String line = client.readStringUntil('\n');
    if (line == "\r")
    {
      break;
    }
    headers += line + "\n";
  }

  if (!is_ha_response_ok(headers))
  {
    Logger::error("HA", "Non-200 response: " + headers.substring(0, headers.indexOf('\n')));
    client.stop();
    return 0;
  }

  String body;
  while (client.available())
  {
    body += client.readString();
  }
  client.stop();

  return parse_ha_state(body);
}

/**
 * @brief Checks whether weather data should be fetched from Home Assistant.
 * @return true if weather from HA is configured.
 */
bool HttpServer::is_weather_from_ha()
{
  return ha_config.weather_from_ha;
}

/**
 * @brief Registers the clock entity in Home Assistant via MQTT Discovery.
 */
void HttpServer::entity_clock_setup()
{
  if (!is_mqtt_configured())
  {
    Logger::info("HA-MQTT", "Home Assistant host not set, MQTT skipped");
    return;
  }

  mqtt_client.setServer(ha_config.ha_host.c_str(), ha_config.mqtt_port);
  mqtt_client.setBufferSize(512);

  if (!mqtt_client.connected())
  {
    mqtt_reconnect();
    delay(300);
  }

  DynamicJsonDocument doc(512);
  doc["name"] = ha_config.ha_entity_clock_name;
  doc["unique_id"] = ha_config.ha_entity_clock_name; // Musi być unikalne w skali całego HA
  doc["state_topic"] = "eink_clock/" + ha_config.ha_entity_clock_name + "/state";
  doc["payload_on"] = "ON";
  doc["payload_off"] = "OFF";
  doc["device_class"] = "motion"; // "motion" pasuje do jednorazowych zdarzeń (jak czujnik ruchu)
  doc["off_delay"] = 1; // Home Assistant sam przełączy na OFF po 1 sekundzie

  JsonObject device = doc.createNestedObject("device");
  device["identifiers"][0] = "eink_clock_" + ha_config.ha_entity_clock_name;
  device["name"] = ha_config.ha_entity_clock_name;
  device["model"] = "ESP32 e-ink";
  device["manufacturer"] = "inzynier domu";

  String msg;
  serializeJson(doc, msg);

  String topic = "homeassistant/binary_sensor/" + ha_config.ha_entity_clock_name + "/config";

  if (!mqtt_client.publish(topic.c_str(), msg.c_str(), true))
  {
    Logger::error("HA-MQTT", "Publish failed (state: " + String(mqtt_client.state()) + ")");
  }
}

/**
 * @brief Prepares a stored value for a value="..." attribute of the configuration page.
 */
static String html_value(const String& value)
{
  return String(escape_html(value.c_str()).c_str());
}

/**
 * @brief Builds the HTML section for the WiFi configuration form.
 * @return String containing the HTML for the WiFi section.
 */
String HttpServer::buildWifiSection()
{
  Wifi_Config wifi;
  clock_model_.get_wifi_config(wifi);
  String html;
  html += R"rawHTML(
        <div class="section">
            <div class="section-title">📡 WiFi</div>
)rawHTML";
  if (config_warning_.length() > 0)
  {
    html += "<p style=\"color:#fca5a5;margin-bottom:16px;\">⚠️ ";
    html += config_warning_;
    html += "</p>";
  }
  if (wifi_error_.length() > 0)
  {
    html += "<p style=\"color:#fca5a5;margin-bottom:16px;\">⚠️ Ostatnia próba połączenia nieudana. ";
    html += wifi_error_;
    html += "</p>";
  }
  html += R"rawHTML(
            <div class="form-row">
                <label class="form-label">SSID</label>
                <input type="text" name="ssid" value=")rawHTML";
  html += html_value(wifi.ssid);
  html += R"rawHTML(">
            </div>
            <div class="form-row">
                <label class="form-label">Hasło</label>
                <input type="password" name="pass" autocomplete="new-password" value=")rawHTML";
  html += html_value(wifi.pass);
  html += R"rawHTML(">
            </div>
        </div>
)rawHTML";
  return html;
}


/**
 * @brief Sends an MQTT "ON" message to the clock entity state topic in Home Assistant.
 */
void HttpServer::send_mqtt_action()
{
  if (!is_mqtt_configured())
    return;

  if (!mqtt_client.connected())
  {
    mqtt_reconnect();
    delay(300);
  }

  String topic = "eink_clock/" + String(ha_config.ha_entity_clock_name) + "/state";

  if (!mqtt_client.publish(topic.c_str(), "ON", false))
  {
    Logger::error("HA-MQTT", "Publish failed (state: " + String(mqtt_client.state()) + ")");
  }
}

// String HttpServer::buildTimezoneSection()
// {
//   Wifi_Config wifi;
//   clock_model_.get_wifi_config(wifi);
//   int timezone_hours = wifi.timezone / 3600;


//   String html;
//   html += R"rawHTML(
// <fieldset>
// <legend>🕐 Strefa czasowa</legend>
// <label>UTC offset [h]</label> <input type="number" step="1" name="timezone_hours" value=")rawHTML";
//   html += String(timezone_hours);
//   html += R"rawHTML(">
// </fieldset>
// </fieldset>
// )rawHTML";
//   return html;
// }

/**
 * @brief Builds the HTML section for the OpenWeather configuration form.
 * @return String containing the HTML for the weather section.
 */
String HttpServer::buildWeatherSection()
{
  Open_weather_config weather;
  weather_model_.get_config(weather);
  String html;
  html += R"rawHTML(
        <div class="section">
            <div class="section-title">🌤️ Pogoda (OpenWeather)</div>
            <div class="form-row">
                <label class="form-label">Klucz API uzyskasz po rejestracji na <a href="https://openweathermap.org/" target="_blank" rel="noopener">openweathermap.org</a>.</label>
            </div>
            <div class="form-row">
                <label class="form-label">API key</label>
                <input type="password" name="api_key" autocomplete="new-password" value=")rawHTML";
  html += html_value(weather.api_key);
  html += R"rawHTML(">
            </div>
            <div class="form-row">
                <label class="form-label">Szerokość (lat)</label>
                <input type="text" name="lat" value=")rawHTML";
  html += String(weather.lat, 5);
  html += R"rawHTML(">
            </div>
            <div class="form-row">
                <label class="form-label">Długość (lon)</label>
                <input type="text" name="lon" value=")rawHTML";
  html += String(weather.lon, 5);
  html += R"rawHTML(">
            </div>
        </div>
)rawHTML";
  return html;
}

/**
 * @brief Builds the HTML section for the Google Calendar (iCal) configuration form.
 * @return String containing the HTML for the calendar section.
 */
String HttpServer::buildGoogleCalendarSection()
{
  google_api_config cal_config;
  calendar_model_.get_config(cal_config);
  String html;
  html += R"rawHTML(
    <div class="section">
        <div class="section-title">📅 Google Calendar (iCal)</div>
        <div class="form-row">
            <label class="form-label">W ustawieniach Google Calendar skopiuj <b>Tajny adres w formacie iCal</b> dla każdego kalendarza.</label>
        </div>
        <div class="form-row">
            <label class="form-label">URL kalendarza (wydarzenia)</label>
            <input type="password" name="ical_url" autocomplete="new-password" value=")rawHTML";
  html += html_value(cal_config.ical_url);
  html += R"rawHTML(">
        </div>
        <div class="form-row">
            <label class="form-label">URL kalendarza alarmów</label>
            <input type="password" name="ical_alarm_url" autocomplete="new-password" value=")rawHTML";
  html += html_value(cal_config.ical_alarm_url);
  html += R"rawHTML(">
        </div>
        <div class="form-row">
            <label class="form-label">Automatyczne wyłączenie alarmu (5 min.)</label>
            <input type="checkbox" name="alarm_auto_stop")rawHTML";
  if (alarm_auto_stop_)
    html += " checked";
  html += R"rawHTML(>
        </div>
        <div class="form-row">
            <label class="form-label">Podświetlenie trwającego wydarzenia</label>
            <input type="checkbox" name="highlight_ongoing")rawHTML";
  if (highlight_ongoing_)
    html += " checked";
  html += R"rawHTML(>
        </div>
        <div class="form-row">
            <label class="form-label">Pokazuj jutrzejszy kalendarz po 12:00</label>
            <input type="checkbox" name="show_next_day_after_noon")rawHTML";
  if (show_next_day_after_noon_)
    html += " checked";
  html += R"rawHTML(>
        </div>
    </div>
)rawHTML";
  return html;
}
/**
 * @brief Builds the HTML section for the audio configuration form (sample rate and volume).
 * @return String containing the HTML for the audio section.
 */
String HttpServer::buildAudioSection()
{
  Audio_config config;
  audio_.get_config(config);
  const uint16_t sr_list[] = {8000, 16000, 22050, 32000, 44100, 48000};
  String html;
  html += R"rawHTML(
        <div class="section">
            <div class="section-title">🔊 Audio</div>
            <div class="form-row">
                <label class="form-label">Sample rate</label>
                <select name="sample_rate">
)rawHTML";
  for (uint8_t i = 0; i < sizeof(sr_list) / sizeof(sr_list[0]); i++)
  {
    html += "<option value=\"" + String(sr_list[i]) + "\"";
    if (sr_list[i] == config.sample_rate)
      html += " selected";
    html += ">" + String(sr_list[i]) + " Hz</option>";
  }
  html += R"rawHTML(
                </select>
            </div>
            <div class="form-row">
                <label class="form-label">Głośność</label>
                <input type="range" name="volume" min="0" max="100" value=")rawHTML";
  html += String(config.volume);
  html += R"rawHTML(" style="width: 100%;">
            </div>
        </div>
)rawHTML";
  return html;
}

/**
 * @brief Builds the HTML section for the Home Assistant and MQTT configuration form.
 * @return String containing the HTML for the Home Assistant section.
 */
String HttpServer::buildHaSection()
{
  String html;
  html += R"rawHTML(
        <div class="section">
            <div class="section-title">🏠 Home Assistant</div>
            <div class="form-row">
                <label class="form-label">Host</label>
                <input type="text" name="ha_host" value=")rawHTML";
  html += html_value(ha_config.ha_host);
  html += R"rawHTML(">
            </div>
            <div class="form-row">
                <label class="form-label">Port</label>
                <input type="text" name="ha_port" value=")rawHTML";
  html += String(ha_config.ha_port);
  html += R"rawHTML(" min="1" max="65535">
            </div>
            <div class="form-row">
                <label class="form-label">Token</label>
                <input type="password" name="ha_token" autocomplete="new-password" value=")rawHTML";
  html += html_value(ha_config.ha_token);
  html += R"rawHTML("> 
            </div>
            <div class="form-row">
                <label class="form-label">User</label>
                <input type="text" name="ha_user" value=")rawHTML";
  html += html_value(ha_config.ha_user);
  html += R"rawHTML(">
              </div>
            <div class="form-row">
                <label class="form-label">User pass</label>
                <input type="password" name="ha_pass" autocomplete="new-password" value=")rawHTML";
  html += html_value(ha_config.ha_pass);
  html += R"rawHTML(">
            </div>
            <div class="form-row">
                <label class="form-label">Encja pogody</label>
                <input type="text" name="ha_entity_weather" value=")rawHTML";
  html += html_value(ha_config.ha_enitty_weather_name);
  html += R"rawHTML(">
            </div>
            <div class="form-row">
                <label class="form-label">Encja zegara</label>
                <input type="text" name="ha_entity_clock" value=")rawHTML";
  html += html_value(ha_config.ha_entity_clock_name);
  html += R"rawHTML(">
            </div>
            <div class="form-row">
                <label class="form-label">Mqtt port</label>
                <input type="text" name="mqtt_port" value=")rawHTML";
  html += String(ha_config.mqtt_port);
  html += R"rawHTML(">
            </div>
            <div class="form-row">
                <label class="form-label">Pogoda z HA</label>
                <input type="checkbox" name="weather_from_ha" value="1" )rawHTML";
  if (ha_config.weather_from_ha)
    html += "checked";
  html += R"rawHTML(>
            </div>
        </div>
)rawHTML";
  return html;
}

/**
 * @brief Chooses the alarm sound by the file name in the sounds folder.
 * @param name File name from sound_files::sanitize_name; empty or unsafe means the default sound.
 */
void HttpServer::set_own_sound(const String& name)
{
  own_sound_ = is_safe_sound_name(name) ? name : String();
  audio_.set_sound(own_sound_.isEmpty() ? String() : own_sound_path(own_sound_));
}

/**
 * @brief Writes the chosen own sound to the configuration file, without touching other settings.
 * @return true if the configuration was saved.
 */
bool HttpServer::storeOwnSound()
{
  JsonDocument doc;
  if (!loadConfigJson(doc))
    return false;
  doc["ringtone"] = own_sound_;
  return saveConfigJson(doc);
}

/**
 * @brief Builds the HTML section for choosing, uploading and deleting own alarm sounds.
 * @return String containing the HTML for the sounds section.
 */
String HttpServer::buildSoundsSection()
{
  std::vector<std::pair<String, size_t>> sounds;
  bool sd_busy = false;
  {
    Sd_lock lock(2000);
    if (!lock.ok())
    {
      sd_busy = true;
    }
    else if (SD.exists(sound_files::folder))
    {
      File dir = SD.open(sound_files::folder);
      for (File f = dir.openNextFile(); f; f = dir.openNextFile())
      {
        const String name = f.name();
        if (!f.isDirectory() && is_safe_sound_name(name))
          sounds.emplace_back(name, f.size());
      }
      if (dir)
        dir.close();
    }
  }
  std::sort(sounds.begin(), sounds.end(), [](const std::pair<String, size_t>& a, const std::pair<String, size_t>& b) {
    return a.first < b.first;
  });

  String html;
  html += R"rawHTML(
  <div class="section">
    <div class="section-title">🎵 Dźwięk alarmu</div>
    <p style="color:#cbd5e1;font-size:0.95em;margin-bottom:12px;">Wybierz dźwięk alarmu albo wgraj własny. Własne dźwięki są zapisane na karcie SD w folderze <strong>sounds</strong>. Wybór działa od razu, bez restartu.</p>
)rawHTML";
  if (sd_busy)
    html += "<p style=\"color:#fbbf24;font-size:14px;\">Karta SD jest zajęta, odśwież stronę za chwilę.</p>";

  html += "<label style=\"display:block;margin-bottom:8px;\"><input type=\"radio\" name=\"snd\" data-name=\"\" onchange=\"pickSound(this)\"";
  if (own_sound_.isEmpty())
    html += " checked";
  html += "> Domyślny dźwięk</label>";
  for (const auto& sound : sounds)
  {
    html += "<div style=\"display:flex;align-items:center;gap:8px;margin-bottom:8px;\">"
            "<label style=\"flex:1;word-break:break-all;\"><input type=\"radio\" name=\"snd\" data-name=\"" +
            html_value(sound.first) + "\" onchange=\"pickSound(this)\"";
    if (sound.first == own_sound_)
      html += " checked";
    html += "> " + html_value(sound.first) + " (" + String((sound.second + 1023) / 1024) +
            " KB)</label><button type=\"button\" data-name=\"" + html_value(sound.first) +
            "\" onclick=\"deleteSound(this)\" style=\"width:auto;padding:6px 14px;\">Usuń</button></div>";
  }
  if (sounds.empty())
    html += "<p style=\"color:#94a3b8;font-size:14px;margin:8px 0;\">Nie wgrano jeszcze własnych dźwięków.</p>";

  html += R"rawHTML(
    <div style="margin-top:16px;border-top:1px solid #334155;padding-top:16px;">
      <div style="font-weight:600;margin-bottom:6px;">Wgraj własny dźwięk</div>
      <div style="font-size:13px;color:#94a3b8;margin-bottom:10px;">Plik WAV (bez kompresji, 16 bit, mono lub stereo, 8-48 kHz), do 8 MB, czyli około 45 sekund w jakości płyty CD. Maksymalnie )rawHTML";
  html += String(sound_files::max_files);
  html += R"rawHTML( własnych dźwięków. Plik o tej samej nazwie zastąpi poprzedni.</div>
      <div id="snd-drop" onclick="document.getElementById('snd-file').click()" style="border:2px dashed #94a3b8;border-radius:10px;padding:32px 20px;text-align:center;cursor:pointer;transition:.2s;user-select:none;box-sizing:border-box;margin-bottom:12px;">
        <div style="font-size:26px">🎵</div>
        <div style="font-weight:600;margin:8px 0 4px">Kliknij lub przeciągnij plik .wav</div>
        <div style="font-size:13px;color:#94a3b8">dźwięk alarmu</div>
        <input type="file" id="snd-file" accept=".wav,audio/wav" style="display:none">
      </div>
      <div id="snd-fname" style="display:none;font-size:13px;color:#94a3b8;margin-bottom:12px;"></div>
      <div id="snd-bar" style="display:none;margin-bottom:12px;">
        <div style="background:#334155;border-radius:6px;height:10px;width:100%;overflow:hidden;">
          <div id="snd-fill" style="background:#2563eb;height:100%;width:0%;transition:width .2s;"></div>
        </div>
      </div>
      <button type="button" id="snd-btn" onclick="uploadSound()" disabled style="width:100%;">Wgraj dźwięk</button>
    </div>
    <div id="snd-status" style="font-size:14px;color:#94a3b8;margin-top:10px;"></div>
  </div>
  <script>
  function sndStatus(text) { document.getElementById('snd-status').textContent = text; }
  function sndPost(url, name, done) {
    var xhr = new XMLHttpRequest();
    xhr.open('POST', url);
    xhr.setRequestHeader('Content-Type', 'application/x-www-form-urlencoded');
    xhr.onload = function () { done(xhr.status === 200, xhr.responseText); };
    xhr.onerror = function () { done(false, 'Błąd połączenia.'); };
    xhr.send('name=' + encodeURIComponent(name));
  }
  function pickSound(el) {
    sndStatus('Zapisuję wybór...');
    sndPost('/sounds/select', el.dataset.name, function (ok, text) {
      if (ok) { sndStatus('Wybrano dźwięk alarmu.'); }
      else { sndStatus('Błąd: ' + text); setTimeout(function () { location.reload(); }, 2500); }
    });
  }
  function deleteSound(btn) {
    if (!confirm('Usunąć dźwięk ' + btn.dataset.name + '?')) return;
    sndStatus('Usuwam...');
    sndPost('/sounds/delete', btn.dataset.name, function (ok, text) {
      if (ok) { location.reload(); } else { sndStatus('Błąd: ' + text); }
    });
  }
  var sndFile = null;
  function setSoundFile(file) {
    var btn = document.getElementById('snd-btn'), name = document.getElementById('snd-fname');
    sndFile = null; btn.disabled = true; name.style.display = 'none';
    if (!file) return;
    if (!/\.wav$/i.test(file.name)) { sndStatus('Plik musi mieć rozszerzenie .wav.'); return; }
    if (file.size > 8 * 1024 * 1024) { sndStatus('Plik jest za duży (maksymalnie 8 MB).'); return; }
    sndFile = file;
    name.textContent = file.name + ' (' + Math.round(file.size / 1024) + ' KB)';
    name.style.display = '';
    btn.disabled = false;
    sndStatus('');
  }
  (function () {
    var drop = document.getElementById('snd-drop');
    document.getElementById('snd-file').onchange = function (e) { setSoundFile(e.target.files[0]); };
    drop.ondragover = function (e) { e.preventDefault(); drop.style.borderColor = '#2563eb'; drop.style.background = '#eff6ff'; };
    drop.ondragleave = function () { drop.style.borderColor = '#94a3b8'; drop.style.background = ''; };
    drop.ondrop = function (e) { e.preventDefault(); drop.style.borderColor = '#94a3b8'; drop.style.background = ''; setSoundFile(e.dataTransfer.files[0]); };
  })();
  function uploadSound() {
    var file = sndFile;
    if (!file) { sndStatus('Najpierw wybierz plik .wav.'); return; }
    var btn = document.getElementById('snd-btn'), bar = document.getElementById('snd-bar'), fill = document.getElementById('snd-fill');
    btn.disabled = true; bar.style.display = ''; fill.style.width = '0%'; sndStatus('Wysyłanie...');
    var form = new FormData();
    form.append('sound', file, file.name);
    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/sounds/upload');
    xhr.upload.onprogress = function (e) { if (e.lengthComputable) fill.style.width = Math.round(e.loaded / e.total * 100) + '%'; };
    xhr.onload = function () {
      if (xhr.status === 200) { fill.style.width = '100%'; sndStatus('Dźwięk wgrany.'); location.reload(); }
      else { sndStatus('Błąd: ' + xhr.responseText); btn.disabled = false; }
    };
    xhr.onerror = function () { sndStatus('Błąd połączenia.'); btn.disabled = false; };
    xhr.send(form);
  }
  </script>
  )rawHTML";
  return html;
}

/**
 * @brief Handles POST /sounds/select — chooses the alarm sound ("name" empty = default) and stores the choice.
 */
void HttpServer::handleSoundSelect()
{
  const String name = server_.arg("name");
  if (!name.isEmpty())
  {
    if (!is_safe_sound_name(name))
    {
      server_.send(400, "text/plain; charset=utf-8", "Niepoprawna nazwa pliku.");
      return;
    }
    Sd_lock lock(2000);
    if (!lock.ok())
    {
      server_.send(500, "text/plain; charset=utf-8", "Karta SD jest zajęta, spróbuj ponownie.");
      return;
    }
    if (!SD.exists(own_sound_path(name)))
    {
      server_.send(404, "text/plain; charset=utf-8", "Nie ma takiego pliku na karcie SD.");
      return;
    }
  }

  if (upload_start_hook_)
    upload_start_hook_();
  const String previous = own_sound_;
  set_own_sound(name);
  if (!storeOwnSound())
  {
    set_own_sound(previous);
    server_.send(500, "text/plain; charset=utf-8", "Nie udało się zapisać wyboru na karcie SD. Sprawdź kartę i spróbuj ponownie.");
    return;
  }
  Logger::info("SOUND", name.isEmpty() ? String("Default sound chosen") : "Own sound chosen: " + name);
  server_.send(200, "text/plain; charset=utf-8", "OK");
}

/**
 * @brief Handles POST /sounds/delete — removes an own sound; when it was chosen, the default sound is chosen again.
 */
void HttpServer::handleSoundDelete()
{
  const String name = server_.arg("name");
  if (!is_safe_sound_name(name))
  {
    server_.send(400, "text/plain; charset=utf-8", "Niepoprawna nazwa pliku.");
    return;
  }

  if (upload_start_hook_)
    upload_start_hook_();
  if (name == own_sound_)
  {
    set_own_sound(String());
    if (!storeOwnSound())
      Logger::warn("SOUND", "Could not store the default sound choice after a delete");
  }

  bool removed = false;
  {
    Sd_lock lock(2000);
    if (!lock.ok())
    {
      server_.send(500, "text/plain; charset=utf-8", "Karta SD jest zajęta, spróbuj ponownie.");
      return;
    }
    removed = SD.remove(own_sound_path(name));
  }
  if (!removed)
  {
    server_.send(500, "text/plain; charset=utf-8", "Nie udało się usunąć pliku z karty SD.");
    return;
  }
  Logger::info("SOUND", "Own sound deleted: " + name);
  server_.send(200, "text/plain; charset=utf-8", "OK");
}

/**
 * @brief Receives an uploaded sound chunk by chunk into a temporary file, checks it at the end and gives it its final name.
 *        Failures are remembered in sound_upload_message_ and reported by handleSoundUploadDone.
 */
void HttpServer::handleSoundUploadData()
{
  HTTPUpload& upload = server_.upload();
  static File file;

  if (upload.status == UPLOAD_FILE_START)
  {
    sound_upload_ok_ = false;
    sound_upload_message_ = "";
    sound_upload_name_ = String(sound_files::sanitize_name(upload.filename.c_str()).c_str());
    if (sound_upload_name_.isEmpty())
    {
      sound_upload_message_ = "Plik musi mieć rozszerzenie .wav, a nazwa najwyżej " + String(sound_files::max_name_length - 4) + " znaków.";
      return;
    }
    if (upload_start_hook_)
      upload_start_hook_();

    Sd_lock lock(2000);
    if (!lock.ok())
    {
      sound_upload_name_ = "";
      sound_upload_message_ = "Karta SD jest zajęta, spróbuj ponownie.";
      return;
    }
    if (!SD.exists(sound_files::folder))
      SD.mkdir(sound_files::folder);

    size_t count = 0;
    File dir = SD.open(sound_files::folder);
    for (File f = dir.openNextFile(); f; f = dir.openNextFile())
    {
      if (!f.isDirectory() && f.name()[0] != '.')
        ++count;
    }
    if (dir)
      dir.close();
    if (count >= sound_files::max_files && !SD.exists(own_sound_path(sound_upload_name_)))
    {
      sound_upload_name_ = "";
      sound_upload_message_ = "Jest już " + String(sound_files::max_files) + " własnych dźwięków. Usuń któryś i spróbuj ponownie.";
      return;
    }

    if (SD.exists(sound_tmp_path))
      SD.remove(sound_tmp_path);
    file = SD.open(sound_tmp_path, FILE_WRITE);
    if (!file)
    {
      sound_upload_name_ = "";
      sound_upload_message_ = "Nie udało się zapisać pliku na karcie SD. Sprawdź kartę i spróbuj ponownie.";
    }
  }
  else if (upload.status == UPLOAD_FILE_WRITE)
  {
    if (!file)
      return; // refused or failed earlier
    Sd_lock lock(2000);
    const bool too_big = upload.totalSize > sound_files::max_file_size;
    if (too_big || !lock.ok() || file.write(upload.buf, upload.currentSize) != upload.currentSize)
    {
      sound_upload_message_ = too_big ? String("Plik jest za duży (maksymalnie 8 MB).")
                                      : String("Nie udało się zapisać pliku na karcie SD. Sprawdź kartę i spróbuj ponownie.");
      file.close();
      if (lock.ok())
        SD.remove(sound_tmp_path);
      sound_upload_name_ = "";
    }
  }
  else if (upload.status == UPLOAD_FILE_END)
  {
    if (!file)
      return;
    file.close();

    Sd_lock lock(5000);
    if (!lock.ok())
    {
      sound_upload_message_ = "Karta SD jest zajęta, spróbuj ponownie.";
      return;
    }

    size_t size = 0;
    size_t head_length = 0;
    std::vector<uint8_t> head(sound_files::header_scan_size);
    File saved = SD.open(sound_tmp_path, FILE_READ);
    if (saved)
    {
      size = saved.size();
      head_length = saved.read(head.data(), head.size());
      saved.close();
    }

    sound_files::Wav_info info;
    const sound_files::Wav_check result = sound_files::check_wav(head.data(), head_length, info);
    const String target = own_sound_path(sound_upload_name_);
    if (size == 0 || size != upload.totalSize)
    {
      // read the size back: a failing card can accept writes and still lose data
      sound_upload_message_ = "Nie udało się zapisać pliku na karcie SD. Sprawdź kartę i spróbuj ponownie.";
    }
    else if (result != sound_files::Wav_check::ok)
    {
      sound_upload_message_ = sound_files::describe(result);
    }
    else
    {
      if (SD.exists(target))
        SD.remove(target);
      if (SD.rename(sound_tmp_path, target))
        sound_upload_ok_ = true;
      else
        sound_upload_message_ = "Nie udało się zapisać pliku na karcie SD. Sprawdź kartę i spróbuj ponownie.";
    }
    if (!sound_upload_ok_ && SD.exists(sound_tmp_path))
      SD.remove(sound_tmp_path);
    Serial.printf("Sound upload finished: %s, size=%u, ok=%d\n", sound_upload_name_.c_str(), (unsigned)size, sound_upload_ok_);
  }
  else if (upload.status == UPLOAD_FILE_ABORTED)
  {
    sound_upload_ok_ = false;
    if (file)
      file.close();
    Sd_lock lock(2000);
    if (lock.ok() && SD.exists(sound_tmp_path))
      SD.remove(sound_tmp_path);
    Serial.println("Sound upload aborted");
  }
}

/**
 * @brief Answers the POST /sounds/upload request once all chunks were handled.
 */
void HttpServer::handleSoundUploadDone()
{
  const bool ok = sound_upload_ok_;
  const String message = sound_upload_message_;
  const String name = sound_upload_name_;
  sound_upload_ok_ = false;
  sound_upload_message_ = "";
  sound_upload_name_ = "";
  if (!ok)
  {
    Logger::warn("SOUND", "Sound upload failed");
    server_.send(400, "text/plain; charset=utf-8", message.isEmpty() ? String("Nie udało się wgrać dźwięku.") : message);
    return;
  }
  Logger::info("SOUND", "Own sound uploaded: " + name);
  server_.send(200, "text/plain; charset=utf-8", "OK");
}

/**
 * @brief Builds the HTML section for uploading firmware via the browser.
 * @return String containing the HTML for the firmware update section.
 */
String HttpServer::buildFirmwareUpdateSection()
{
  String html;
  html += R"rawHTML(
  <div class="section">
    <div class="section-title">🛠️ Aktualizacja firmware</div>
    <p style="color:#cbd5e1;font-size:0.95em;margin-bottom:16px;">Obecna wersja: <strong>)rawHTML";
  html += config::version;
  html += R"rawHTML(</strong></p>
    <div style="margin-bottom:16px;">
      <button type="button" id="upd-check-btn" onclick="checkUpdate()" style="width:100%;">Sprawdź aktualizację</button>
      <div id="upd-status" style="font-size:14px;color:#94a3b8;margin-top:10px;"></div>
      <div id="upd-notes" style="font-size:13px;color:#cbd5e1;margin-top:6px;"></div>
      <button type="button" id="upd-install-btn" onclick="installUpdate()" style="width:100%;margin-top:10px;display:none;">Pobierz i zainstaluj</button>
    </div>
    <div style="font-size:13px;color:#94a3b8;margin-bottom:8px;">Albo wgraj plik ręcznie:</div>
    <div id="ota-drop" onclick="document.getElementById('ota-file').click()" style="border:2px dashed #94a3b8;border-radius:10px;padding:32px 20px;text-align:center;cursor:pointer;transition:.2s;user-select:none;box-sizing:border-box;margin-bottom:12px;">
      <div style="font-size:26px">📦</div>
      <div style="font-weight:600;margin:8px 0 4px">Kliknij lub przeciągnij plik .bin</div>
      <div style="font-size:13px;color:#94a3b8">firmware.bin</div>
      <input type="file" id="ota-file" accept=".bin" style="display:none">
    </div>
    <div id="ota-fname" style="display:none;font-size:13px;color:#94a3b8;margin-bottom:12px;"></div>
    <div id="ota-bar" style="display:none;margin-bottom:12px;">
      <div style="background:#334155;border-radius:6px;height:10px;width:100%;overflow:hidden;">
        <div id="ota-fill" style="background:#2563eb;height:100%;width:0%;transition:width .2s;"></div>
      </div>
    </div>
    <div id="ota-status" style="font-size:14px;color:#94a3b8;margin-bottom:12px;"></div>
    <button id="ota-btn" onclick="startOta()" disabled style="width:100%;">Wgraj firmware</button>
  </div>
  )rawHTML";
  return html;
}

/**
 * @brief Builds the HTML section with buttons for downloading and clearing logs.
 * @return String containing the HTML for the logs section.
 */
String HttpServer::buildLogsSection()
{
  String html;
  html += R"rawHTML(
  <div class="section">
    <div class="section-title">📋 Logi</div>
    <div class="form-row" style="gap:8px; flex-wrap:wrap;">
      <button type="button" id="logs-btn" onclick="downloadLogs()">Pobierz logi</button>
      <form method="POST" action="/logs/clear" style="margin:0;">
        <button type="submit" style="width:auto; padding-left:24px; padding-right:24px;" onclick="return confirm('Wyczyścić plik logów?')">Wyczyść logi</button>
      </form>
    </div>
    <div id="logs-status" style="font-size:14px;color:#94a3b8;"></div>
  </div>
  <div id="logs-overlay" class="upload-overlay">
    <div class="spinner"></div>
    <div class="overlay-text">Przygotowuję logi&hellip;<br>To może potrwać kilkanaście sekund, nie odświeżaj strony.</div>
  </div>
  <script>
  function downloadLogs() {
    var btn = document.getElementById('logs-btn'),
        status = document.getElementById('logs-status'),
        overlay = document.getElementById('logs-overlay');
    function done(message) {
      overlay.classList.remove('active');
      btn.disabled = false;
      status.textContent = message;
    }
    btn.disabled = true;
    status.textContent = '';
    overlay.classList.add('active');
    var xhr = new XMLHttpRequest();
    xhr.open('GET', '/logs');
    xhr.responseType = 'blob';
    xhr.timeout = 180000;
    xhr.onload = function () {
      if (xhr.status !== 200) {
        done('Nie udało się pobrać logów (błąd ' + xhr.status + ').');
        return;
      }
      var url = URL.createObjectURL(xhr.response);
      var link = document.createElement('a');
      link.href = url;
      link.download = 'logs.txt';
      document.body.appendChild(link);
      link.click();
      link.remove();
      setTimeout(function () { URL.revokeObjectURL(url); }, 10000);
      done('Logi pobrane.');
    };
    xhr.onerror = function () { done('Błąd połączenia. Spróbuj ponownie.'); };
    xhr.ontimeout = function () { done('Budzik nie odpowiedział w ciągu 3 minut. Spróbuj ponownie.'); };
    xhr.send();
  }
  </script>
  )rawHTML";
  return html;
}

/**
 * @brief Handles the GET /logs request — sends the previous log followed by the current one as one downloadable file.
 */
void HttpServer::handleLogs()
{
  Sd_lock lock(5000);
  if (!lock.ok())
  {
    server_.send(500, "text/plain; charset=utf-8", "Karta SD jest zajęta, spróbuj ponownie.");
    return;
  }

  const String paths[] = {Logger::old_path(), Logger::path()}; // oldest first
  File files[2];
  size_t total = 0;
  for (int i = 0; i < 2; ++i)
  {
    if (!paths[i].isEmpty() && SD.exists(paths[i]))
      files[i] = SD.open(paths[i], "r");
    if (files[i])
      total += files[i].size();
  }
  if (total == 0)
  {
    for (File& f : files)
    {
      if (f)
        f.close();
    }
    server_.send(404, "text/plain; charset=utf-8", "Brak pliku logów.");
    return;
  }

  server_.sendHeader("Content-Disposition", "attachment; filename=\"logs.txt\"");
  server_.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server_.send(200, "text/plain; charset=utf-8", "");
  uint8_t buffer[512];
  for (File& f : files)
  {
    if (!f)
      continue;
    size_t n;
    while ((n = f.read(buffer, sizeof(buffer))) > 0)
      server_.sendContent(reinterpret_cast<const char*>(buffer), n);
    f.close();
  }
  server_.sendContent("");
}

/**
 * @brief Handles the POST /logs/clear request — deletes the log and its history and redirects to the main page.
 */
void HttpServer::handleLogsClear()
{
  const String paths[] = {Logger::old_path(), Logger::path()};
  for (const String& path : paths)
  {
    if (!path.isEmpty() && SD.exists(path))
      SD.remove(path);
  }
  server_.sendHeader("Location", "/");
  server_.send(303);
}

/**
 * @brief Builds the HTML footer of the configuration page with links and icons.
 * @return String containing the HTML for the footer.
 */
String HttpServer::buildFooter()
{
  String html;
  html += R"rawHTML(
        <div class="footer">
            <p>&copy; 2026 <a href="https://inzynierdomu.pl/kontakt/" target="_blank" rel="noopener" style="color:#60a5fa;">Inżynier Domu</a>. Wszystkie prawa zastrzeżone.</p>
            <p style="margin-top:8px;font-size:0.9em;"><a href="https://inzynierdomu.pl/budzik-instrukcja" target="_blank" rel="noopener" style="color:#60a5fa;">Instrukcja konfiguracji</a></p>
        </div>
)rawHTML";
  return html;
}

/**
 * @brief Handles the GET / request — generates and sends the configuration page using chunked transfer.
 */
void HttpServer::handleRoot()
{
  server_.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server_.send(200, "text/html; charset=utf-8", "");

  // chunk 1: head + CSS
  server_.sendContent("<!DOCTYPE html><html lang=\"pl\"><head>"
                      "<meta charset=\"UTF-8\">"
                      "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
                      "<title>Konfiguracja - Inteligentny alarm na e-ink</title>"
                      "<style>");
  server_.sendContent(config_page_style_css);
  server_.sendContent(".tabs{display:flex;gap:6px;flex-wrap:wrap;margin-bottom:20px;border-bottom:2px solid #334155;}"
                      ".tabs .tab-btn{width:auto;margin:0 0 -2px 0;padding:10px 20px;background:none;box-shadow:none;color:#94a3b8;"
                      "border-radius:8px 8px 0 0;border-bottom:2px solid transparent;}"
                      ".tabs .tab-btn:hover{transform:none;box-shadow:none;color:#e2e8f0;}"
                      ".tabs .tab-btn.active{color:#60a5fa;border-bottom-color:#60a5fa;}"
                      ".tab-pane{display:none;}.tab-pane.active{display:block;}");

  // chunk 2: body open + loading overlay + form header
  server_.sendContent("</style></head><body>"
                      "<div id=\"loading-overlay\" class=\"loading-overlay\">"
                      "<div class=\"spinner\"></div>"
                      "<div class=\"overlay-text\">Ładowanie&hellip;</div>"
                      "</div>"
                      "<div class=\"container\">"
                      "<div class=\"top-bar\"><div class=\"logo-section\">"
                      "<div class=\"logo-text\"><h1>Konfiguracja urządzenia</h1></div>"
                      "</div><div class=\"header-spacer\"></div></div>"
                      "<div class=\"tabs\">"
                      "<button type=\"button\" class=\"tab-btn\" data-tab=\"settings\" onclick=\"showTab('settings')\">Ustawienia</button>"
                      "<button type=\"button\" class=\"tab-btn\" data-tab=\"audio\" onclick=\"showTab('audio')\">Audio</button>"
                      "<button type=\"button\" class=\"tab-btn\" data-tab=\"update\" onclick=\"showTab('update')\">Aktualizacja</button>"
                      "<button type=\"button\" class=\"tab-btn\" data-tab=\"logs\" onclick=\"showTab('logs')\">Logi</button>"
                      "</div>"
                      "<div id=\"tab-settings\" class=\"tab-pane\">"
                      "<form method=\"POST\" action=\"/save\">");

  // chunk 3: all config sections + save button in one go
  server_.sendContent(buildWifiSection() + buildWeatherSection() + buildGoogleCalendarSection() + buildHaSection() +
                      "<div class=\"button-group\">"
                      "<button type=\"submit\">Zapisz konfigurację</button>"
                      "</div></form></div>");

  // chunk 4: tabs with alarm sounds, firmware and logs, then footer + scripts
  server_.sendContent("<div id=\"tab-audio\" class=\"tab-pane\">");
  server_.sendContent(buildSoundsSection());
  server_.sendContent("</div><div id=\"tab-update\" class=\"tab-pane\">");
  server_.sendContent(buildFirmwareUpdateSection());
  server_.sendContent("</div><div id=\"tab-logs\" class=\"tab-pane\">");
  server_.sendContent(buildLogsSection());
  server_.sendContent("</div>");
  server_.sendContent(buildFooter() +
                      "<script>"
                      "document.getElementById('loading-overlay').classList.add('hidden');"
                      // Tabs: the chosen one is kept in the address (#audio), so a reload stays on it.
                      "function showTab(n){"
                      "document.querySelectorAll('.tab-pane').forEach(function(p){p.classList.toggle('active',p.id==='tab-'+n);});"
                      "document.querySelectorAll('.tab-btn').forEach(function(b){b.classList.toggle('active',b.dataset.tab===n);});"
                      "history.replaceState(null,'','#'+n);"
                      "}"
                      "(function(){var h=location.hash.slice(1);"
                      "showTab(['settings','audio','update','logs'].indexOf(h)>=0?h:'settings');})();"
                      // Password fields: browsers (Chrome, Edge) may blank pre-filled password inputs
                      // without user interaction. Track which fields the user actually focused; on
                      // submit, restore the original server value for any untouched-but-now-empty field.
                      "(function(){"
                      "var touched={};"
                      "document.querySelectorAll('input[type=password]').forEach(function(el){"
                      "el.setAttribute('data-orig',el.value);"
                      "el.addEventListener('focus',function(){touched[el.name]=true;});"
                      "});"
                      "document.querySelector('form').addEventListener('submit',function(){"
                      "document.querySelectorAll('input[type=password]').forEach(function(el){"
                      "if(!touched[el.name]&&el.value==='')el.value=el.getAttribute('data-orig');"
                      "});"
                      "});"
                      "})();"
                      "function checkUpdate(){"
                      "var st=document.getElementById('upd-status'),nt=document.getElementById('upd-notes'),"
                      "ib=document.getElementById('upd-install-btn'),cb=document.getElementById('upd-check-btn');"
                      "cb.disabled=true;ib.style.display='none';nt.textContent='';st.textContent='Sprawdzanie...';"
                      "var x=new XMLHttpRequest();x.open('POST','/update/check');"
                      "x.onload=function(){cb.disabled=false;try{var r=JSON.parse(x.responseText);"
                      "if(r.status==='available'){st.textContent='Dostępna wersja '+r.version+'.';nt.textContent=r.notes||'';ib.style.display='';}"
                      "else if(r.status==='up_to_date'){st.textContent='Masz najnowszą wersję ('+r.version+').';}"
                      "else{st.textContent=r.message;}}catch(e){st.textContent='Błąd odpowiedzi';}};"
                      "x.onerror=function(){cb.disabled=false;st.textContent='Błąd połączenia';};"
                      "x.send();"
                      "}"
                      "function installUpdate(){"
                      "var st=document.getElementById('upd-status'),ib=document.getElementById('upd-install-btn'),"
                      "cb=document.getElementById('upd-check-btn');"
                      "if(!confirm('Pobrać i zainstalować nową wersję? Urządzenie zrestartuje się.'))return;"
                      "ib.disabled=true;cb.disabled=true;"
                      "st.textContent='Pobieranie... to może potrwać minutę, nie zamykaj tej strony i nie odłączaj zasilania.';"
                      "var x=new XMLHttpRequest();x.open('POST','/update/install');"
                      "x.onload=function(){if(x.status===200){st.textContent='Sukces! Urządzenie restartuje się...';}"
                      "else{st.textContent=x.responseText;ib.disabled=false;cb.disabled=false;}};"
                      "x.onerror=function(){st.textContent='Połączenie przerwane. Jeśli urządzenie się zrestartowało, aktualizacja trwa.';};"
                      "x.send();"
                      "}"
                      "var otaFile=null;"
                      "var drop=document.getElementById('ota-drop');"
                      "document.getElementById('ota-file').onchange=function(e){setOtaFile(e.target.files[0]);};"
                      "drop.ondragover=function(e){e.preventDefault();drop.style.borderColor='#2563eb';drop.style.background='#eff6ff';};"
                      "drop.ondragleave=function(){drop.style.borderColor='#94a3b8';drop.style.background='';};"
                      "drop.ondrop=function(e){e.preventDefault();drop.style.borderColor='#94a3b8';drop.style.background='';setOtaFile(e.dataTransfer.files[0]);};"
                      "function setOtaFile(f){"
                      "if(!f)return;otaFile=f;"
                      "var fn=document.getElementById('ota-fname');"
                      "fn.textContent=f.name+' ('+Math.round(f.size/1024)+' KB)';"
                      "fn.style.display='';"
                      "document.getElementById('ota-btn').disabled=false;"
                      "document.getElementById('ota-status').textContent='';"
                      "}"
                      "function startOta(){"
                      "if(!otaFile)return;"
                      "var btn=document.getElementById('ota-btn'),"
                      "status=document.getElementById('ota-status'),"
                      "bar=document.getElementById('ota-bar'),"
                      "fill=document.getElementById('ota-fill');"
                      "btn.disabled=true;bar.style.display='';fill.style.width='0%';status.textContent='Wysyłanie...';"
                      "var form=new FormData();"
                      "form.append('firmware',otaFile,otaFile.name);"
                      "var xhr=new XMLHttpRequest();"
                      "xhr.open('POST','/upload_firmware');"
                      "xhr.upload.onprogress=function(e){if(e.lengthComputable)fill.style.width=Math.round(e.loaded/e.total*100)+'%';};"
                      "xhr.onload=function(){"
                      "if(xhr.status===200){fill.style.width='100%';status.textContent='Sukces! Urządzenie restartuje się...';}"
                      "else{status.textContent='Błąd: '+xhr.responseText;btn.disabled=false;}"
                      "};"
                      "xhr.onerror=function(){status.textContent='Błąd połączenia';btn.disabled=false;};"
                      "xhr.send(form);"
                      "}"
                      "</script>"
                      "</body></html>");

  server_.sendContent("");
}

/**
 * @brief Handles POST /update/check - asks the update server about the newest version and answers with JSON.
 */
void HttpServer::handleUpdateCheck()
{
  const online_update::Check_result result = online_update::check();
  JsonDocument doc;
  const bool known = result.status == online_update::Check_status::available || result.status == online_update::Check_status::up_to_date;
  doc["status"] = result.status == online_update::Check_status::available ? "available" :
                  result.status == online_update::Check_status::up_to_date ? "up_to_date" : "error";
  doc["message"] = online_update::describe(result.status);
  if (known)
  {
    doc["version"] = result.manifest.version;
    doc["notes"] = result.manifest.notes;
  }
  Logger::info("UPDATE", String("Check: ") + online_update::describe(result.status) + (result.detail.empty() ? "" : " (" + String(result.detail.c_str()) + ")"));
  String out;
  serializeJson(doc, out);
  server_.send(200, "application/json; charset=utf-8", out);
}

/**
 * @brief Handles POST /update/install - downloads the newest firmware to the SD card and restarts (the file is installed at start).
 *        The manifest is read again here, the browser only asks for the installation.
 */
void HttpServer::handleUpdateInstall()
{
  const online_update::Check_result result = online_update::check();
  if (result.status != online_update::Check_status::available)
  {
    server_.send(409, "text/plain; charset=utf-8", online_update::describe(result.status));
    return;
  }
  if (upload_start_hook_)
  {
    upload_start_hook_();
  }
  Logger::info("UPDATE", "Downloading firmware " + String(result.manifest.version.c_str()));
  const online_update::Download_status status = online_update::download(result.manifest);
  if (status != online_update::Download_status::ok)
  {
    Logger::error("UPDATE", String("Download failed: ") + online_update::describe(status));
    server_.send(500, "text/plain; charset=utf-8", online_update::describe(status));
    return;
  }
  Logger::info("UPDATE", "Firmware downloaded and checked, restarting");
  server_.send(200, "text/plain; charset=utf-8", "OK");
  delay(500);
  ESP.restart();
}

/**
 * @brief Handles the POST /save request — saves the form configuration to the SD card and restarts the ESP.
 */
void HttpServer::handleSave()
{
  Serial.printf("[SAVE] ssid from form: '%s'\n", server_.arg("ssid").c_str());
  JsonDocument doc;
  if (!loadConfigJson(doc))
  {
    server_.send(500, "text/plain", "Blad odczytu config");
    return;
  }
  updateConfigFromRequest(doc);
  if (!saveConfigJson(doc))
  {
    server_.send(500, "text/plain", "Blad zapisu config - sprawdz karte SD. Poprzednie ustawienia zostaly zachowane.");
    return;
  }
  Logger::info("BOOT", "Config saved via web, restarting");
  server_.send(200, "text/plain", "Zapisano, restartuje...");
  delay(500);
  ESP.restart();
}

/**
 * @brief Loads the JSON configuration file from the SD card into an ArduinoJson document.
 * @param doc Reference to the JSON document that will receive the configuration.
 * @return true if loading succeeded or the file does not exist, false on parse error.
 */
bool HttpServer::loadConfigJson(JsonDocument& doc)
{
  Sd_config_fs sd_fs;
  std::string content;
  config_storage::load(sd_fs, content);
  // with no usable file start from an empty document, so that saving the form repairs the configuration
  if (!content.empty() && deserializeJson(doc, content.c_str()))
    return false;
  return true;
}

/**
 * @brief Saves the JSON configuration document to the SD card, keeping the previous one as a backup.
 * @param doc Reference to the JSON document containing the configuration to save.
 * @return true if the data was written and verified, false on error.
 */
bool HttpServer::saveConfigJson(const JsonDocument& doc)
{
  Sd_config_fs sd_fs;
  std::string content;
  serializeJson(doc, content);
  config_storage::Save_error error = config_storage::Save_error::none;
  const bool saved = config_storage::save(sd_fs, content, &error);
  if (!saved)
    Logger::error("CONFIG", String("Config save failed, check the SD card: ") + config_storage::describe(error));
  else if (error != config_storage::Save_error::none)
    Logger::warn("CONFIG", config_storage::describe(error));
  return saved;
}

/**
 * @brief Populates the JSON document with values from the HTTP POST request parameters.
 * @param doc Reference to the JSON document to be updated with form data.
 */
void HttpServer::updateConfigFromRequest(JsonDocument& doc)
{
  String new_ssid = server_.arg("ssid");
  String new_pass = server_.arg("pass");
  // int tz_hours = server_.arg("timezone_hours").toInt(); TODO fix
  // int tz_seconds = tz_hours * 3600;
  String new_api_key = server_.arg("api_key");
  float new_lat = server_.arg("lat").toFloat();
  float new_lon = server_.arg("lon").toFloat();
  // uint16_t new_sr = server_.arg("sample_rate").toInt();  // audio hard-coded
  // uint8_t new_vol = server_.arg("volume").toInt();       // audio hard-coded
  String new_ha_host = server_.arg("ha_host");
  uint16_t new_ha_port = server_.arg("ha_port").toInt();
  String new_ha_token = server_.arg("ha_token");
  String new_ha_user = server_.arg("ha_user");
  String new_ha_pass = server_.arg("ha_pass");
  String new_ha_entity_weather = server_.arg("ha_entity_weather");
  String new_ha_entity_clock = server_.arg("ha_entity_clock");
  uint16_t new_mqtt_port = server_.arg("mqtt_port").toInt();
  bool new_weather_from_ha = server_.arg("weather_from_ha").toInt();

  String new_ical_url = server_.arg("ical_url");
  String new_ical_alarm_url = server_.arg("ical_alarm_url");

  doc["ssid"] = new_ssid;
  doc["pass"] = new_pass;
  doc["ical_url"] = new_ical_url;
  doc["ical_alarm_url"] = new_ical_alarm_url;
  // doc["timezone"] = tz_seconds; TODO fix
  doc["openweathermap_api_key"] = new_api_key;
  doc["lat"] = new_lat;
  doc["lon"] = new_lon;
  // doc["sample_rate"] = new_sr;  // audio hard-coded
  // doc["volume"] = new_vol;       // audio hard-coded
  doc["HA_host"] = new_ha_host;
  doc["HA_port"] = new_ha_port;
  doc["HA_token"] = new_ha_token;
  doc["HA_user"] = new_ha_user;
  doc["HA_pass"] = new_ha_pass;
  doc["HA_weather_entity_name"] = new_ha_entity_weather;
  doc["HA_clock_entity_name"] = new_ha_entity_clock;
  doc["mqtt_port"] = new_mqtt_port;
  doc["weather_from_HA"] = new_weather_from_ha;
  bool new_alarm_auto_stop = server_.hasArg("alarm_auto_stop");
  doc["alarm_auto_stop"] = new_alarm_auto_stop;
  alarm_auto_stop_ = new_alarm_auto_stop;
  bool new_highlight_ongoing = server_.hasArg("highlight_ongoing");
  doc["highlight_ongoing"] = new_highlight_ongoing;
  highlight_ongoing_ = new_highlight_ongoing;
  bool new_show_next_day = server_.hasArg("show_next_day_after_noon");
  doc["show_next_day_after_noon"] = new_show_next_day;
  show_next_day_after_noon_ = new_show_next_day;
}

static String mqtt_state_description(int state)
{
  switch (state)
  {
    case -4:
      return "connection timeout";
    case -3:
      return "connection lost";
    case -2:
      return "connect failed";
    case -1:
      return "disconnected";
    case 1:
      return "bad protocol";
    case 2:
      return "bad client ID";
    case 3:
      return "server unavailable";
    case 4:
      return "bad credentials";
    case 5:
      return "unauthorized";
    default:
      return "unknown";
  }
}

/**
 * @brief Attempts to reconnect the MQTT client to the broker (up to 3 retries).
 */
void HttpServer::mqtt_reconnect()
{
  uint8_t attempts = 0;
  while (!mqtt_client.connected() && attempts < 3)
  {
    String clientId = "Eink_Clock_" + String(random(0xffff), HEX);
    if (!mqtt_client.connect(clientId.c_str(), ha_config.ha_user.c_str(), ha_config.ha_pass.c_str()))
    {
      int state = mqtt_client.state();
      Logger::error("HA-MQTT", "Connect failed: " + String(state) + " (" + mqtt_state_description(state) + ")");
      delay(5000);
      attempts++;
    }
  }
  if (!mqtt_client.connected())
    Logger::error("HA-MQTT", "Max attempts reached, skipping");
}
