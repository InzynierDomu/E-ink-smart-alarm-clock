/**
 * @file online_update.cpp
 * @brief Implementation of the online firmware update check and download.
 */

#include "online_update.h"

#include "logger.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <SD.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <mbedtls/sha256.h>

#if __has_include("update_config.h")
#include "update_config.h"
#endif

#include "config.h"

namespace online_update
{
namespace
{
constexpr char tag[] = "UPDATE";
constexpr char temp_path[] = "/firmware.dl";
constexpr char final_path[] = "/firmware.bin";
constexpr uint32_t no_data_timeout_ms = 15000;

/// Prepares the TLS connection: with the certificate from update_config.h the server is verified, otherwise it is not
/// (then the SHA-256 from the manifest only protects against a damaged file, not against a forged server).
void prepare_client(WiFiClientSecure& client)
{
#ifdef UPDATE_CA_CERT
  client.setCACert(UPDATE_CA_CERT);
#else
  client.setInsecure();
#endif
  client.setHandshakeTimeout(15); // seconds
}

std::string hex(const unsigned char* data, size_t length)
{
  static const char digits[] = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < length; ++i)
  {
    out += digits[data[i] >> 4];
    out += digits[data[i] & 0x0F];
  }
  return out;
}

void remove_temp()
{
  if (SD.exists(temp_path))
    SD.remove(temp_path);
}
} // namespace

bool is_configured()
{
#ifdef UPDATE_MANIFEST_URL
  return true;
#else
  return false;
#endif
}

Check_result check()
{
  Check_result result;
#ifndef UPDATE_MANIFEST_URL
  return result;
#else
  if (WiFi.status() != WL_CONNECTED)
  {
    result.status = Check_status::no_wifi;
    return result;
  }

  WiFiClientSecure client;
  prepare_client(client);
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(9000);
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  if (!http.begin(client, UPDATE_MANIFEST_URL))
  {
    result.status = Check_status::network_error;
    result.detail = "cannot start the request";
    return result;
  }

  const int code = http.GET();
  if (code != 200)
  {
    result.status = Check_status::network_error;
    result.detail = "HTTP " + std::to_string(code);
    http.end();
    return result;
  }
  const int length = http.getSize();
  if (length > static_cast<int>(update_manifest::max_manifest_size))
  {
    result.status = Check_status::bad_manifest;
    result.detail = update_manifest::describe(update_manifest::Parse_error::too_large);
    http.end();
    return result;
  }
  const String body = http.getString();
  http.end();

  const update_manifest::Parse_error error = update_manifest::parse(body.c_str(), result.manifest);
  if (error != update_manifest::Parse_error::none)
  {
    result.status = Check_status::bad_manifest;
    result.detail = update_manifest::describe(error);
    return result;
  }

  result.status = update_manifest::is_newer(config::version.c_str(), result.manifest.version) ? Check_status::available :
                                                                                                Check_status::up_to_date;
  return result;
#endif
}

Download_status download(const update_manifest::Manifest& manifest)
{
  if (WiFi.status() != WL_CONNECTED)
    return Download_status::no_wifi;
  if (SD.cardType() == CARD_NONE)
    return Download_status::sd_error;

  WiFiClientSecure client;
  prepare_client(client);
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(10000);
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  if (!http.begin(client, manifest.url.c_str()))
    return Download_status::network_error;

  const int code = http.GET();
  if (code != 200)
  {
    Logger::error(tag, "Firmware download HTTP " + String(code));
    http.end();
    return Download_status::network_error;
  }
  const int announced = http.getSize();
  if (announced > 0 && static_cast<uint32_t>(announced) != manifest.size)
  {
    Logger::error(tag, "Firmware size differs from the manifest");
    http.end();
    return Download_status::size_mismatch;
  }

  remove_temp();
  File file = SD.open(temp_path, FILE_WRITE);
  if (!file)
  {
    http.end();
    return Download_status::sd_error;
  }

  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);

  WiFiClient* stream = http.getStreamPtr();
  static uint8_t buffer[2048];
  uint32_t received = 0;
  uint32_t last_data = millis();
  Download_status status = Download_status::ok;

  while (received < manifest.size)
  {
    const int available = stream->available();
    if (available <= 0)
    {
      if (!stream->connected() || millis() - last_data > no_data_timeout_ms)
      {
        status = Download_status::network_error;
        break;
      }
      delay(5);
      continue;
    }
    size_t want = static_cast<size_t>(available) < sizeof(buffer) ? static_cast<size_t>(available) : sizeof(buffer);
    if (want > manifest.size - received)
      want = manifest.size - received;
    const int got = stream->readBytes(buffer, want);
    if (got <= 0)
    {
      status = Download_status::network_error;
      break;
    }
    if (file.write(buffer, got) != static_cast<size_t>(got))
    {
      status = Download_status::sd_error;
      break;
    }
    mbedtls_sha256_update(&sha, buffer, got);
    received += got;
    last_data = millis();
  }

  unsigned char digest[32];
  mbedtls_sha256_finish(&sha, digest);
  mbedtls_sha256_free(&sha);
  file.close();
  http.end();

  if (status == Download_status::ok && received != manifest.size)
    status = Download_status::size_mismatch;
  if (status == Download_status::ok && hex(digest, sizeof(digest)) != manifest.sha256)
    status = Download_status::checksum_mismatch;
  if (status == Download_status::ok)
  {
    // read the size back: a failing card can accept writes and still lose data
    File saved = SD.open(temp_path, FILE_READ);
    const bool size_ok = saved && saved.size() == manifest.size;
    if (saved)
      saved.close();
    if (!size_ok)
      status = Download_status::sd_error;
  }
  if (status == Download_status::ok)
  {
    if (SD.exists(final_path))
      SD.remove(final_path);
    if (!SD.rename(temp_path, final_path))
      status = Download_status::sd_error;
  }
  if (status != Download_status::ok)
    remove_temp();
  return status;
}

const char* describe(Check_status status)
{
  switch (status)
  {
  case Check_status::not_configured: return "Sprawdzanie aktualizacji nie jest skonfigurowane w tej wersji.";
  case Check_status::no_wifi: return "Brak połączenia z Wi-Fi.";
  case Check_status::network_error: return "Nie udało się połączyć z serwerem aktualizacji.";
  case Check_status::bad_manifest: return "Serwer odpowiedział w nieprawidłowym formacie.";
  case Check_status::up_to_date: return "Masz najnowszą wersję.";
  case Check_status::available: return "Dostępna jest nowsza wersja.";
  }
  return "";
}

const char* describe(Download_status status)
{
  switch (status)
  {
  case Download_status::ok: return "Pobrano.";
  case Download_status::no_wifi: return "Brak połączenia z Wi-Fi.";
  case Download_status::network_error: return "Pobieranie przerwane lub serwer nie odpowiada. Firmware nie został zmieniony.";
  case Download_status::size_mismatch: return "Rozmiar pliku nie zgadza się z opisem. Firmware nie został zmieniony.";
  case Download_status::checksum_mismatch: return "Suma kontrolna pliku jest błędna. Firmware nie został zmieniony.";
  case Download_status::sd_error: return "Nie udało się zapisać pliku na karcie SD. Firmware nie został zmieniony.";
  }
  return "";
}
} // namespace online_update
