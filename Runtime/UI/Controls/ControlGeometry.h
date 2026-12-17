#pragma once

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
/**
 * @brief Locate a control in the same surface coordinates as routed pointer events.
 * @param element Control whose layout and scroll ancestors are resolved.
 * @return Top-left corner of the control on the layout surface.
 */
[[nodiscard]] inline Maths::Vector2 GetSurfaceOrigin(const UIElement& element)
{
    Maths::Vector2 origin{};
    for (const UIElement* current = &element; current; current = current->GetParent())
    {
        const auto& rect = current->GetLayoutRect();
        origin += Maths::Vector2{rect.x, rect.y};
        const auto* parent = current->GetParent();
        if (parent && parent->GetLayout().mode == UILayoutMode::Scroll)
            origin -= parent->GetScrollOffset();
    }
    return origin;
}

/**
 * @brief Draws a filled rounded rectangle as one convex fan.
 * @param snapshot Snapshot receiving the geometry.
 * @param left Left edge in surface coordinates.
 * @param top Top edge in surface coordinates.
 * @param right Right edge in surface coordinates.
 * @param bottom Bottom edge in surface coordinates.
 * @param radius Corner radius; clamped to half the smaller side, and a non-positive radius
 * draws a plain rectangle.
 * @param color Fill colour.
 * @param clipIndex Clip index for the batch.
 * @param sortKey Batch sort key.
 *
 * Controls that paint their own graphic (a slider groove, a checkbox box) need this shape rather
 * than a square quad: the square corners are what made those parts read as bars and blocks
 * instead of the rounded parts every skin draws.
 */
/**
 * @brief Moves a colour partway toward another.
 * @param from Colour to start from.
 * @param toward Colour to move toward.
 * @param amount Blend factor, clamped to [0, 1].
 * @return The blended colour.
 *
 * Controls derive their shades from the colours a style already carries (a scrollbar thumb from
 * its track colour, a slider's disabled thumb from its groove) rather than authoring a second
 * palette, and they all blend the same way.
 */
[[nodiscard]] inline Maths::Color MixColor(const Maths::Color& from, const Maths::Color& toward, const float amount)
{
    const float t = (std::clamp)(amount, 0.0f, 1.0f);
    return {
        from.r + (toward.r - from.r) * t,
        from.g + (toward.g - from.g) * t,
        from.b + (toward.b - from.b) * t,
        from.a + (toward.a - from.a) * t,
    };
}

inline void AddRoundedRect(
    UIDrawSnapshot& snapshot,
    const float left, const float top, const float right, const float bottom,
    const float radius, const std::array<float, 4>& color,
    const uint32_t clipIndex, const uint64_t sortKey)
{
    const float clamped = (std::min)(radius, (std::min)(right - left, bottom - top) * 0.5f);
    if (clamped <= 0.0f)
    {
        snapshot.AddQuad(left, top, right, bottom, color, clipIndex, 0u, sortKey);
        return;
    }

    constexpr int kCornerSegments = 6;
    constexpr float kPi = 3.14159265358979323846f;
    std::vector<std::array<float, 2>> points;
    points.reserve(static_cast<size_t>(kCornerSegments + 1) * 4u);
    const auto arc = [&](const float centreX, const float centreY, const float start, const float end)
    {
        for (int step = 0; step <= kCornerSegments; ++step)
        {
            const float angle = start + (end - start) * static_cast<float>(step) / static_cast<float>(kCornerSegments);
            points.push_back({ centreX + clamped * std::cos(angle), centreY + clamped * std::sin(angle) });
        }
    };
    arc(left + clamped, top + clamped, kPi, kPi * 1.5f);
    arc(right - clamped, top + clamped, kPi * 1.5f, kPi * 2.0f);
    arc(right - clamped, bottom - clamped, 0.0f, kPi * 0.5f);
    arc(left + clamped, bottom - clamped, kPi * 0.5f, kPi);
    snapshot.AddTriangleFan(points, color, clipIndex, sortKey);
}
} // namespace NLS::UI
