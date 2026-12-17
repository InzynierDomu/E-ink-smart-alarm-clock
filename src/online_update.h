/**
 * @file online_update.h
 * @brief Checking for a newer firmware on the update server and downloading it to the SD card as /firmware.bin.
 *        The file is installed at the next start by checkAndPerformUpdateFromSD().
 *
 * The server address (and optionally the CA certificate) is not kept in the repository: it comes from include/update_config.h,
 * which defines UPDATE_MANIFEST_URL and optionally UPDATE_CA_CERT (PEM text). Without that file the feature is switched off.
 */

#pragma once
#include "update_manifest.h"

#include <string>

namespace online_update
{
/// true if this build knows the address of the update server.
bool is_configured();

/// Result of asking the server about the newest version.
enum class Check_status
{
  not_configured,
  no_wifi,
  network_error, ///< the server could not be reached or answered with an error
  bad_manifest, ///< the answer is not a valid manifest
  up_to_date,
  available
};

struct Check_result
{
  Check_status status = Check_status::not_configured;
  update_manifest::Manifest manifest; ///< filled for up_to_date and available
  std::string detail; ///< short reason for the log (no addresses)
};

/// Downloads and reads the manifest. Blocks for up to about 20 seconds.
Check_result check();

/// Result of downloading the firmware.
enum class Download_status
{
  ok,
  no_wifi,
  network_error,
  size_mismatch,
  checksum_mismatch,
  sd_error
};

/**
 * @brief Downloads the firmware described by the manifest to /firmware.bin on the SD card. The file is checked (size and SHA-256)
 *        before it gets its final name; on any error nothing is left behind. Blocks until the download ends (tens of seconds).
 */
Download_status download(const update_manifest::Manifest& manifest);

/// Text of the status for the config page (Polish, no addresses).
const char* describe(Check_status status);
const char* describe(Download_status status);
} // namespace online_update
