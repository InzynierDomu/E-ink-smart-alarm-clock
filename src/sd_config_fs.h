/**
 * @file sd_config_fs.h
 * @brief SD card implementation of the file operations used by the configuration storage.
 */

#pragma once
#include "config_storage.h"

#include <SD.h>

class Sd_config_fs : public Config_fs
{
  public:
  bool exists(const char* path) override
  {
    return SD.exists(path);
  }

  bool read(const char* path, std::string& out) override
  {
    out.clear();
    File file = SD.open(path, "r");
    if (!file)
      return false;
    const size_t size = file.size();
    out.reserve(size);
    while (file.available())
      out += static_cast<char>(file.read());
    file.close();
    return out.size() == size;
  }

  bool write(const char* path, const std::string& data) override
  {
    File file = SD.open(path, FILE_WRITE);
    if (!file)
      return false;
    const size_t written = file.write(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    file.close();
    return written == data.size();
  }

  bool remove(const char* path) override
  {
    return SD.remove(path);
  }

  bool rename(const char* from, const char* to) override
  {
    return SD.rename(from, to);
  }
};
