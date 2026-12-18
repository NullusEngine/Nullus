#pragma once

#include "BaseDef.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace NLS::Base
{
/**
 * @brief Parses a complete floating-point string.
 * @param text Text to parse; surrounding whitespace is rejected.
 * @param out Receives the parsed value when the call succeeds.
 * @return True when the whole string was consumed and the result is finite.
 * @note std::from_chars has no floating-point overload in libc++, so this goes through
 *       strtof/strtod. Those honour the active locale, hence the strict full-consumption check.
 */
template<typename TNumber>
bool ParseFloatingPoint(const std::string_view text, TNumber& out)
{
    static_assert(std::is_floating_point_v<TNumber>, "ParseFloatingPoint requires a float type");

    if (text.empty() || text.front() == ' ' || text.back() == ' ')
        return false;

    const std::string buffer(text);
    char* end = nullptr;
    if constexpr (std::is_same_v<TNumber, float>)
        out = std::strtof(buffer.c_str(), &end);
    else
        out = std::strtod(buffer.c_str(), &end);

    if (end != buffer.c_str() + buffer.size())
        return false;
    return std::isfinite(static_cast<double>(out));
}

/**
 * @brief Formats a floating-point value with the shortest text that round-trips.
 * @param value Value to format.
 * @return The formatted text, or an empty string when formatting fails.
 * @note std::to_chars has no floating-point overload in libc++, so the fixed and general
 *       renderings are grown in precision until each parses back to the same value, and the
 *       shorter of the two is returned. That reproduces std::to_chars' choice of notation.
 */
template<typename TNumber>
std::string FormatFloatingPoint(const TNumber value)
{
    static_assert(std::is_floating_point_v<TNumber>, "FormatFloatingPoint requires a float type");

    if (value == TNumber{0})
        return std::signbit(value) ? "-0" : "0";

    constexpr int kMaxDigits = std::is_same_v<TNumber, float> ? 9 : 17;
    char buffer[64];

    // std::to_chars emits the shortest text that round-trips, and prefers fixed notation while
    // the exponent is small. "%.*g" switches to scientific as soon as the exponent reaches the
    // digit count, so 100 would become "1e+02". Both candidates are built and the shorter one
    // wins, with fixed preferred on a tie.
    auto roundTrips = [&](const char* text) -> bool
    {
        if constexpr (std::is_same_v<TNumber, float>)
            return std::strtof(text, nullptr) == value;
        else
            return std::strtod(text, nullptr) == value;
    };

    std::string fixed;
    for (int decimals = 0; decimals <= kMaxDigits; ++decimals)
    {
        const int written = std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, static_cast<double>(value));
        if (written <= 0 || static_cast<size_t>(written) >= sizeof(buffer))
            break;
        std::string text(buffer, static_cast<size_t>(written));
        if (const auto dot = text.find('.'); dot != std::string::npos)
        {
            text.erase(text.find_last_not_of('0') + 1);
            if (!text.empty() && text.back() == '.')
                text.pop_back();
        }
        if (roundTrips(text.c_str()))
        {
            fixed = std::move(text);
            break;
        }
    }

    std::string general;
    for (int digits = 1; digits <= kMaxDigits; ++digits)
    {
        const int written = std::snprintf(buffer, sizeof(buffer), "%.*g", digits, static_cast<double>(value));
        if (written <= 0 || static_cast<size_t>(written) >= sizeof(buffer))
            continue;
        if (roundTrips(buffer))
        {
            general.assign(buffer, static_cast<size_t>(written));
            break;
        }
    }
    if (general.empty())
    {
        const int written = std::snprintf(buffer, sizeof(buffer), "%.*g", kMaxDigits, static_cast<double>(value));
        if (written <= 0 || static_cast<size_t>(written) >= sizeof(buffer))
            return fixed;
        general.assign(buffer, static_cast<size_t>(written));
    }

    if (fixed.empty())
        return general;
    return fixed.size() <= general.size() ? fixed : general;
}

/**
 * @brief Formats a floating-point value with a fixed number of fractional digits.
 * @param value Value to format.
 * @param digits Digits after the decimal point.
 * @return The formatted text, or "0" when formatting fails.
 * @note Mirrors std::to_chars(buffer, end, value, std::chars_format::fixed, digits).
 */
template<typename TNumber>
std::string FormatFloatingPointFixed(const TNumber value, const int digits)
{
    static_assert(std::is_floating_point_v<TNumber>, "FormatFloatingPointFixed requires a float type");

    char buffer[64];
    const int written = std::snprintf(buffer, sizeof(buffer), "%.*f", digits, static_cast<double>(value));
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(buffer))
        return "0";
    return std::string(buffer, static_cast<size_t>(written));
}
}
