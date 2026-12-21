#include "UI/Layout/UIScrollRegion.h"

#include "UI/Core/UIElement.h"

#include <algorithm>

namespace NLS::UI
{
void BindVerticalScroll(UIElement& viewport, const UIScrollRange range, float& offset, const float step,
                        std::function<void(UIElement&)> changed)
{
    offset = range.Clamp(offset);
    const auto scroll = [range, &offset, step, changed = std::move(changed)](UIEvent& event)
    {
        const auto next = range.Advance(offset, event.wheel, step);
        if (offset == next)
            return;
        offset = next;
        event.StopPropagation();
        if (changed)
            changed(*event.currentTarget);
    };
    viewport.AddEventListener(UIEventType::Scroll, scroll);
}

    std::unique_ptr<UIElement> BuildScrollRegion(
        const UIScrollRegionSpec& spec,
        NLS::Maths::Vector2* outContentOffset,
        NLS::Maths::Vector2* outExtent)
    {
        if (spec.parentExtent.x <= 0.0f || spec.parentExtent.y <= 0.0f)
            return nullptr;
        if (spec.size.x < 0.0f || spec.size.y < 0.0f)
            return nullptr;

        // An axis that fills takes what the parent has left after this region's offset. The axes that do not fill keep
        // what they were given, which is how `{240, 0}` (a fixed sidebar at full height) and `{0, 0}` (a child that
        // owns the surface) both work: the zero names the axis that fills, not a zero-sized region.
        NLS::Maths::Vector2 extent = spec.size;
        if (spec.fill == UIScrollFill::Horizontal || spec.fill == UIScrollFill::Both)
            extent.x = std::max(0.0f, spec.parentExtent.x - spec.offset.x);
        if (spec.fill == UIScrollFill::Vertical || spec.fill == UIScrollFill::Both)
            extent.y = std::max(0.0f, spec.parentExtent.y - spec.offset.y);
        if (extent.x <= 0.0f || extent.y <= 0.0f)
            return nullptr;

        auto region = std::make_unique<UIElement>(UIElementType::Panel,
            spec.identity.empty() ? "scrollRegion" : spec.identity);
        if (region == nullptr)
            return nullptr;

        {
            // Scroll, not Stack: the mode is what makes the region clip its children and apply its scroll offset to
            // them. The extent is the region's own; the content is what grows past it.
            UILayoutParams layout;
            layout.mode = UILayoutMode::Scroll;
            layout.size = extent;
            layout.offsetMin = spec.offset;
            layout.anchorMin = { 0.0f, 0.0f };
            layout.anchorMax = { 0.0f, 0.0f };
            layout.clipChildren = true;
            region->SetLayout(layout);
        }
        {
            UIStyle style = region->GetStyle();
            // The border colour is the fill. The content inset is what leaves a visible rule around it, so no second
            // outline element is needed -- and one element is what keeps the rule and the region's bounds the same
            // rectangle.
            style.backgroundColor = spec.border ? spec.borderColor : spec.backgroundColor;
            region->SetStyle(style);
        }
        region->SetInteractive(false);

        // The content sits inside the rule. Half the border inset is the rule's own thickness, so the padding a caller
        // asked for is added to it rather than replacing it.
        const NLS::Maths::Vector2 contentOffset {
            spec.offset.x + spec.padding.x + spec.borderInset.x * 0.5f,
            spec.offset.y + spec.padding.y + spec.borderInset.y * 0.5f };

        if (outContentOffset != nullptr)
            outContentOffset->operator=(contentOffset);
        if (outExtent != nullptr)
            outExtent->operator=(extent);

        return region;
    }
}
