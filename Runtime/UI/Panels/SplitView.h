#pragma once

#include "UI/Panels/DockTypes.h"
#include "UI/Panels/DockView.h"
#include "UI/Panels/SplitterState.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
class DockArea;
class DockWindow;
class GUIView;

// Divides its rectangle between an ordered list of children.
//
// SplitView is n-ary and keeps a SplitterState of pixel sizes. M1 keeps the same tree
// shape and a weight per child; splitter drag and min/max constraints arrive with M2. A child
// with a fixed size keeps that many points on the split axis, which is what editor chrome uses.
class NLS_UI_API SplitView final : public DockView
{
public:
    explicit SplitView(DockSplitOrientation orientation = DockSplitOrientation::Horizontal);
    ~SplitView() override = default;

    SplitView(const SplitView&) = delete;
    SplitView& operator=(const SplitView&) = delete;

    [[nodiscard]] bool IsSplitView() const override { return true; }

    [[nodiscard]] DockSplitOrientation GetOrientation() const { return m_orientation; }
    void SetOrientation(DockSplitOrientation orientation);

    //  draws no explicit separator; the editor's current workspace does. Turning this off for
    // the window root keeps chrome boundaries from gaining a line they never had.
    void SetDrawSeparators(bool draw) { m_drawSeparators = draw; }
    [[nodiscard]] bool IsDrawingSeparators() const { return m_drawSeparators; }

    [[nodiscard]] std::size_t GetChildCount() const { return m_children.size(); }
    [[nodiscard]] DockView* GetChild(std::size_t index) const;
    [[nodiscard]] std::size_t IndexOfChild(const DockView& child) const;

    // Takes ownership. A zero weight is treated as "no preference"; Reflow distributes the space
    // equally when every resizable child has zero weight.
    DockView& AddChild(std::unique_ptr<DockView> child, std::size_t index = static_cast<std::size_t>(-1),
        float weight = 1.0f);
    [[nodiscard]] std::unique_ptr<DockView> RemoveChild(DockView& child);
    void ClearChildren();
    // Removes empty child SplitViews. A restored layout can carry leaves whose panels no longer
    // exist; the empty wrapper would otherwise keep taking space.
    void PruneEmpty();
    // Collapses single-child nested splits and merges a child with the same orientation. The
    // workspace root itself is not collapsed; a host may keep a stable wrapper object.
    void Cleanup();

    [[nodiscard]] float GetChildWeight(std::size_t index) const;
    /**
     * @brief Splits a child and divides its existing space between the two views.
     * @param target Child to split.
     * @param added New view to place beside the target.
     * @param orientation Axis of the new split.
     * @param before Whether the new view precedes the target.
     * @param share Fraction of the target's space assigned to the new view.
     */
    void SplitChild(DockView& target, std::unique_ptr<DockView> added,
                    DockSplitOrientation orientation, bool before, float share);

