#pragma once

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
    /**
     * @brief Converts between logical layout points, native window client units and framebuffer pixels.
     * @note Layout runs in logical points so the same tree keeps its proportions at every display scale;
     *       the overlay then magnifies by `pixelsPerPoint`.
     */
    struct UiViewScale
    {
        /// Native client units per logical point. 1 when the client area already uses points.
        float clientPerPoint = 1.0f;
        /// Framebuffer pixels per logical point, used by the overlay projection and scissor.
        float pixelsPerPoint = 1.0f;

        /**
         * @brief Resolves the conversion factors for a surface.
         * @param dpi Monitor scale relative to 96 DPI.
         * @param clientWidth Client width in native window units.
         * @param framebufferWidth Backing image width in pixels.
         * @return Conversion factors for the current surface.
         */
        [[nodiscard]] static UiViewScale Resolve(float dpi, float clientWidth, float framebufferWidth)
        {
            const float backing = clientWidth > 0.0f && framebufferWidth > 0.0f ? framebufferWidth / clientWidth : 1.0f;
            const float pixels = std::isfinite(dpi) && dpi > 0.0f ? (std::max)(dpi, backing) : backing;
            return {pixels / backing, pixels};
        }

        /**
         * @brief Converts a native client position or extent to logical layout points.
         * @param value Client coordinates relative to the window origin.
         * @return Coordinates in layout space.
         */
        [[nodiscard]] NLS::Maths::Vector2 ToPoints(NLS::Maths::Vector2 value) const
        {
            return {value.x / clientPerPoint, value.y / clientPerPoint};
        }

        /**
         * @brief Converts a host-relative logical rectangle to native client coordinates.
         * @param rect Rectangle in logical points.
         * @param origin Host client origin in native units.
         * @return Native client rectangle.
         */
        [[nodiscard]] NLS::Maths::Rect ToClient(NLS::Maths::Rect rect, NLS::Maths::Vector2 origin) const
        {
            return {origin.x + rect.x * clientPerPoint, origin.y + rect.y * clientPerPoint,
                rect.width * clientPerPoint, rect.height * clientPerPoint};
        }
    };
} // namespace NLS::UI
