#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"
#include "UI/Layout/UIScrollRange.h"

#include <functional>
#include <memory>
#include <string>

namespace NLS::UI
{
class UIElement;

    // A scrolling sub-region of a surface.
    //
    // The immediate-mode UI spells this BeginChild: a rectangle inside the current window, laid out on its own,
    // clipped to its own bounds, and scrolled by the wheel while the pointer is over it. A panel with a list on the
    // left and details on the right is two of these; a console is one of these under a toolbar.
    //
    // The core already has the machinery: a layout whose mode is Scroll keeps its viewport fixed, clips its content,
    // offsets descendants during painting and hit testing, and routes a wheel sample to the scroll container under
    // the pointer. That is the pattern the
    // list and tree builders already use and that the ECS baking panel and the hierarchy scroll with today. What was
    // missing is a way to ask for one, which is what this is.
    //
    // Two things this deliberately does not do:
    //
    //   - It does not add a wrapper element between the region and its children. The proven builders put children
    //     directly into the scroll element with absolute offsets, and a wrapper would change what the scroll offset is
    //     applied to.
    //   - It does not position the children. A region is a frame; the caller's rows are the content, and only the
    //     caller knows what order they are in.
    enum class UIScrollFill : uint8_t
    {
        // Neither axis fills: the region takes the extents it is given.
        None,
        // The width fills the parent's remaining width; the height is the one given.
        Horizontal,
        // The height fills; the width is the one given.
        Vertical,
        // Both axes fill.
        Both
    };

    struct UIScrollRegionSpec
    {
        std::string identity;
        // The extents the region asks for. An axis that fills ignores its value here.
        NLS::Maths::Vector2 size { 0.0f, 0.0f };
        UIScrollFill fill = UIScrollFill::None;
        // The extents of the parent, which is what an axis that fills is measured against.
        // Passed explicitly rather than read from `parent`, because a host that positions its regions by hand knows
        // the surface it reserved and the parent's rect may not be arranged yet at build time.
        NLS::Maths::Vector2 parentExtent { 0.0f, 0.0f };
        NLS::Maths::Vector2 offset { 0.0f, 0.0f };
        // A border is the region's own fill drawn in `borderColor` with the content inset by `borderInset`, which is
        // what tells a user where one of two adjacent regions ends and the next begins.
        bool border = true;
        NLS::Maths::Vector2 borderInset { 5.0f, 4.0f };
        NLS::Maths::Color backgroundColor { 0.16f, 0.17f, 0.20f, 1.0f };
        NLS::Maths::Color borderColor { 0.27f, 0.29f, 0.33f, 1.0f };
        // Room between the border and the content, so rows are not flush against the rule. Reported to the caller
        // through `BuildScrollRegion`'s out `contentOffset`, because the caller is what positions the rows.
        NLS::Maths::Vector2 padding { 6.0f, 5.0f };
        bool scrollVertical = true;
        bool scrollHorizontal = false;
    };

    // One scrolling region.
    //
    // The returned element is the region itself, to be added to the tree the caller is building. Children are added
    // to it directly, positioned in its own space. `outContentOffset` is where the first child should go: the region's
    // padding plus half its border inset, so the content sits inside the rule rather than under it.
    //
    // `outExtent` is the region's own size, which a caller needs to know how much room its rows have before they
    // overflow and start scrolling.
    //
    // Returns null when the region would have no extent.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildScrollRegion(
        const UIScrollRegionSpec& spec,
        NLS::Maths::Vector2* outContentOffset = nullptr,
        NLS::Maths::Vector2* outExtent = nullptr);

    /**
     * @brief Routes vertical wheel travel for a panel that owns a virtual viewport.
     * @param viewport Element receiving scroll events.
     * @param range Current content and viewport extents.
     * @param offset Panel-owned position that must outlive the element.
     * @param step Logical units per wheel unit.
     * @param changed Updates the panel after the position changes.
     */
    NLS_UI_API void BindVerticalScroll(UIElement& viewport, UIScrollRange range, float& offset, float step,
                                       std::function<void(UIElement&)> changed);
}
