#include "Time/FileTime.h"

#include <cstdio>

namespace NLS::Base
{
namespace
{
/// Samples both clock origins once; the difference maps a file timestamp onto the Unix epoch.
std::chrono::nanoseconds FileTimeEpochOffset()
{
    using Nanoseconds = std::chrono::nanoseconds;
    static const auto offset = std::chrono::duration_cast<Nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()) -
        std::chrono::duration_cast<Nanoseconds>(
            std::filesystem::file_time_type::clock::now().time_since_epoch());
    return offset;
}
}

NLS::Time::DateTime FileTimeToDateTime(const std::filesystem::file_time_type time)
{
    if (time == std::filesystem::file_time_type::min())
        return {};

    using Nanoseconds = std::chrono::nanoseconds;
    const auto sinceEpoch = std::chrono::duration_cast<Nanoseconds>(time.time_since_epoch()) +
        FileTimeEpochOffset();
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(sinceEpoch).count();
    if (seconds < 0)
        return {};
    return NLS::Time::DateTime::FromSecondsSinceUnixEpoch(static_cast<uint64_t>(seconds));
}

std::string FormatFileTime(const std::filesystem::file_time_type time)
{
    const auto dateTime = FileTimeToDateTime(time);
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    int ticks = 0;
    dateTime.ToComponents(year, month, day, hour, minute, second, ticks);

    char text[32]{};
    const int written = std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d",
        year, month, day, hour, minute);
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(text))
        return {};
    return text;
}
}
