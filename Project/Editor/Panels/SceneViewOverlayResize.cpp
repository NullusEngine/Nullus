#include "Panels/SceneViewOverlayResize.h"

namespace NLS::Editor
{
bool HasOverlayResizeEdge(const OverlayResizeEdge value, const OverlayResizeEdge bit)
{
    return (static_cast<uint8_t>(value) & static_cast<uint8_t>(bit)) != 0u;
}

bool IsOverlayResizeCorner(const OverlayResizeEdge value)
{
    const auto bits = static_cast<uint8_t>(value);
    return bits != 0u && (bits & (bits - 1u)) != 0u;
}

OverlayResizeEdge HitTestOverlayResizeHandle(const NLS::Maths::Rect rect, const NLS::Maths::Vector2 point)
{
    // An overlay smaller than its own corner size exposes no handles.
    if (rect.width < OverlayResizeCornerSize || rect.height < OverlayResizeCornerSize) return OverlayResizeEdge::None;
    const bool left = point.x >= rect.x && point.x <= rect.x + OverlayResizeSideSize;
    const bool right = point.x <= rect.x + rect.width && point.x >= rect.x + rect.width - OverlayResizeSideSize;
    const bool top = point.y >= rect.y && point.y <= rect.y + OverlayResizeSideSize;
    const bool bottom = point.y <= rect.y + rect.height && point.y >= rect.y + rect.height - OverlayResizeSideSize;
    if (!left && !right && !top && !bottom) return OverlayResizeEdge::None;
    if ((left || right) && !top && !bottom)
    {
        // Side handles are a thin strip; the far end is left alone so the corner stays a corner.
        return left ? OverlayResizeEdge::Left : OverlayResizeEdge::Right;
    }
    if ((top || bottom) && !left && !right) return top ? OverlayResizeEdge::Top : OverlayResizeEdge::Bottom;
    if (top && left) return static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Top) | static_cast<uint8_t>(OverlayResizeEdge::Left));
    if (top && right) return static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Top) | static_cast<uint8_t>(OverlayResizeEdge::Right));
    if (bottom && left) return static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Bottom) | static_cast<uint8_t>(OverlayResizeEdge::Left));
    return static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Bottom) | static_cast<uint8_t>(OverlayResizeEdge::Right));
}

NLS::Maths::Rect ResizeOverlayRect(const NLS::Maths::Rect rect, const OverlayResizeEdge edge,
    const NLS::Maths::Vector2 delta, const NLS::Maths::Vector2 minSize, const NLS::Maths::Vector2 maxSize,
    const NLS::Maths::Rect viewport)
{
    if (edge == OverlayResizeEdge::None) return rect;
    auto result = rect;
    if (HasOverlayResizeEdge(edge, OverlayResizeEdge::Left)) result.x += delta.x;
    if (HasOverlayResizeEdge(edge, OverlayResizeEdge::Top)) result.y += delta.y;
    if (HasOverlayResizeEdge(edge, OverlayResizeEdge::Right)) result.width += delta.x;
    if (HasOverlayResizeEdge(edge, OverlayResizeEdge::Bottom)) result.height += delta.y;
    if (HasOverlayResizeEdge(edge, OverlayResizeEdge::Left)) result.width -= delta.x;
    if (HasOverlayResizeEdge(edge, OverlayResizeEdge::Top)) result.height -= delta.y;

    const float width = (std::clamp)(result.width, minSize.x, maxSize.x);
    const float height = (std::clamp)(result.height, minSize.y, maxSize.y);
    // Keep the edge opposite the grabbed one fixed while the clamped size is applied.
    const float right = result.x + result.width;
    const float bottom = result.y + result.height;
    if (HasOverlayResizeEdge(edge, OverlayResizeEdge::Left)) result.x = right - width;
    if (HasOverlayResizeEdge(edge, OverlayResizeEdge::Top)) result.y = bottom - height;
    result.width = width;
    result.height = height;

    if (result.x < viewport.x)
    {
        result.width -= viewport.x - result.x;
        result.x = viewport.x;
    }
    if (result.y < viewport.y)
    {
        result.height -= viewport.y - result.y;
        result.y = viewport.y;
    }
    const float viewportRight = viewport.x + viewport.width;
    const float viewportBottom = viewport.y + viewport.height;
    if (result.x + result.width > viewportRight) result.width = viewportRight - result.x;
    if (result.y + result.height > viewportBottom) result.height = viewportBottom - result.y;
    result.width = (std::max)(result.width, minSize.x);
    result.height = (std::max)(result.height, minSize.y);
    return result;
}

const char* OverlayResizeCursorName(const OverlayResizeEdge edge)
{
    switch (edge)
    {
    case OverlayResizeEdge::Left:
    case OverlayResizeEdge::Right: return "resize-horizontal";
    case OverlayResizeEdge::Top:
    case OverlayResizeEdge::Bottom: return "resize-vertical";
    case static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Top) | static_cast<uint8_t>(OverlayResizeEdge::Left)):
    case static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Bottom) | static_cast<uint8_t>(OverlayResizeEdge::Right)):
        return "resize-diagonal-down";
    case static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Top) | static_cast<uint8_t>(OverlayResizeEdge::Right)):
    case static_cast<OverlayResizeEdge>(static_cast<uint8_t>(OverlayResizeEdge::Bottom) | static_cast<uint8_t>(OverlayResizeEdge::Left)):
        return "resize-diagonal-up";
    default: return "default";
    }
}
}
