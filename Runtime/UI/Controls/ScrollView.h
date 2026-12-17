#pragma once

#include "Reflection/Macros.h"

#include "UI/Core/UIElement.h"

// After UIElement.h, deliberately: that header includes its own generated header, which defines CURRENT_FILE_ID and
// leaves it defined. A GENERATED_BODY() reached before this include expands to UIElement's body instead of
// this class's, and the compiler reports it as an unknown override specifier at the constructor.
#include "Controls/ScrollView.generated.h"
#include "UI/Controls/ControlResult.h"
#include "UI/Layout/UIScrollRegion.h"

namespace NLS::UI
{
// What a scroll view is told to show, separate from what it is doing.
//
// The spec is the region builder's own -- a scroll view is a region plus the scroll state that goes with it, and a
// second options type describing the same boxes would be a second place to set them.
struct ScrollViewOptions
{
    UIScrollRegionSpec region{};
    // Virtualized lists may rebuild a different set of rows after a programmatic jump.
    bool syncOffsetOnReconcile = false;
};

// A scrolling container: the region it lays its content into, the offset it is scrolled to, and the extents that
// bound that offset.
//
// This was a helper object that BUILT an element and then kept the scroll state beside it. That split cost twice: the
// host had to hold the helper across frames and call it on every rebuild, and the element it produced could not
// answer "where is the scroll" -- the answer lived in the helper, which nothing walking the tree could reach.
//
// The element owns both now. The content extent is still reported by the caller, because only it knows how tall its
// rows are; the view answers what the offset may be and cannot measure content it did not build.
CLASS(NLS_UI_API ScrollView final, ElementType("ScrollView")) : public UIElement
{
public:
    // Metaparser registration; expands to nothing in a normal build.
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new ScrollView(std::move(name), nodeGuid);
    }

    explicit ScrollView(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

    // Takes the host's current spec and applies it to this element: the region's extent, its offset, its clipping and
    // its fill colour. The scroll position is deliberately preserved -- a host rebuilds its tree every frame, and a
    // view that took fresh options as truth about the position would jump back to the top on every rebuild.
    void Synchronize(const ScrollViewOptions& options);
    // Applies scroll behavior while retaining the size and flex rules authored on this element. The viewport is read
    // from its computed geometry after layout, so a NXML/NSS page remains responsible for the scroll region's bounds.
    void SynchronizeToLayout(const ScrollViewOptions& options);
    [[nodiscard]] const ScrollViewOptions& GetOptions() const { return m_options; }

    // How far the content extends. The caller reports it because only the caller knows how tall its rows are.
    void SetContentExtent(NLS::Maths::Vector2 extent);
    [[nodiscard]] NLS::Maths::Vector2 GetContentExtent() const { return m_contentExtent; }

    // How far the offset may travel: extent minus visible extent, floored at zero. Reported rather than inferred so a
    // caller drawing a scrollbar knows whether one is needed at all.
    [[nodiscard]] NLS::Maths::Vector2 GetMaxOffset() const { return m_maxOffset; }

    // Where the content starts inside this region, which is the padding plus the border rule. A caller positions its
    // rows from here rather than from the view's top-left.
    [[nodiscard]] NLS::Maths::Vector2 GetContentOffset() const { return m_contentOffset; }

    // The wheel moved over the region. `delta` is the wheel movement; positive scrolls down.
    [[nodiscard]] ControlResult OnWheel(double delta);
    bool HandleWheel(double delta) override;

    // The offset, clamped to what the content allows. GetScrollOffset is inherited and reads the same field.
    void SetOffset(NLS::Maths::Vector2 offset);

    // The offset moved, whether from a wheel, a bound Scroller or a host.
    // Scrollers use it to keep their thumb in step with the region.
    void SetScrollChangedCallback(std::function<void(NLS::Maths::Vector2)> callback);

    [[nodiscard]] bool CanScrollHorizontally() const { return m_maxOffset.x > 0.0f; }
    [[nodiscard]] bool CanScrollVertically() const { return m_maxOffset.y > 0.0f; }

    // Whether this region scrolls vertically, as a document sees it. The spec struct carries it; these reach the field
    // so the property can be bound without a mirrored copy.
    [[nodiscard]] bool GetScrollVertical() const { return m_options.region.scrollVertical; }
    void SetScrollVertical(bool enabled);


    // The visible extent the region resolved to, which is what the limits are measured against.
    [[nodiscard]] NLS::Maths::Vector2 GetViewExtent() const { return m_viewExtent; }
    [[nodiscard]] bool UsesLayoutExtent() const { return m_useLayoutExtent; }

private:
    void SynchronizeInternal(const ScrollViewOptions& options, bool useLayoutExtent);

    // Recomputes what the offset may be and clamps the current one into it. Called whenever either extent changes,
    // because content that shrank must pull the offset back rather than leave the user looking at empty space.
    void RefreshLimits();
    void NotifyScrollChanged();

    // The reflected view of the region spec, which the parser does not descend into. What a document owns here is
    // which axes scroll, not where the view happens to be scrolled to: an offset is a result of the user's gesture and
    // is restored separately, while the region's scrollability is configuration and belongs in the document.
    PROPERTY(DisplayName("Vertical"), Getter(GetScrollVertical), Setter(SetScrollVertical))
    ScrollViewOptions m_options{};

    NLS::Maths::Vector2 m_contentExtent { 0.0f, 0.0f };
    NLS::Maths::Vector2 m_maxOffset { 0.0f, 0.0f };
    NLS::Maths::Vector2 m_contentOffset { 0.0f, 0.0f };
    // The extent the region resolved to, remembered so the limits can be recomputed without reapplying the spec.
    NLS::Maths::Vector2 m_viewExtent { 0.0f, 0.0f };
    bool m_useLayoutExtent = false;
    std::function<void(NLS::Maths::Vector2)> m_scrollChangedCallback;
};
} // namespace NLS::UI
