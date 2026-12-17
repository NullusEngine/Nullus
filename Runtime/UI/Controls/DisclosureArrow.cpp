#include "UI/Controls/DisclosureArrow.h"

#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace NLS::UI
{
void DrawDisclosureArrow(
    UiPaintContext& context,
    const NLS::Maths::Rect& bounds,
    const DisclosureArrowDirection direction,
    const NLS::Maths::Color& color)
{
    if (!context.IsValid())
        return;
    DrawDisclosureArrow(context.Snapshot(),
                        context.ToSurface(bounds),
                        direction,
                        {color.r, color.g, color.b, color.a * context.GetInheritedOpacity()},
                        context.GetClipIndex(),
                        context.GetDepth());
}

void DrawDisclosureArrow(UIDrawSnapshot& snapshot,
                         const NLS::Maths::Rect& rect,
                         const DisclosureArrowDirection direction,
                         const std::array<float, 4>& rgba,
                         const uint32_t clipIndex,
                         const uint64_t sortKey)
{
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    // foldout glyph inside its 13px skin box is 8px along the pointing axis and 9px
    // across it. The glyph scales with the bounds a host gives the arrow (a small toolbar marker
    // gets a small arrow) but never past that skin size: a tall host element must not grow a
    // tall arrow, a defect the previous fixed 6px cap hid by making every arrow the same
    // too-small triangle.
    const bool pointingDownOrUp =
        direction == DisclosureArrowDirection::Down || direction == DisclosureArrowDirection::Up;
    const float glyphAlong = (std::min)(
        (pointingDownOrUp ? rect.height : rect.width) * (8.0f / 13.0f), 8.0f);
    const float glyphAcross = (std::min)(
        (pointingDownOrUp ? rect.width : rect.height) * (9.0f / 13.0f), 9.0f);
    const float centerX = rect.x + rect.width * 0.5f;
    const float centerY = rect.y + rect.height * 0.5f;

    if (direction == DisclosureArrowDirection::Down)
    {
        snapshot.AddTriangle(
            {centerX - glyphAcross * 0.5f, centerY - glyphAlong * 0.5f},
            {centerX + glyphAcross * 0.5f, centerY - glyphAlong * 0.5f},
            {centerX, centerY + glyphAlong * 0.5f},
            rgba,
            clipIndex,
            sortKey);
        return;
    }

    if (direction == DisclosureArrowDirection::Up)
    {
        snapshot.AddTriangle(
            {centerX - glyphAcross * 0.5f, centerY + glyphAlong * 0.5f},
            {centerX + glyphAcross * 0.5f, centerY + glyphAlong * 0.5f},
            {centerX, centerY - glyphAlong * 0.5f},
            rgba,
            clipIndex,
            sortKey);
        return;
    }

    const float horizontal = direction == DisclosureArrowDirection::Left ? -glyphAlong : glyphAlong;
    snapshot.AddTriangle(
        {centerX - horizontal * 0.5f, centerY - glyphAcross * 0.5f},
        {centerX - horizontal * 0.5f, centerY + glyphAcross * 0.5f},
        {centerX + horizontal * 0.5f, centerY},
        rgba,
        clipIndex,
        sortKey);
}

DisclosureArrow::DisclosureArrow(std::string name, const DisclosureArrowDirection direction)
    : UIElement(UIElementType::DisclosureArrow, std::move(name)),
      m_direction(direction)
{
    SetInteractive(false);
    SetArrowColor({0.78f, 0.80f, 0.83f, 1.0f});
}

DisclosureArrow::DisclosureArrow(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::DisclosureArrow, std::move(name), nodeGuid)
{
    SetInteractive(false);
    SetArrowColor({0.78f, 0.80f, 0.83f, 1.0f});
}

void DisclosureArrow::OnPaint(UiPaintContext& context) const
{
    DrawDisclosureArrow(context, GetLayoutRect(), m_direction, GetStyle().color);
}
}
