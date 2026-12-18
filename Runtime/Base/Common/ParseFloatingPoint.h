#pragma once

#include "BaseDef.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <type_traits>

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
 * @brief Formats a floating-point value with the shortest round-trippable text.
 * @param value Value to format.
 * @return The formatted text, or an empty string when formatting fails.
 * @note std::to_chars has no floating-point overload in libc++, so this goes through
 *       snprintf. "%.9g" for float and "%.17g" for double round-trip exactly.
 */
template<typename TNumber>
std::string FormatFloatingPoint(const TNumber value)
{
    static_assert(std::is_floating_point_v<TNumber>, "FormatFloatingPoint requires a float type");

    char buffer[64];
    const int written = std::is_same_v<TNumber, float>
        ? std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value))
        : std::snprintf(buffer, sizeof(buffer), "%.17g", static_cast<double>(value));
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(buffer))
        return {};
    return std::string(buffer, static_cast<size_t>(written));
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
