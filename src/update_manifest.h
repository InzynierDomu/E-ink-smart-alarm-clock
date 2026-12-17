/**
 * @file update_manifest.h
 * @brief Rules for the online firmware update: reading the manifest (latest.json) and comparing versions.
 *        No Arduino dependencies, so that it can be covered by unit tests on the computer.
 *
 * Manifest example:
 * {"version":"1.3.6","url":"https://example.com/firmware.bin","size":1555120,"sha256":"<64 hex characters>","notes":"short text"}
 */

#pragma once
#include <ArduinoJson.h>
#include <cstddef>
#include <cstdint>
#include <string>

namespace update_manifest
{
constexpr uint32_t max_firmware_size = 3UL * 1024UL * 1024UL; ///< Largest accepted firmware (fits in the application partition).
constexpr uint32_t min_firmware_size = 100UL * 1024UL; ///< Smaller files cannot be a firmware (guards against an error page).
constexpr size_t max_manifest_size = 4096; ///< Larger manifests are refused without parsing.
constexpr size_t sha256_hex_length = 64;

/// Version as three numbers; text after the third number (e.g. "-onecall6") is ignored.
struct Version
{
  int major = 0;
  int minor = 0;
  int patch = 0;
};

/**
 * @brief Reads a version like "1.3.5" or "1.3.4-onecall6".
 * @return false if the text does not start with three numbers separated by dots.
 */
inline bool parse_version(const std::string& text, Version& out)
{
  int parts[3] = {0, 0, 0};
  size_t pos = 0;
  for (int i = 0; i < 3; ++i)
  {
    if (pos >= text.size() || text[pos] < '0' || text[pos] > '9')
      return false;
    long value = 0;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9')
    {
      value = value * 10 + (text[pos] - '0');
      if (value > 100000)
        return false;
      ++pos;
    }
    parts[i] = static_cast<int>(value);
    if (i < 2)
    {
      if (pos >= text.size() || text[pos] != '.')
        return false;
      ++pos;
    }
  }
  if (pos < text.size() && text[pos] != '-' && text[pos] != '+')
    return false; // something like "1.3.5.1" or "1.3.5a" is not a version of ours
  out.major = parts[0];
  out.minor = parts[1];
  out.patch = parts[2];
  return true;
}

/// -1, 0 or 1 when a is older than, equal to or newer than b.
inline int compare(const Version& a, const Version& b)
{
  if (a.major != b.major)
    return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor)
    return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch)
    return a.patch < b.patch ? -1 : 1;
  return 0;
}

/// true only if both texts are valid versions and candidate is newer than current.
inline bool is_newer(const std::string& current, const std::string& candidate)
{
  Version a, b;
  return parse_version(current, a) && parse_version(candidate, b) && compare(b, a) > 0;
}

/// What the server announces about the newest firmware.
struct Manifest
{
  std::string version;
  std::string url;
  uint32_t size = 0;
  std::string sha256; ///< lower case hex
  std::string notes;
};

/// Why a manifest was refused.
enum class Parse_error
{
  none,
  too_large,
  invalid_json,
  missing_field,
  bad_version,
  bad_url,
  bad_size,
  bad_sha256
};

/// Short description of the error, for the log and the config page.
inline const char* describe(Parse_error error)
{
  switch (error)
  {
  case Parse_error::none: return "ok";
  case Parse_error::too_large: return "manifest too large";
  case Parse_error::invalid_json: return "manifest is not valid JSON";
  case Parse_error::missing_field: return "manifest lacks a required field";
  case Parse_error::bad_version: return "manifest version is not valid";
  case Parse_error::bad_url: return "manifest url must start with https://";
  case Parse_error::bad_size: return "manifest size is out of range";
  case Parse_error::bad_sha256: return "manifest sha256 is not valid";
  }
  return "unknown error";
}

/// true for exactly 64 hex characters (any case).
inline bool is_sha256_hex(const std::string& text)
{
  if (text.size() != sha256_hex_length)
    return false;
  for (char c : text)
  {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (!ok)
      return false;
  }
  return true;
}

/// Lower case copy of a hex text.
inline std::string to_lower(std::string text)
{
  for (char& c : text)
    if (c >= 'A' && c <= 'F')
      c = static_cast<char>(c + ('a' - 'A'));
  return text;
}

/**
 * @brief Reads the manifest JSON. Fields: version, url (https only), size (bytes), sha256 (hex); notes is optional.
 * @param json Manifest text.
 * @param out Receives the values on success (sha256 in lower case); left unchanged on failure.
 */
inline Parse_error parse(const std::string& json, Manifest& out)
{
  if (json.size() > max_manifest_size)
    return Parse_error::too_large;

  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok || !doc.is<JsonObject>())
    return Parse_error::invalid_json;

  if (!doc["version"].is<const char*>() || !doc["url"].is<const char*>() || !doc["sha256"].is<const char*>() ||
      !doc["size"].is<uint32_t>())
    return Parse_error::missing_field;

  Manifest m;
  m.version = doc["version"].as<const char*>();
  m.url = doc["url"].as<const char*>();
  m.sha256 = doc["sha256"].as<const char*>();
  m.size = doc["size"].as<uint32_t>();
  if (doc["notes"].is<const char*>())
    m.notes = doc["notes"].as<const char*>();

  Version v;
  if (!parse_version(m.version, v))
    return Parse_error::bad_version;
  if (m.url.rfind("https://", 0) != 0 || m.url.size() <= 8 || m.url.size() > 300)
    return Parse_error::bad_url;
  if (m.size < min_firmware_size || m.size > max_firmware_size)
    return Parse_error::bad_size;
  if (!is_sha256_hex(m.sha256))
    return Parse_error::bad_sha256;

  m.sha256 = to_lower(m.sha256);
  if (m.notes.size() > 200)
    m.notes.resize(200);
  out = m;
  return Parse_error::none;
}
} // namespace update_manifest
