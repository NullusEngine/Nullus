#include "UI/Controls/ScrollView.h"

#include "UI/Controls/ControlResult.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
    // How far one wheel "click" travels. The unit is the host's, and this is the factor that decides how much of it
    // a scroll uses -- a wheel that moved a whole page per click would blur past what the user wanted to see.
    constexpr double kWheelTravelFactor = 3.0;
}

ScrollView::ScrollView(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ScrollView, std::move(name), nodeGuid)
{
    SetAccessibilityRole(UIAccessibilityRole::List);
    AddClass("ui-scroll-view");
    SetInteractive(true);
    AddEventCallback(UIEventClass::GeometryChanged, [this](EventBase&)
    {
        if (!m_useLayoutExtent)
            return;
        const auto& rect = GetLayoutRect();
        m_viewExtent = { rect.width, rect.height };
        RefreshLimits();
        NotifyScrollChanged();
    });
}

void ScrollView::Synchronize(const ScrollViewOptions& options)
{
    SynchronizeInternal(options, false);
}

void ScrollView::SynchronizeToLayout(const ScrollViewOptions& options)
{
    SynchronizeInternal(options, true);
}

void ScrollView::SynchronizeInternal(const ScrollViewOptions& options, const bool useLayoutExtent)
{
    m_options = options;
    const auto& spec = m_options.region;

    m_useLayoutExtent = useLayoutExtent;
    if (useLayoutExtent)
    {
        // The flex size belongs to NSS. ScrollView contributes only its scroll behavior and clipping; the geometry
        // callback below picks up the actual viewport after Yoga has arranged the document.
        UILayoutParams layout = GetLayout();
        layout.mode = UILayoutMode::Scroll;
        layout.clipChildren = true;
        SetLayout(layout);
        const auto& rect = GetLayoutRect();
        m_viewExtent = { rect.width, rect.height };
    }
    else
    {
        // what the parent has left after this region's offset, and the axes that do not fill keep what they were given.
        // `{240, 0}` is a fixed sidebar at full height and `{0, 0}` is a child that owns the surface -- the zero names the
        // axis that fills, not a zero-sized region.
        NLS::Maths::Vector2 extent = spec.size;
        if (spec.fill == UIScrollFill::Horizontal || spec.fill == UIScrollFill::Both)
            extent.x = std::max(0.0f, spec.parentExtent.x - spec.offset.x);
        if (spec.fill == UIScrollFill::Vertical || spec.fill == UIScrollFill::Both)
            extent.y = std::max(0.0f, spec.parentExtent.y - spec.offset.y);

        // A region with no extent at all is not applied: a host that has not laid out its surface yet reports zero, and
        // setting a zero-sized scroll box would collapse the content it holds to nothing.
        if (extent.x <= 0.0f || extent.y <= 0.0f)
            return;

        m_viewExtent = extent;

        // Scroll, not Stack: the mode is what makes the region clip its children and apply its scroll offset to them.
        UILayoutParams layout;
        layout.mode = UILayoutMode::Scroll;
        layout.size = extent;
        layout.offsetMin = spec.offset;
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 0.0f, 0.0f };
        layout.clipChildren = true;
        SetLayout(layout);
    }
    {
        UIStyle style = GetStyle();
        // The border colour is the fill. The content inset is what leaves a visible rule around it, so no second
        // outline element is needed -- and one element is what keeps the rule and the region's bounds the same
        // rectangle.
        style.backgroundColor = spec.border ? spec.borderColor : spec.backgroundColor;
        SetStyle(style);
    }

    // Applying the style clears the interactive flag, since SetStyle replaces the whole style. A region is not
    // clickable: its rows are, and the wheel reaches it through the scroll container rule rather than through hit
    // testing an interactive flag.
    SetInteractive(false);

    // Where the content starts: the padding a caller asked for plus half the border inset, which is the rule's own
    // thickness. Half rather than the whole inset so a border and no border put the content at the same distance from
    // the outer edge.
    const NLS::Maths::Vector2 inset = spec.border ? spec.borderInset : NLS::Maths::Vector2 { 0.0f, 0.0f };
    m_contentOffset = { spec.padding.x + inset.x * 0.5f, spec.padding.y + inset.y * 0.5f };

    RefreshLimits();

    // Writing the clamped offset is what makes the region actually scrolled. Nothing else applied it, because the
    // element holds its own offset now rather than the host writing it after a separate build step.
    MarkLayoutDirty();
}

void ScrollView::SetScrollVertical(const bool enabled)
{
    if (m_options.region.scrollVertical == enabled)
        return;

    m_options.region.scrollVertical = enabled;
    // Only the limits depend on it: which axes a wheel moves is read in OnWheel. No relayout is needed, because the
    // region's own box does not change with the axis it accepts input on.
    RefreshLimits();
}

