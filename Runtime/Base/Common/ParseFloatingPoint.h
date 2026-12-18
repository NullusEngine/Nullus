#pragma once

#include "BaseDef.h"

#include <cmath>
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
}
