#pragma once

#include <Math/Color.h>
#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstdint>

namespace NLS::Editor
{
// Overlay resizer edges: side handles are 6px thick, corners 8px, and the left/top
// directions move the overlay origin as well as change its size.
enum class OverlayResizeEdge : uint8_t
{
    None = 0,
    Left = 1u << 0u,
    Bottom = 1u << 1u,
    Top = 1u << 2u,
    Right = 1u << 3u
};

inline constexpr float OverlayResizeSideSize = 6.0f;
inline constexpr float OverlayResizeCornerSize = 8.0f;

[[nodiscard]] bool HasOverlayResizeEdge(OverlayResizeEdge value, OverlayResizeEdge bit);
[[nodiscard]] bool IsOverlayResizeCorner(OverlayResizeEdge value);
// Which handle a point grabs, if any. Rects smaller than the corner size expose no handles.
[[nodiscard]] OverlayResizeEdge HitTestOverlayResizeHandle(NLS::Maths::Rect rect, NLS::Maths::Vector2 point);
// Applies a pointer delta to one handle and returns the resized rect, clamped to min/max
// and to the viewport. Growing from left/top keeps the far edge fixed.
[[nodiscard]] NLS::Maths::Rect ResizeOverlayRect(NLS::Maths::Rect rect, OverlayResizeEdge edge,
    NLS::Maths::Vector2 delta, NLS::Maths::Vector2 minSize, NLS::Maths::Vector2 maxSize,
    NLS::Maths::Rect viewport);
// Cursor semantics are kept here so the canvas does not hard-code per-handle switches.
[[nodiscard]] const char* OverlayResizeCursorName(OverlayResizeEdge edge);
}
