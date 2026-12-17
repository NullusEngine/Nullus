#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace NLS::Core
{
/// @brief Tracks the committed source refresh generation. Zero denotes an unscanned catalog.
class VersionTracker
{
public:
    static constexpr auto Key = "refreshVersion";

    /// @brief Validates the complete decimal generation stored in the Misc table.
    /// @param encoded Stored generation.
    /// @return Current generation, or no value for invalid data.
    static std::optional<uint64_t> Read(std::string_view encoded);

    /// @brief Computes the next generation without wrapping to an unscanned state.
    /// @param encoded Generation from the active write transaction.
    /// @return Next generation, or no value for corrupt or exhausted counters.
    static std::optional<uint64_t> Next(std::string_view encoded);
};
} // namespace NLS::Core
