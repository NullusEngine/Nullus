#pragma once

#include <Math/Rect.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace NLS::Editor
{
/** @brief Height of the self-drawn title strip shared by floating windows and their presenter. */
inline constexpr float kFloatingChromeHeight = 24.0f;
/** @brief Width of one caption button (minimize, maximize, close). */
inline constexpr float kFloatingWindowButtonWidth = 18.0f;
/** @brief Width reserved by all three caption buttons. */
inline constexpr float kFloatingWindowButtonsWidth = kFloatingWindowButtonWidth * 3.0f;

/**
 * @brief Places a floating dock inside a monitor's usable desktop bounds.
 * @param requested Desired screen rectangle.
 * @param work Desktop area excluding reserved system bars.
 * @return A rectangle with the title strip and resize edges on screen.
 */
[[nodiscard]] inline NLS::Maths::Rect FitFloatingDock(NLS::Maths::Rect requested, const NLS::Maths::Rect& work)
{
    if (work.width <= 0.0f || work.height <= 0.0f)
        return requested;
    requested.width = (std::min)(requested.width, work.width);
    requested.height = (std::min)(requested.height, work.height);
    requested.x = (std::clamp)(requested.x, work.x, work.x + (work.width - requested.width));
    requested.y = (std::clamp)(requested.y, work.y, work.y + (work.height - requested.height));
    return requested;
}

/**
 * @brief Aligns a drag preview to native window pixels, including on negative-origin displays.
 * @param target Preview rectangle in screen pixels.
 * @return Integral window bounds with a nonempty client area.
 */
[[nodiscard]] inline NLS::Maths::Rect DockPreviewPixels(const NLS::Maths::Rect& target)
{
    return {std::floor(target.x), std::floor(target.y), (std::max)(1.0f, std::floor(target.width)), (std::max)(1.0f, std::floor(target.height))};
}

/** @brief Caption button order, matching the container window. */
enum class FloatingWindowButton : uint8_t
{
    Minimize = 0,
    Maximize = 1,
    Close = 2
};

/**
 * @brief Return a caption button's client-space rectangle.
 * @param windowWidth Floating window client width in points.
 * @param button Caption button to place.
 * @return Rectangle at the far right of the chrome band.
 */
[[nodiscard]] inline NLS::Maths::Rect FloatingWindowButtonRect(const float windowWidth,
    const FloatingWindowButton button)
{
    const float left = windowWidth - kFloatingWindowButtonsWidth +
        kFloatingWindowButtonWidth * static_cast<float>(static_cast<int>(button));
    return { left, 0.0f, kFloatingWindowButtonWidth, kFloatingChromeHeight };
}
} // namespace NLS::Editor
