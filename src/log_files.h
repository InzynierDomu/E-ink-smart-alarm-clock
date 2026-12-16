/**
 * @file log_files.h
 * @brief Naming of the log history file. No Arduino dependencies, so that it can be unit tested on the computer.
 */

#pragma once
#include <string>

/**
 * @brief Gives the name of the file that keeps the previous log, next to the current one.
 *        "/logs.txt" becomes "/logs.old.txt"; a name without an extension gets ".old" appended.
 * @param path Path of the current log file.
 */
inline std::string old_log_path(const std::string& path)
{
  const size_t slash = path.find_last_of('/');
  const size_t dot = path.find_last_of('.');
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || dot == 0)
    return path + ".old";
  return path.substr(0, dot) + ".old" + path.substr(dot);
}