void ScrollView::SetContentExtent(const NLS::Maths::Vector2 extent)
{
    const NLS::Maths::Vector2 nextExtent{ (std::max)(0.0f, extent.x), (std::max)(0.0f, extent.y) };
    if (m_contentExtent.x == nextExtent.x && m_contentExtent.y == nextExtent.y)
        return;
    m_contentExtent = nextExtent;
    RefreshLimits();
    NotifyScrollChanged();
}

void ScrollView::SetScrollChangedCallback(std::function<void(NLS::Maths::Vector2)> callback)
{
    m_scrollChangedCallback = std::move(callback);
}

void ScrollView::NotifyScrollChanged()
{
    if (m_scrollChangedCallback)
        m_scrollChangedCallback(GetScrollOffset());
}

void ScrollView::SetOffset(NLS::Maths::Vector2 offset)
{
    // Clamped against the travel. Before the region has an extent the travel is unknown, and the offset is preserved
    // as given rather than zeroed -- a host that restores a saved scroll position before laying out its tree would
    // otherwise find it reset, and the user's position would be lost on every rebuild. Once the region exists the
    // clamp is real.
    if (m_viewExtent.x > 0.0f && m_viewExtent.y > 0.0f)
    {
        SetScrollOffset({
            (std::clamp)(offset.x, 0.0f, m_maxOffset.x),
            (std::clamp)(offset.y, 0.0f, m_maxOffset.y) });
        NotifyScrollChanged();
        return;
    }

    SetScrollOffset({ (std::max)(0.0f, offset.x), (std::max)(0.0f, offset.y) });
    NotifyScrollChanged();
}

void ScrollView::RefreshLimits()
{
    // The travel is what is left once the visible extent is subtracted, floored at zero: content smaller than its
    // region can be scrolled by nobody, and a negative travel would make SetOffset clamp against a bound above its
    // own lower bound.
    //
    // A view extent of zero means the region has not been applied yet. Treating that as "the region is zero-sized"
    // would compute a travel of the whole content and report that everything scrolls -- so an unknown extent is taken
    // as the content's own, which says the honest thing: nothing is known to overflow yet.
    const NLS::Maths::Vector2 viewExtent = m_viewExtent.x > 0.0f && m_viewExtent.y > 0.0f
        ? m_viewExtent
        : m_contentExtent;

    m_maxOffset = {
        (std::max)(0.0f, m_contentExtent.x - viewExtent.x),
        (std::max)(0.0f, m_contentExtent.y - viewExtent.y)
    };

    // A content that shrank has to pull the offset back. Otherwise the user is left looking at empty space below the
    // last row, with no way to scroll out of it because the region believes it is already at its maximum.
    //
    // Only when the region extent is known, though. Before the first application there is nothing to judge the offset
    // against, and clamping it to zero would discard a position the host restored from a saved layout.
    const bool viewKnown = m_viewExtent.x > 0.0f && m_viewExtent.y > 0.0f;
    if (viewKnown)
    {
        const auto current = GetScrollOffset();
        const NLS::Maths::Vector2 clampedOffset{
            (std::clamp)(current.x, 0.0f, m_maxOffset.x),
            (std::clamp)(current.y, 0.0f, m_maxOffset.y) };
        SetScrollOffset(clampedOffset);
        if (clampedOffset.x != current.x || clampedOffset.y != current.y)
            NotifyScrollChanged();
    }
}

bool ScrollView::HandleWheel(const double delta)
{
    return OnWheel(delta).changed;
}

ControlResult ScrollView::OnWheel(const double delta)
{
    ControlResult result{};

    // Vertical first, because that is what a wheel over a region almost always means. A region that scrolls only
    // horizontally takes the wheel on its own axis rather than swallowing it -- a horizontally scrolling strip that
    // ignored the wheel would look broken.
    const auto& region = m_options.region;
    const double travel = delta * kWheelTravelFactor;

    const auto current = GetScrollOffset();
    const NLS::Maths::Vector2 next = region.scrollVertical && CanScrollVertically()
        ? NLS::Maths::Vector2 { current.x, static_cast<float>(current.y + travel) }
        : (region.scrollHorizontal && CanScrollHorizontally()
            ? NLS::Maths::Vector2 { static_cast<float>(current.x + travel), current.y }
            : current);

    const NLS::Maths::Vector2 clamped {
        (std::clamp)(next.x, 0.0f, m_maxOffset.x),
        (std::clamp)(next.y, 0.0f, m_maxOffset.y)
    };

    // Report a change only when the offset actually moved. A wheel event at the end of the content must not make a
    // host publish a snapshot, or holding the wheel down would publish one per frame forever.
    if (clamped.x == current.x && clamped.y == current.y)
        return result;

    SetScrollOffset(clamped);
    NotifyScrollChanged();
    result.changed = true;
    result.active = true;
    return result;
}
} // namespace NLS::UI
