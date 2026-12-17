#pragma once

#include <Math/Rect.h>
#include <Math/Vector2.h>
#include <Windowing/Window.h>

#include <UI/Panels/UiViewScale.h>

namespace NLS::Editor
{
/** @brief Converts editor layout points to window client coordinates and framebuffer pixels. */
struct EditorUiScale
{
    float clientPerPoint = 1.0f;
    float pixelsPerPoint = 1.0f;

    /**
     * @brief Accounts for platforms where the client already uses logical points.
     * @param dpi Requested monitor scale relative to 96 DPI.
     * @param clientWidth Client width in native window units.
     * @param framebufferWidth Backing image width in pixels.
     * @return Conversion factors for the current window.
     */
    [[nodiscard]] static EditorUiScale Resolve(float dpi, float clientWidth, float framebufferWidth)
    {
        const auto scale = UI::UiViewScale::Resolve(dpi, clientWidth, framebufferWidth);
        return {scale.clientPerPoint, scale.pixelsPerPoint};
    }

    /**
     * @brief Reads the current monitor and backing image scales.
     * @param window Editor window whose client coordinates are used.
     * @return Scale for this window.
     */
    [[nodiscard]] static EditorUiScale FromWindow(const Windowing::Window& window)
    {
        return Resolve(window.GetDpiScale(), window.GetSize().x, window.GetFramebufferSize().x);
    }

    /**
     * @brief Converts a native client position or extent to logical UI points.
     * @param value Client coordinates relative to the window origin.
     * @return Coordinates in editor layout space.
     */
    [[nodiscard]] Maths::Vector2 ToPoints(Maths::Vector2 value) const
    {
        return {value.x / clientPerPoint, value.y / clientPerPoint};
    }

    /**
     * @brief Converts a host-relative logical rectangle to desktop coordinates.
     * @param rect Rectangle in editor points.
     * @param origin Host client origin on the desktop.
     * @return Native screen rectangle.
     */
    [[nodiscard]] Maths::Rect ToScreen(Maths::Rect rect, Maths::Vector2 origin) const
    {
        return {origin.x + rect.x * clientPerPoint, origin.y + rect.y * clientPerPoint, rect.width * clientPerPoint, rect.height * clientPerPoint};
    }
};
} // namespace NLS::Editor
