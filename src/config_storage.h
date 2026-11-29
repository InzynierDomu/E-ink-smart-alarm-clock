/**
 * @file config_storage.h
 * @brief Configuration file storage with CRC32 check and a backup copy.
 *
 * Files on the card: config.json (+ config.crc) is the current configuration, config.bak (+ config.bak.crc) the previous one,
 * config.tmp is used only while saving. A configuration without a .crc file is accepted if it parses, so it can be prepared
 * or edited by hand (delete the .crc file after editing).
 */

#pragma once
#include <stdint.h>
#include <string>

/// Minimal file operations needed by the storage, implemented for the SD card and faked in unit tests.
class Config_fs
{
  public:
  virtual ~Config_fs() = default;
  virtual bool exists(const char* path) = 0;
  virtual bool read(const char* path, std::string& out) = 0;
  virtual bool write(const char* path, const std::string& data) = 0;
  virtual bool remove(const char* path) = 0;
  virtual bool rename(const char* from, const char* to) = 0;
};

namespace config_storage
{
constexpr char primary_path[] = "/config.json";
constexpr char primary_crc_path[] = "/config.crc";
constexpr char backup_path[] = "/config.bak";
constexpr char backup_crc_path[] = "/config.bak.crc";
constexpr char temp_path[] = "/config.tmp";

/// Where the loaded configuration came from.
enum class Source
{
  primary,
  backup,   ///< config.json is damaged or missing, the previous configuration was loaded
  no_file,  ///< there is no configuration on the card
  corrupted ///< configuration files exist but none of them is usable
};

/// CRC-32 (IEEE 802.3, the same as zip).
uint32_t crc32(const std::string& data);

/**
 * @brief Loads the best available configuration. Does not modify any file.
 * @param fs File system to read from.
 * @param out Receives the JSON text when the result is primary or backup, otherwise it is cleared.
 */
Source load(Config_fs& fs, std::string& out);

/**
 * @brief Saves a new configuration. Written data is read back and compared before the current files are touched.
 *        The previous valid configuration becomes the backup; an interrupted save leaves the old or the new one loadable.
 * @param fs File system to write to.
 * @param content JSON object as text.
 * @return false if the content could not be stored (the previous configuration stays loadable).
 */
bool save(Config_fs& fs, const std::string& content);
} // namespace config_storage
