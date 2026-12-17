#include "Panels/SceneViewOverlayPopup.h"

#include <algorithm>

namespace NLS::Editor
{
namespace
{
float ClampAxis(const float value, const float minimum, const float maximum)
{
    if (maximum < minimum) return minimum;
    return (std::clamp)(value, minimum, maximum);
}
}

OverlayPopupPlacement PlaceOverlayPopup(const NLS::Maths::Rect anchorRect, const NLS::Maths::Rect viewport,
    const NLS::Maths::Vector2 popupSize, const float margin)
{
    OverlayPopupPlacement placement;
    const float width = std::min(popupSize.x, viewport.width);
    const float height = std::min(popupSize.y, viewport.height);
    const float viewportRight = viewport.x + viewport.width;
    const float viewportBottom = viewport.y + viewport.height;
    const float spaceBelow = viewportBottom - (anchorRect.y + anchorRect.height) - margin;
    const float spaceAbove = anchorRect.y - viewport.y - margin;
    const float spaceRight = viewportRight - anchorRect.x - margin;
    const float spaceLeft = anchorRect.x - viewport.x - margin;

    const bool below = spaceBelow >= height;
    const bool above = !below && spaceAbove >= height;
    const bool right = !below && !above && spaceRight >= width;

    float x = anchorRect.x;
    float y = anchorRect.y + anchorRect.height + margin;
    if (below)
    {
        // Left-aligned unless the content would overflow the right edge.
        placement.anchor = x + width <= viewportRight ? OverlayPopupAnchor::BelowLeft : OverlayPopupAnchor::BelowRight;
    }
    else if (above)
    {
        y = anchorRect.y - margin - height;
        placement.anchor = x + width <= viewportRight ? OverlayPopupAnchor::AboveLeft : OverlayPopupAnchor::AboveRight;
    }
    else if (right)
    {
        x = anchorRect.x + anchorRect.width + margin;
        y = anchorRect.y;
        placement.anchor = OverlayPopupAnchor::RightTop;
    }
    else
    {
        x = anchorRect.x - margin - width;
        y = anchorRect.y;
        placement.anchor = OverlayPopupAnchor::LeftTop;
    }
    x = ClampAxis(x, viewport.x, (std::max)(viewport.x, viewportRight - width));
    y = ClampAxis(y, viewport.y, (std::max)(viewport.y, viewportBottom - height));
    placement.rect = {x, y, width, height};
    return placement;
}
}
