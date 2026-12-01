/**
 * @file config_storage.h
 * @brief Configuration file storage with CRC32 check and a backup copy.
 *
 * Files on the card: config.json (+ config.crc) is the current configuration, config.bak (+ config.bak.crc) the previous one,
 * config.tmp is used only while saving. A configuration without a .crc file is accepted if it parses, so it can be prepared
 * or edited by hand (delete the .crc file after editing).
 */

#pragma once
#include <stddef.h>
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

/// What was found in one configuration file.
enum class File_state
{
  ok,
  ok_no_checksum, ///< usable, there is no .crc file next to it
  missing,
  unreadable,
  invalid_json,
  checksum_unreadable,
  checksum_mismatch
};

struct File_report
{
  File_state state;
  size_t size; ///< bytes read, 0 if the file is missing or cannot be read
};

/// Details of a load, for the log.
struct Load_report
{
  File_report primary;
  File_report backup;
};

/// The step at which a save failed.
enum class Save_error
{
  none,
  invalid_content,
  temp_write,
  temp_verify,
  backup_rename,
  checksum_write,
  final_rename,
  backup_write ///< the configuration is saved, only the first backup could not be created
};

/// One line about both files, e.g. "config.json checksum mismatch (512 B), config.bak ok (500 B)".
std::string summary(const Load_report& report);

/// Description of a failed save step, for the log.
const char* describe(Save_error error);

/// CRC-32 (IEEE 802.3, the same as zip).
uint32_t crc32(const std::string& data);

/**
 * @brief Loads the best available configuration. Does not modify any file.
 * @param fs File system to read from.
 * @param out Receives the JSON text when the result is primary or backup, otherwise it is cleared.
 * @param report If given, receives the state of both files (the backup is then checked even when it is not needed).
 */
Source load(Config_fs& fs, std::string& out, Load_report* report = nullptr);

/**
 * @brief Saves a new configuration. Written data is read back and compared before the current files are touched.
 *        The previous valid configuration becomes the backup; an interrupted save leaves the old or the new one loadable.
 * @param fs File system to write to.
 * @param content JSON object as text.
 * @param error If given, receives the failed step; backup_write can come with a true result.
 * @return false if the content could not be stored (the previous configuration stays loadable).
 */
bool save(Config_fs& fs, const std::string& content, Save_error* error = nullptr);
} // namespace config_storage
