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
File_report read_file(Config_fs& fs, const char* path, const char* crc_path, std::string& out)
{
  if (!fs.exists(path))
    return {File_state::missing, 0};
  if (!fs.read(path, out))
    return {File_state::unreadable, 0};
  const size_t size = out.size();
  if (!is_json_object(out))
    return {File_state::invalid_json, size};
  if (!fs.exists(crc_path))
    return {File_state::ok_no_checksum, size};
  std::string stored;
  if (!fs.read(crc_path, stored))
    return {File_state::checksum_unreadable, size};
  if (stored != crc_text(out))
    return {File_state::checksum_mismatch, size};
  return {File_state::ok, size};
}

bool is_usable(const File_report& file)
{
  return file.state == File_state::ok || file.state == File_state::ok_no_checksum;
}

/// @return none, write_error if writing failed, verify_error if the file read back differs.
Save_error write_verified(Config_fs& fs, const char* path, const std::string& data, Save_error write_error, Save_error verify_error)
{
  if (!fs.write(path, data))
    return write_error;
  std::string check;
  if (!fs.read(path, check) || check != data)
    return verify_error;
  return Save_error::none;
}

const char* describe_state(File_state state)
{
  switch (state)
  {
    case File_state::ok:
      return "ok";
    case File_state::ok_no_checksum:
      return "ok, no checksum";
    case File_state::missing:
      return "missing";
    case File_state::unreadable:
      return "cannot be read";
    case File_state::invalid_json:
      return "is not valid JSON";
    case File_state::checksum_unreadable:
      return "checksum file cannot be read";
    case File_state::checksum_mismatch:
      return "checksum mismatch";
  }
  return "unknown";
}

std::string file_text(const char* name, const File_report& file)
{
  std::string text = std::string(name) + " " + describe_state(file.state);
  if (file.state != File_state::missing && file.state != File_state::unreadable)
  {
    char size[24];
    snprintf(size, sizeof(size), " (%u B)", static_cast<unsigned>(file.size));
    text += size;
  }
  return text;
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

std::string summary(const Load_report& report)
{
  return file_text("config.json", report.primary) + ", " + file_text("config.bak", report.backup);
}

const char* describe(Save_error error)
{
  switch (error)
  {
    case Save_error::none:
      return "no error";
    case Save_error::invalid_content:
      return "the new content is not a JSON object";
    case Save_error::temp_write:
      return "writing config.tmp failed";
    case Save_error::temp_verify:
      return "config.tmp read back differs from the written data";
    case Save_error::backup_rename:
      return "renaming the current files to the backup failed";
    case Save_error::checksum_write:
      return "writing or verifying config.crc failed";
    case Save_error::final_rename:
      return "renaming config.tmp to config.json failed";
    case Save_error::backup_write:
      return "saved, but the backup could not be created";
  }
  return "unknown";
}

Source load(Config_fs& fs, std::string& out, Load_report* report)
{
  Load_report found = {{File_state::missing, 0}, {File_state::missing, 0}};

  found.primary = read_file(fs, primary_path, primary_crc_path, out);
  if (is_usable(found.primary))
  {
    if (report)
    {
      std::string unused;
      found.backup = read_file(fs, backup_path, backup_crc_path, unused);
      *report = found;
    }
    return Source::primary;
  }

  found.backup = read_file(fs, backup_path, backup_crc_path, out);
  if (report)
    *report = found;
  if (is_usable(found.backup))
    return Source::backup;

  out.clear();
  if (found.primary.state == File_state::missing && found.backup.state == File_state::missing)
    return Source::no_file;
  return Source::corrupted;
}

bool save(Config_fs& fs, const std::string& content, Save_error* error)
{
  Save_error ignored;
  Save_error& failed = error ? *error : ignored;
  failed = Save_error::none;

  if (!is_json_object(content))
  {
    failed = Save_error::invalid_content;
    return false;
  }

  // 1. prove that the card stores the new data before touching the current files
  fs.remove(temp_path);
  failed = write_verified(fs, temp_path, content, Save_error::temp_write, Save_error::temp_verify);
  if (failed != Save_error::none)
  {
    fs.remove(temp_path);
    return false;
  }

  // 2. keep the current configuration as backup, but never overwrite a good backup with a damaged file
  std::string current;
  if (is_usable(read_file(fs, primary_path, primary_crc_path, current)))
  {
    fs.remove(backup_path);
    fs.remove(backup_crc_path);
    if ((fs.exists(primary_crc_path) && !fs.rename(primary_crc_path, backup_crc_path)) || !fs.rename(primary_path, backup_path))
    {
      failed = Save_error::backup_rename;
      return false;
    }
  }
  else
  {
    // the data file goes first: without its .crc a damaged but parsable file would be accepted
    fs.remove(primary_path);
    fs.remove(primary_crc_path);
  }

  // 3. checksum first, then the file: until the rename succeeds the backup is used
  failed = write_verified(fs, primary_crc_path, crc_text(content), Save_error::checksum_write, Save_error::checksum_write);
  if (failed != Save_error::none)
    return false;
  if (!fs.rename(temp_path, primary_path))
  {
    failed = Save_error::final_rename;
    return false;
  }

  // 4. no usable backup (very first save or both files were damaged): create it right away
  std::string backup;
  if (!is_usable(read_file(fs, backup_path, backup_crc_path, backup)))
  {
    const bool data_written = fs.write(backup_path, content);
    const bool crc_written = fs.write(backup_crc_path, crc_text(content));
    if (!data_written || !crc_written)
      failed = Save_error::backup_write;
  }
  return true;
}
} // namespace config_storage
