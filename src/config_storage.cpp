/**
 * @file config_storage.cpp
 * @brief Implementation of the configuration storage with CRC32 check and backup copy.
 */

#include "config_storage.h"

#include <ArduinoJson.h>
#include <stdio.h>

namespace config_storage
{
namespace
{
bool is_json_object(const std::string& content)
{
  JsonDocument doc;
  if (deserializeJson(doc, content.c_str()))
    return false;
  return doc.is<JsonObject>();
}

std::string crc_text(const std::string& content)
{
  char buf[9];
  snprintf(buf, sizeof(buf), "%08lx", static_cast<unsigned long>(crc32(content)));
  return std::string(buf);
}

/// Reads a configuration and checks it; a missing .crc file is accepted, a wrong one is not.
bool read_valid(Config_fs& fs, const char* path, const char* crc_path, std::string& out)
{
  if (!fs.exists(path) || !fs.read(path, out) || !is_json_object(out))
    return false;
  if (!fs.exists(crc_path))
    return true;
  std::string stored;
  return fs.read(crc_path, stored) && stored == crc_text(out);
}

bool write_verified(Config_fs& fs, const char* path, const std::string& data)
{
  std::string check;
  return fs.write(path, data) && fs.read(path, check) && check == data;
}
} // namespace

uint32_t crc32(const std::string& data)
{
  uint32_t crc = 0xFFFFFFFFu;
  for (unsigned char byte : data)
  {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

Source load(Config_fs& fs, std::string& out)
{
  if (read_valid(fs, primary_path, primary_crc_path, out))
    return Source::primary;
  if (read_valid(fs, backup_path, backup_crc_path, out))
    return Source::backup;
  out.clear();
  if (!fs.exists(primary_path) && !fs.exists(backup_path))
    return Source::no_file;
  return Source::corrupted;
}

bool save(Config_fs& fs, const std::string& content)
{
  if (!is_json_object(content))
    return false;

  // 1. prove that the card stores the new data before touching the current files
  fs.remove(temp_path);
  if (!write_verified(fs, temp_path, content))
  {
    fs.remove(temp_path);
    return false;
  }

  // 2. keep the current configuration as backup, but never overwrite a good backup with a damaged file
  std::string current;
  if (read_valid(fs, primary_path, primary_crc_path, current))
  {
    fs.remove(backup_path);
    fs.remove(backup_crc_path);
    if (fs.exists(primary_crc_path) && !fs.rename(primary_crc_path, backup_crc_path))
      return false;
    if (!fs.rename(primary_path, backup_path))
      return false;
  }
  else
  {
    // the data file goes first: without its .crc a damaged but parsable file would be accepted
    fs.remove(primary_path);
    fs.remove(primary_crc_path);
  }

  // 3. checksum first, then the file: until the rename succeeds the backup is used
  if (!write_verified(fs, primary_crc_path, crc_text(content)))
    return false;
  if (!fs.rename(temp_path, primary_path))
    return false;

  // 4. no usable backup (very first save or both files were damaged): create it right away
  std::string backup;
  if (!read_valid(fs, backup_path, backup_crc_path, backup))
  {
    fs.write(backup_path, content);
    fs.write(backup_crc_path, crc_text(content));
  }
  return true;
}
} // namespace config_storage
