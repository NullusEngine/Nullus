#include "Time/DateTime.h"

#include <cstdio>
#include <ctime>

namespace NLS::Time
{
namespace
{
// Days from 0001-01-01 to 1970-01-01. It is what kUnixEpochInTicks encodes:
// 621355968000000000 / kTicksPerSecond / kSecondsPerDay == 719162.
constexpr int64_t kDaysFromYearOneToUnixEpoch = 719162LL;

// Cumulative days before the first of each month, by leap/common year.
constexpr int kDaysBeforeMonthCommon[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
constexpr int kDaysBeforeMonthLeap[12] = { 0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335 };
} // namespace

DateTime::DateTime() : ticks(0)
{
}

bool DateTime::IsLeapYear(const int year)
{
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

DateTime::DateTime(const int year, const int month, const int day, const int hour, const int minute,
    const int second, const int inputTicks)
    : ticks(0)
{
    // Counted year by year rather than by a closed-form formula: the closed forms are where off-by-one
    // leap-year errors live, this runs once per construction, and the loop can be read against the rule
    // in IsLeapYear.
    int64_t days = 0;
    for (int y = 1; y < year; ++y)
        days += IsLeapYear(y) ? 366 : 365;

    const int safeMonth = month < 1 ? 1 : (month > 12 ? 12 : month);
    const int* daysBeforeMonth = IsLeapYear(year) ? kDaysBeforeMonthLeap : kDaysBeforeMonthCommon;
    days += daysBeforeMonth[safeMonth - 1];
    days += (day > 0 ? day - 1 : 0);

    ticks = ((days * kHoursPerDay + hour) * kSecondsPerHour + minute * kSecondsPerMinute + second)
        * kTicksPerSecond + inputTicks;
}

void DateTime::ToComponents(int& year, int& month, int& day, int& hour, int& minute, int& second,
    int& outTicks) const
{
    int64_t remaining = ticks;
    int64_t days = remaining / (kSecondsPerDay * kTicksPerSecond);
    remaining -= days * (kSecondsPerDay * kTicksPerSecond);

    year = 1;
    while (true)
    {
        const int daysInYear = IsLeapYear(year) ? 366 : 365;
        if (days < daysInYear)
            break;
        days -= daysInYear;
        ++year;
    }

    const int* daysBeforeMonth = IsLeapYear(year) ? kDaysBeforeMonthLeap : kDaysBeforeMonthCommon;
    int m = 11;
    while (m > 0 && days < daysBeforeMonth[m])
        --m;
    month = m + 1;
    day = static_cast<int>(days - daysBeforeMonth[m]) + 1;

    int64_t rest = remaining;
    hour = static_cast<int>(rest / (kSecondsPerHour * kTicksPerSecond));
    rest -= static_cast<int64_t>(hour) * kSecondsPerHour * kTicksPerSecond;
    minute = static_cast<int>(rest / (kSecondsPerMinute * kTicksPerSecond));
    rest -= static_cast<int64_t>(minute) * kSecondsPerMinute * kTicksPerSecond;
    second = static_cast<int>(rest / kTicksPerSecond);
    outTicks = static_cast<int>(rest - static_cast<int64_t>(second) * kTicksPerSecond);
}

DateTime DateTime::FromSecondsSinceUnixEpoch(const uint64_t seconds)
{
    DateTime result;
    result.ticks = kUnixEpochInTicks + static_cast<int64_t>(seconds) * kTicksPerSecond;
    return result;
}

DateTime DateTime::FromMicrosecondsSinceUnixEpoch(const uint64_t microseconds)
{
    DateTime result;
    // One microsecond is ten ticks; multiplying by 10 keeps the arithmetic integral.
    result.ticks = kUnixEpochInTicks + static_cast<int64_t>(microseconds) * 10;
    return result;
}

DateTime DateTime::FromISO8601DateTimeString(const std::string& dateTimeString)
{
    int year = 1;
    int month = 1;
    int day = 1;
    int hour = 0;
    int minute = 0;
    int second = 0;
    int fractionalTicks = 0;

    size_t position = 0;
    const size_t length = dateTimeString.size();

    auto readDigits = [&](const int count) -> int
    {
        int value = 0;
        for (int index = 0; index < count && position < length; ++index)
        {
            const char c = dateTimeString[position];
            if (c < '0' || c > '9')
                break;
            value = value * 10 + (c - '0');
            ++position;
        }
        return value;
    };

    year = readDigits(4);
    if (position < length && dateTimeString[position] == '-')
        ++position;
    month = readDigits(2);
    if (position < length && dateTimeString[position] == '-')
        ++position;
    day = readDigits(2);

    if (position < length && (dateTimeString[position] == 'T' || dateTimeString[position] == 't' ||
            dateTimeString[position] == ' '))
    {
        ++position;
        hour = readDigits(2);
        if (position < length && dateTimeString[position] == ':')
            ++position;
        minute = readDigits(2);
        if (position < length && dateTimeString[position] == ':')
            ++position;
        second = readDigits(2);

        if (position < length && dateTimeString[position] == '.')
        {
            ++position;
            // At most 7 fractional digits are meaningful at 100ns resolution (1 tick = 1e-7 s).
            int64_t scale = kTicksPerSecond / 10;
            while (position < length && scale > 0 && dateTimeString[position] >= '0' &&
                dateTimeString[position] <= '9')
            {
                fractionalTicks += static_cast<int>((dateTimeString[position] - '0') * scale);
                scale /= 10;
                ++position;
            }
        }
    }

    return DateTime(year, month, day, hour, minute, second, fractionalTicks);
}

void DateTime::ToISO8601DateTimeString(std::string& result, const int fractionalDigits) const
{
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    int subTicks = 0;
    ToComponents(year, month, day, hour, minute, second, subTicks);

    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02d",
        year, month, day, hour, minute, second);
    result = buffer;

    if (fractionalDigits > 0)
    {
        // Truncated, not rounded: a rendered timestamp must not report a later instant than the value it
        // came from, or a comparison against the original would disagree.
        int64_t scale = kTicksPerSecond / 10;
        const int digits = fractionalDigits > 7 ? 7 : fractionalDigits;
        result += '.';
        int64_t remaining = subTicks;
        for (int index = 0; index < digits; ++index)
        {
            const int digit = static_cast<int>(remaining / scale);
            remaining -= static_cast<int64_t>(digit) * scale;
            scale /= 10;
            result += static_cast<char>('0' + (digit % 10));
        }
    }
}

std::string DateTime::ToISO8601DateTimeString(const int fractionalDigits) const
{
    std::string result;
    ToISO8601DateTimeString(result, fractionalDigits);
    return result;
}


void UnixTimeToNlsTime(const int64_t unixTime, DateTime& dateTime)
{
    dateTime.ticks = DateTime::kUnixEpochInTicks + unixTime * kTicksPerSecond;
}

int64_t SecondsBetween(const DateTime& start, const DateTime& end)
{
    return (end.ticks - start.ticks) / kTicksPerSecond;
}

DateTime GetCurrentTimeAsDateTime()
{
    const std::time_t now = std::time(nullptr);
    DateTime result;
    UnixTimeToNlsTime(static_cast<int64_t>(now), result);
    return result;
}

DateTime ToLocalFileSystemPrecision(const DateTime& dt)
{
    DateTime result;
    // Truncated down, not rounded: rounding up could make a file look modified after an edit that had
    // already been observed.
    result.ticks = dt.ticks - (dt.ticks % kTicksPerSecond);
    return result;
}
} // namespace NLS::Time
