#pragma once

#include "BaseDef.h"
#include "Time/DateTime.h"

#include <chrono>
#include <filesystem>
#include <string>

namespace NLS::Base
{
/**
 * @brief Converts a filesystem timestamp to the engine's Time::DateTime.
 * @param time Timestamp read from the filesystem, for example from last_write_time.
 * @return The equivalent DateTime, or a default-constructed one when the value is unusable.
 * @note libc++ has no std::chrono::clock_cast, so the conversion goes through the two clock
 *       origins: both clocks report "now", and their difference maps one epoch onto the other.
 *       The offset is sampled once per process, which is what std::chrono::clock_cast does
 *       internally as well.
 */
[[nodiscard]] NLS_BASE_API NLS::Time::DateTime FileTimeToDateTime(std::filesystem::file_time_type time);

/**
 * @brief Formats a filesystem timestamp as local "YYYY-MM-DD HH:MM".
 * @param time Timestamp read from the filesystem.
 * @return The formatted text, or an empty string when the value is unusable.
 * @note Callers that need another layout should use FileTimeToDateTime and format the DateTime.
 */
[[nodiscard]] NLS_BASE_API std::string FormatFileTime(std::filesystem::file_time_type time);
}
