#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace NLS::UI
{
/** @brief Scroll bounds along one axis in logical units. */
struct UIScrollRange
{
    float content;
    float viewport;

    /** @brief Measures the travel available after layout.
     * @return Maximum offset, or zero while the viewport is empty.
     */
    [[nodiscard]] float Maximum() const
    {
        return viewport > 0.0f ? (std::max)(0.0f, content - viewport) : 0.0f;
    }

    /** @brief Constrains an offset to the content.
     * @param offset Requested offset.
     * @return Offset in the current range.
     */
    [[nodiscard]] float Clamp(float offset) const
    {
        return (std::min)((std::max)(0.0f, offset), Maximum());
    }

    /** @brief Applies a wheel sample in the view's units.
     * @param offset Current offset.
     * @param delta Signed wheel travel.
     * @param step Logical units per wheel unit.
     * @return Clamped offset.
     */
    [[nodiscard]] float Advance(float offset, double delta, float step = 1.0f) const
    {
        return Clamp(static_cast<float>(offset + delta * step));
    }

    /** @brief Moves only far enough to show an item, aligning oversized items at the start.
     * @param offset Current offset.
     * @param start Leading edge of the item.
     * @param end Trailing edge of the item.
     * @return Offset for the revealed item.
     */
    [[nodiscard]] float Reveal(float offset, float start, float end) const
    {
        return Clamp((std::min)(start, (std::max)(offset, end - viewport)));
    }
};

/** @brief Half-open intervals of visible and materialized rows, including partial rows. */
struct UIVisibleRows
{
    size_t first = 0u;
    size_t end = 0u;
    size_t buildFirst = 0u;
    size_t buildEnd = 0u;

    /** @brief Resolves the first row to build for a given leading overscan.
     * @param first First visible row.
     * @param overscan Number of extra rows.
     * @return First model index represented by a child element.
     */
    [[nodiscard]] static size_t FirstBuilt(size_t first, size_t overscan)
    {
        return first - (std::min)(first, overscan);
    }

    /** @brief Retrieves the last visible row for inclusive frame statistics.
     * @return Last visible index, or zero for an empty range.
     */
    [[nodiscard]] size_t Last() const { return end > first ? end - 1u : 0u; }

    /** @brief Projects a viewport onto equally spaced rows.
     * @param count Number of rows in the model.
     * @param pitch Distance between row origins.
     * @param offset Scroll offset relative to the first row origin.
     * @param viewport Visible length along the scrolling axis.
     * @param overscan Extra rows to build on either side.
     * @return Visible interval and its bounded overscan interval.
     */
    [[nodiscard]] static UIVisibleRows Calculate(size_t count, float pitch, float offset, float viewport, size_t overscan = 0u)
    {
        if (count == 0u || !(pitch > 0.0f) || !(viewport > 0.0f) || !std::isfinite(offset))
            return {};
        const auto bound = [count](double index)
        {
            return index >= static_cast<double>(count) ? count : static_cast<size_t>((std::max)(0.0, index));
        };
        const size_t first = bound(std::floor(static_cast<double>(offset) / pitch));
        const size_t end = bound(std::ceil((static_cast<double>(offset) + viewport) / pitch));
        return {first, end, FirstBuilt(first, overscan), end + (std::min)(count - end, overscan)};
    }
};

/** @brief Applies a wheel sample using the collection model's scroll bounds.
 * @param view List, tree or table that owns the offset.
 * @param delta Signed wheel travel in logical units.
 * @return Whether the collection moved and needs to rebuild its rows.
 */
template<typename View>
[[nodiscard]] bool ScrollCollection(View& view, double delta)
{
    const float before = view.GetScrollOffset();
    view.SetScrollOffset(static_cast<float>(before + delta));
    return view.GetScrollOffset() != before;
}
} // namespace NLS::UI
