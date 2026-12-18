#pragma once
#include "BaseDef.h"

#include <cstdint>
#include <string>

namespace NLS::Time
{
/**
 * Tick constants.
 *
 * A tick is 100 nanoseconds and the origin is 0001-01-01, not the Unix epoch. That unit and origin are
 * required by interoperability: .NET's System.DateTime stores exactly this representation, so a timestamp
 * written on one side reads back as the same instant on the other. Internally normalising to "seconds
 * since 1970" would drop the sub-second precision that filesystem timestamps and archive metadata are
 * recorded at.
 */
enum : int64_t
{
    kNanosecondsPerTick = 100,
    kTicksPerMillisecond = 10000,
    kMillisecondsPerSecond = 1000,
    kTicksPerSecond = kTicksPerMillisecond * kMillisecondsPerSecond,
    kSecondsPerMinute = 60,
    kMinutesPerHour = 60,
    kSecondsPerHour = kMinutesPerHour * kSecondsPerMinute,
    kHoursPerDay = 24,
    kSecondsPerDay = kHoursPerDay * kSecondsPerHour,
    kSecondsPerCommonYear = 365 * kSecondsPerDay,
    kSecondsPerLeapYear = 366 * kSecondsPerDay,
};

/**
 * A point in time, stored as 64-bit 100-nanosecond ticks since 0001-01-01.
 *
 * Distinct from NLS::Time::Date, which exists and is unrelated: that one formats "today" as a string and
 * is not a point-in-time type. Keeping them separate rather than widening Date means callers that want
 * the date string keep a cheap helper, and callers that need arithmetic get one.
 *
 * Serialisation is deliberately absent. A serialisation hook with an empty body would write data that
 * cannot be read back, which is a worse failure than a type that plainly offers none.
 */
struct NLS_BASE_API DateTime
{
    enum Month
    {
        kJanuary = 1,
        kFebruary,
        kMarch,
        kApril,
        kMay,
        kJune,
        kJuly,
        kAugust,
        kSeptember,
        kOctober,
        kNovember,
        kDecember,
    };

    DateTime();

    /**
     * From explicit components. Year is the actual year (1970 is year 1970), month and day are one-based,
     * hour/minute/second zero-based. One-based month/day matches how dates are written, so a caller
     * constructing from a parsed date does not have to adjust it.
     */
    DateTime(int year, int month, int day, int hour = 0, int minute = 0, int second = 0, int ticks = 0);

    void ToComponents(int& year, int& month, int& day, int& hour, int& minute, int& second,
        int& ticks) const;

    /// Ticks between 0001-01-01 and the Unix epoch. The unit test asserts the round-trip through it,
    /// because an off-by-epoch constant is the failure mode this representation actually has.
    static constexpr int64_t kUnixEpochInTicks = 621355968000000000LL;

    [[nodiscard]] uint64_t GetSecondsSinceUnixEpoch() const
    {
        return static_cast<uint64_t>((ticks - kUnixEpochInTicks) / kTicksPerSecond);
    }
    [[nodiscard]] uint64_t GetMillisecondsSinceUnixEpoch() const
    {
        return static_cast<uint64_t>((ticks - kUnixEpochInTicks) / kTicksPerMillisecond);
    }
    static DateTime FromSecondsSinceUnixEpoch(uint64_t seconds);
    static DateTime FromMicrosecondsSinceUnixEpoch(uint64_t microseconds);

    /// From a YYYY-MM-DDThh:mm:ss string. All components optional. Time-zone designators are not accepted:
    /// silently ignoring a trailing 'Z' would report a local time as UTC, which is worse than not parsing it.
    static DateTime FromISO8601DateTimeString(const std::string& dateTimeString);
    void ToISO8601DateTimeString(std::string& result, int fractionalDigits = -1) const;
    [[nodiscard]] std::string ToISO8601DateTimeString(int fractionalDigits = -1) const;

    /// Gregorian leap-year rule.
    static bool IsLeapYear(int year);

    // Defined inline rather than in the .cpp.
    //
    // A friend function declared inside the class does not inherit the class's DLL export macro, so an
    // out-of-line definition would be an unresolved external for every other library that compares two
    // timestamps -- the single most common use of this type. Inline also keeps the comparison beside the
    // representation it compares.
    friend bool operator<(const DateTime& d0, const DateTime& d1) { return d0.ticks < d1.ticks; }
    friend bool operator==(const DateTime& d0, const DateTime& d1) { return d0.ticks == d1.ticks; }
    friend bool operator!=(const DateTime& d0, const DateTime& d1) { return !(d0 == d1); }

    /// The raw tick count. Public because callers read it directly to serialise, delta or compare without
    /// going through component decomposition; a getter would force every such site to change.
    int64_t ticks;
};

/// Convert a Unix timestamp (seconds since 1970) into a DateTime.
///
/// NLS_BASE_API because this is a FREE function: DateTime's member functions are exported by the struct's
/// export macro, but a free function needs its own or it cannot cross the DLL boundary. This was caught by a
/// LNK2019 when the local file-system handler first called it from NLS_Core.
NLS_BASE_API void UnixTimeToNlsTime(int64_t unixTime, DateTime& dateTime);

/// Whole seconds from start to end, signed.
[[nodiscard]] int64_t SecondsBetween(const DateTime& start, const DateTime& end);

/// The current time.
[[nodiscard]] DateTime GetCurrentTimeAsDateTime();

/**
 * The same instant truncated to the precision the local filesystem can express.
 *
 * Some platforms report file times only to the nearest second. Truncating before comparing two timestamps
 * avoids a mismatch that comes from the filesystem's resolution rather than from the files.
 */
[[nodiscard]] DateTime ToLocalFileSystemPrecision(const DateTime& dt);
} // namespace NLS::Time
