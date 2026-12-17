#include "Assets/VersionTracker.h"

#include <charconv>
#include <limits>

namespace NLS::Core
{
std::optional<uint64_t> VersionTracker::Read(std::string_view encoded)
{
    if (encoded.empty())
        return std::nullopt;
    uint64_t current = 0;
    const auto end = encoded.data() + encoded.size();
    const auto parsed = std::from_chars(encoded.data(), end, current);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        return std::nullopt;
    return current;
}

std::optional<uint64_t> VersionTracker::Next(std::string_view encoded)
{
    const auto current = Read(encoded);
    if (!current || *current == (std::numeric_limits<uint64_t>::max)())
        return std::nullopt;
    return *current + 1;
}
} // namespace NLS::Core
