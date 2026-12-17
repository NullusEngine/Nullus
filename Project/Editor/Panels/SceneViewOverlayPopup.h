#pragma once

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstdint>

namespace NLS::Editor
{
// An overlay popup anchors its content under the collapsed overlay, flipping above or to the
// side when the viewport runs out, and keeps a 4px margin.
enum class OverlayPopupAnchor : uint8_t
{
    BelowLeft,
    BelowRight,
    AboveLeft,
    AboveRight,
    RightTop,
    LeftTop
};

struct OverlayPopupPlacement
{
    NLS::Maths::Rect rect{};
    OverlayPopupAnchor anchor = OverlayPopupAnchor::BelowLeft;
};

[[nodiscard]] OverlayPopupPlacement PlaceOverlayPopup(NLS::Maths::Rect anchorRect,
    NLS::Maths::Rect viewport, NLS::Maths::Vector2 popupSize, float margin = 4.0f);
}
