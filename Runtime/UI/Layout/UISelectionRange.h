#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>

namespace NLS::UI
{
/** @brief Half-open range produced by an ordered selection gesture. */
struct UISelectionRange
{
    std::size_t first = 0u;
    std::size_t end = 0u;
};

/**
 * @brief Resolves an inclusive anchor-to-target range in an ordered collection.
 * @param count Number of entries in the collection.
 * @param anchor Anchor entry index.
 * @param target Target entry index.
 * @return Half-open range, or empty when either index is outside the collection.
 */
[[nodiscard]] inline std::optional<UISelectionRange> MakeSelectionRange(
    const std::size_t count, const std::size_t anchor, const std::size_t target)
{
    if (anchor >= count || target >= count)
        return std::nullopt;
    return UISelectionRange{(std::min)(anchor, target), (std::max)(anchor, target) + 1u};
}

/**
 * @brief Finds an inclusive range by values in an ordered collection.
 * @param values Ordered collection whose positions define the selection.
 * @param anchor Anchor value.
 * @param target Target value.
 * @param equal Compares collection values with the supplied values.
 * @return Half-open range, or empty when either value is absent.
 */
template<typename Range, typename Value, typename Equal = std::equal_to<>>
[[nodiscard]] std::optional<UISelectionRange> FindSelectionRange(
    const Range& values, const Value& anchor, const Value& target, Equal equal = {})
{
    std::optional<std::size_t> anchorIndex;
    std::optional<std::size_t> targetIndex;
    std::size_t index = 0u;
    for (const auto& value : values)
    {
        if (!anchorIndex && equal(value, anchor))
            anchorIndex = index;
        if (!targetIndex && equal(value, target))
            targetIndex = index;
        if (anchorIndex && targetIndex)
            return MakeSelectionRange(index + 1u, *anchorIndex, *targetIndex);
        ++index;
    }
    return std::nullopt;
}
} // namespace NLS::UI