    void Reflow() override;
    void SetWindow(DockWindow* window) override;
    void SetDPI(float pixelsPerPoint) override;
    bool BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, uint64_t frameId) override;
    bool Dispatch(const UIInputEvent& input) override;

    // --- splitter drag -----------------------------------------------------------------------
    [[nodiscard]] bool BeginSplitterDrag(NLS::Maths::Vector2 point, uint32_t pointerId);
    bool UpdateSplitterDrag(NLS::Maths::Vector2 point);
    bool EndSplitterDrag();
    void CancelSplitterDrag();
    [[nodiscard]] bool IsSplitterDragging() const { return m_draggingSplitter; }
    [[nodiscard]] bool HasActiveSplitter(uint32_t pointerId) const;
    [[nodiscard]] SplitView* FindActiveSplitterView();
    // The split view whose splitter is under the point, following Dispatch order (ancestors
    // first), or null when the point is on no splitter. Only splits whose rect contains the
    // point are considered, matching how Dispatch routes moves.
    [[nodiscard]] SplitView* FindSplitterHoverOwner(NLS::Maths::Vector2 point);
    void UpdateSplitterCursor();
    // Restores the default window cursor when this split view no longer owns the hover/drag
    // cursor. Safe to call when this split view never claimed it.
    void ClearSplitterCursor();
    // Clears this split view and every descendant. A fast move can jump past an intermediate
    // split view without delivering a miss move to it, leaving its claim (and the resize
    // cursor) stuck until something clears the whole subtree.
    void ClearSplitterCursorRecursive();

    // --- tree queries -----------------------------------------------------------------------
    void CollectAreas(std::vector<DockArea*>& areas) const;
    [[nodiscard]] DockArea* GetFirstArea() const;
    [[nodiscard]] DockArea* FindAreaAt(NLS::Maths::Vector2 point) const;
    [[nodiscard]] DockArea* FindAreaContaining(const GUIView& view) const;
    [[nodiscard]] std::size_t GetPaneCount() const;
    [[nodiscard]] GUIView* GetPane(std::size_t index) const;
    [[nodiscard]] GUIView* GetSelectedAt(NLS::Maths::Vector2 point) const;

    // Workspace-level tab helpers. They make the split view usable where the editor previously
    // asked one flat DockArea; the actual tab state still lives in each leaf.
    [[nodiscard]] std::size_t HitTestTab(NLS::Maths::Vector2 point) const;
    [[nodiscard]] NLS::Maths::Rect GetTabRect(std::size_t index) const;
    [[nodiscard]] DockDropZone HitTestDropZone(NLS::Maths::Vector2 point) const;
    [[nodiscard]] NLS::Maths::Rect GetDropPreviewRect(DockDropZone zone) const;

    // --- docking ----------------------------------------------------------------------------
    bool DockPane(GUIView& view, DockDropZone zone);
    bool DockPane(GUIView& view, DockDropZone zone, GUIView* target);
    bool RemovePane(GUIView& view);
    // Root-window drops split the whole content area, not the leaf under the pointer. When the
    // orientation has to change the root object is kept and its former contents are wrapped in a
    // child SplitView, so a host pointer to the root stays valid.
    [[nodiscard]] DockDropZone HitTestRootDropZone(NLS::Maths::Vector2 point,
        NLS::Maths::Rect& previewRect) const;
    [[nodiscard]] DockArea* InsertRootDock(GUIView& view, DockDropZone zone, float thickness,
        std::string identity = "root-drop");

    // --- persistence ------------------------------------------------------------------------
    [[nodiscard]] std::string CaptureLayout() const;
    bool RestoreLayout(std::string_view text,
        const std::function<GUIView*(std::string_view)>& lookup, std::string* error = nullptr);

    // --- window-level state -----------------------------------------------------------------
    void ToggleMaximize(GUIView& view);
    [[nodiscard]] bool IsMaximized() const;
    [[nodiscard]] GUIView* GetMaximizedView() const;
    bool ConsumeMaximizeChange();

    // --- in-progress tab drag ---------------------------------------------------------------
    [[nodiscard]] DockArea* FindActiveTabDragArea() const;
    [[nodiscard]] DockArea* FindPointerInteractionArea(uint32_t pointerId) const;
    [[nodiscard]] bool IsTabDragActive() const;
    [[nodiscard]] bool IsDraggingTab() const;
    [[nodiscard]] DockDropZone GetDragPreviewZone() const;
    [[nodiscard]] NLS::Maths::Rect GetDragPreviewRect() const;
    void CancelTabDrag();

private:
    void SetChildrenFromRoot(std::unique_ptr<DockView> root);
    void RefreshSizeConstraints();
    void ApplySizes(const std::vector<float>& sizes);
    [[nodiscard]] std::vector<std::size_t> FlexibleIndices() const;
    [[nodiscard]] std::vector<float> FlexibleMinSizes() const;
    [[nodiscard]] std::vector<float> FlexibleMaxSizes() const;
    [[nodiscard]] std::vector<float> FlexibleRealSizes() const;
    void UpdateWeightsFromRealSizes();
    [[nodiscard]] std::size_t FindSplitterAt(NLS::Maths::Vector2 point) const;
    void TakeAllChildren(std::vector<std::unique_ptr<DockView>>& children,
        std::vector<float>& weights);

    DockSplitOrientation m_orientation = DockSplitOrientation::Horizontal;
    bool m_drawSeparators = true;
    std::vector<std::unique_ptr<DockView>> m_children;
    std::vector<float> m_weights;
    // Pixel sizes parallel to m_children; fixed children keep their fixed extent, flexible
    // children get the SplitterState's real sizes.
    std::vector<float> m_realSizes;
    std::vector<std::size_t> m_flexibleIndices;
    SplitterState m_splitter;
    bool m_draggingSplitter = false;
    bool m_cursorActive = false;
    std::size_t m_activeSplitterBoundary = static_cast<std::size_t>(-1);
    uint32_t m_splitterPointerId = 0u;
};
} // namespace NLS::UI
