#pragma once

#include "UI/Panels/DockTypes.h"
#include "UI/Panels/DockView.h"
#include "UI/Panels/GUIView.h"
#include "UI/Controls/GenericMenu.h"
#include "UI/Controls/PanelTreeBuilders.h"

#include <Math/Rect.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NLS::UI
{
class Panel;

// One tabbed dock group.
//
// This is the M1 counterpart of DockArea: it owns the tabs of exactly one leaf and paints
// only its selected pane. Layout is owned by SplitView and the window root, which is the part the
// previous single-object DockArea conflated.
class NLS_UI_API DockArea final : public DockView
{
public:
    explicit DockArea(std::string identity);
    ~DockArea() override = default;

    DockArea(const DockArea&) = delete;
    DockArea& operator=(const DockArea&) = delete;

    [[nodiscard]] bool IsDockArea() const override { return true; }
    [[nodiscard]] const std::string& GetIdentity() const { return m_identity; }

    // A pane's rectangle is the area's content rectangle, so a GUIView that translates a global
    // point by its own rect still lands in the right place after a split moved the leaf.
    void SetRect(const NLS::Maths::Rect& rect) override;

    // A standalone area owns the panes added this way. A host that keeps panes in its own store
    // uses the reference overload and removes them with DetachPane before destroying the view.
    GUIView& AddPane(std::unique_ptr<GUIView> pane);
    void AddPane(GUIView& pane);
    // Removes a pane from this area without destroying it. Used when a host moves a pane between
    // leaves or windows.
    bool DetachPane(GUIView& view);
    // Removes and returns a pane this area owns. A borrowed pane returns null; callers use
    // DetachPane for those.
    [[nodiscard]] std::unique_ptr<GUIView> TakePane(GUIView& view);

    [[nodiscard]] std::size_t GetPaneCount() const { return m_panes.size(); }
    [[nodiscard]] GUIView* GetPane(std::size_t index) const;
    [[nodiscard]] std::size_t IndexOfPane(const GUIView& view) const;
    [[nodiscard]] bool ContainsPane(const GUIView& view) const;

    bool Select(std::size_t index);
    [[nodiscard]] std::size_t GetSelectedIndex() const { return m_selected; }
    [[nodiscard]] GUIView* GetSelected() const;
    // EnsureNewlyAddedTabIsVisible: scroll the strip so the given tab is inside the visible
    // tab area. Called on selection and after an insert.
    void EnsureTabVisible(std::size_t index);
    // CanMaximize hook: a panel that cannot maximize is offered a disabled Maximize row.
    void SetPaneCanMaximizeProvider(std::function<bool(const GUIView&)> provider)
    {
        m_paneCanMaximize = std::move(provider);
    }
    // Returns the selected pane when the point is inside this area, otherwise null. The split tree
    // chooses the area first, so this no longer searches a nested tree.
    [[nodiscard]] GUIView* GetSelectedAt(NLS::Maths::Vector2 point) const;
    [[nodiscard]] bool HasActivePointerInteraction(uint32_t pointerId) const;

    bool BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, uint64_t frameId = 0u) override;
    // Kept as an alias for callers that still name the composite operation; a leaf now paints only
    // its own strip and selected pane.
    bool BuildComposite(NLS::UI::UIDrawSnapshot& snapshot, uint64_t frameId = 0u);
    bool BuildTabStrip(NLS::UI::UIDrawSnapshot& snapshot) const;

    bool Dispatch(const UIInputEvent& input) override;
    void SetDPI(float pixelsPerPoint) override;

    // --- tab strip --------------------------------------------------------------------------
    void SetTabStripVisible(bool visible);
    [[nodiscard]] bool IsTabStripVisible() const { return m_tabStripVisible; }
    // The trailing "⋮" opens the same tab context menu as a right click on the selected tab.
    void SetShowWindowMenuButton(bool show) { m_showWindowMenuButton = show; }
    [[nodiscard]] bool IsWindowMenuButtonVisible() const { return m_showWindowMenuButton; }
    void SetTabHeight(float height);
    void SetTabFontSize(uint16_t pixelSize);
    [[nodiscard]] float GetTabHeight() const { return m_tabHeight; }
    [[nodiscard]] NLS::Maths::Rect GetTabRect(std::size_t index) const;
    [[nodiscard]] std::size_t HitTestTab(NLS::Maths::Vector2 point) const;
    bool SelectAt(NLS::Maths::Vector2 point);
    [[nodiscard]] float GetTabScrollOffset() const { return m_tabScrollOffset; }

    // Host-provided buttons at the right of the tab strip, left of the window menu button. 's
    // lock / data-mode / window-action buttons occupy this slot; a host supplies whatever its panel
    // model has, and the dock reserves the width so tabs never draw underneath them.
    struct TabExtraButton
    {
        // Stable key for change detection: the host may rebuild the same buttons every frame, and
        // the dock must not clear its tab text cache when nothing changed.
        std::string id;
        std::string glyph;
        std::string tooltip;
        bool active = false;
        std::function<void()> onClick;
        // WindowAction.width: buttons reserve their own width instead of a fixed slot.
        float width = 16.0f;
        IconButtonSpec icon;
    };
    void SetTabExtraButtons(std::vector<TabExtraButton> buttons);
    [[nodiscard]] std::size_t GetTabExtraButtonCount() const { return m_tabExtraButtons.size(); }
    [[nodiscard]] NLS::Maths::Rect GetTabExtraButtonRect(std::size_t index) const;

    // When this strip doubles as a borderless window's title bar, the host needs the rects that
    // must keep receiving client input (tabs, scroll arrows, extra buttons, the window-menu button).
    // Whatever is left of the strip becomes a window drag handle. Rects are in dock coordinates.
    void CollectTitleBarInteractiveRects(std::vector<NLS::Maths::Rect>& out) const;

    // ContainerWindow caption buttons, drawn at the far right of a floating window's strip.
    enum class WindowControl : uint8_t
    {
        Minimize = 0,
        Maximize = 1,
        Close = 2
    };
    void SetWindowControlsVisible(bool visible)
    {
        if (m_showWindowControls == visible)
            return;
        m_showWindowControls = visible;
        NormalizeTabScrollOffset();
    }
    [[nodiscard]] bool AreWindowControlsVisible() const { return m_showWindowControls; }
    void SetWindowControlHandler(std::function<void(WindowControl)> handler)
    {
        m_windowControlHandler = std::move(handler);
    }
    [[nodiscard]] NLS::Maths::Rect GetWindowControlRect(WindowControl control) const;

    // OpenTabDelayed: while an external drag hovers a tab, that tab is selected after
    // 0.25 s. The dock owns the timing; the drag source calls this once per move.
    void UpdateExternalTabHover(NLS::Maths::Vector2 point, bool dragging);
    void ClearExternalTabHover();
    [[nodiscard]] std::size_t GetPendingExternalTab() const { return m_pendingExternalTab; }

    // --- tab drag ---------------------------------------------------------------------------
    // AllowTabAction: a main-window tab cannot be dragged when only one pane exists in
    // the whole main window. Floating and standalone areas always allow tab actions.
    void SetTabActionAllowed(std::function<bool()> predicate) { m_tabActionAllowed = std::move(predicate); }
    [[nodiscard]] bool IsTabActionAllowed() const { return m_tabActionAllowed ? m_tabActionAllowed() : true; }
    // A panel can forbid closing itself. The host supplies this from Panel::IsClosable.
    void SetPaneClosableProvider(std::function<bool(const GUIView&)> provider)
    {
        m_paneClosable = std::move(provider);
    }
    [[nodiscard]] bool IsPaneClosable(const GUIView& view) const
    {
        return m_paneClosable ? m_paneClosable(view) : true;
    }
    //  invokes OnTabDetached when a drag removes and re-adds a tab, including a reorder inside
    // one area. The host forwards this to Panel::OnTabDetached.
    void SetTabDetachedHandler(std::function<void(GUIView&)> handler)
    {
        m_tabDetachedHandler = std::move(handler);
    }
    // OnAddedAsTab / OnBeforeRemovedAsTab, forwarded to the panel on insert and removal.
    void SetTabAddedHandler(std::function<void(GUIView&)> handler)
    {
        m_tabAddedHandler = std::move(handler);
    }
    void SetTabRemovedHandler(std::function<void(GUIView&)> handler)
    {
        m_tabRemovedHandler = std::move(handler);
    }
    // Called once when a tab drag actually starts.
    void SetTabDraggingHandler(std::function<void(GUIView&)> handler)
    {
        m_tabDraggingHandler = std::move(handler);
    }
    bool BeginTabDrag(NLS::Maths::Vector2 point);
    bool UpdateTabDrag(NLS::Maths::Vector2 point);
    bool EndTabDrag(NLS::Maths::Vector2 point);
    [[nodiscard]] bool IsDraggingTab() const { return m_draggingTab; }
    [[nodiscard]] bool IsTabDragActive() const { return m_tabDragArmed || m_draggingTab; }
    /**
     * @brief Checks whether a pointer event belongs to the ongoing tab drag.
     * @param input Event in dock coordinates.
     * @return True for the initiating pointer's double click before dragging, moves, primary release or cancellation.
     */
    [[nodiscard]] bool OwnsTabDragEvent(const UIInputEvent& input) const;
    void CancelTabDrag();
    [[nodiscard]] GUIView* GetDragView() const { return m_dragView; }
    [[nodiscard]] bool GetDragFeedbackRect(NLS::Maths::Rect& out) const;
    [[nodiscard]] bool IsDragFeedbackTab() const { return m_dragTabPreviewSlot; }
    [[nodiscard]] NLS::Maths::Vector2 GetDragPoint() const { return m_dragPoint; }
    [[nodiscard]] std::size_t GetDragSource() const { return m_dragSource; }
    [[nodiscard]] std::size_t GetDragTarget() const { return m_dragTarget; }
    [[nodiscard]] DockDropZone GetDragPreviewZone() const { return m_previewZone; }
    [[nodiscard]] NLS::Maths::Rect GetDragPreviewRect() const { return m_previewRect; }
    [[nodiscard]] bool HasDragPreviewTab() const { return m_hasPreviewTab; }
    bool MovePane(std::size_t from, std::size_t to);

    // --- tab context menu -------------------------------------------------------------------
    /**
     * @brief Connects the dock menu to its host.
     * @param addTabProvider Lists panels available for insertion.
     * @param addTabHandler Opens a panel in this group.
     * @param extendMenu Appends host commands for the tab under the pointer.
     */
    void SetTabMenuHost(std::function<std::vector<std::string>()> addTabProvider,
                        std::function<void(const std::string&)> addTabHandler,
                        std::function<void(Panel&, GenericMenu&)> extendMenu = {});
    [[nodiscard]] bool IsTabMenuOpen() const { return m_tabMenu.IsOpen(); }
    [[nodiscard]] std::vector<std::string> GetTabMenuLabels() const;
    [[nodiscard]] NLS::Maths::Rect GetTabMenuRect() const;
    [[nodiscard]] std::vector<NLS::Maths::Rect> GetTabMenuItemRects() const;
    [[nodiscard]] std::vector<NLS::Maths::Rect> GetTabMenuSubmenuItemRects() const;
    [[nodiscard]] bool IsTabMenuItemEnabled(std::size_t index) const;
    [[nodiscard]] bool IsTabMenuItemChecked(std::size_t index) const;
    [[nodiscard]] std::string GetTabTooltip(std::size_t index) const;
    [[nodiscard]] bool ConsumeCloseRequest(GUIView*& view);

    // --- maximize ---------------------------------------------------------------------------
    void ToggleMaximize(GUIView& view);
    [[nodiscard]] bool IsMaximized() const;
    [[nodiscard]] GUIView* GetMaximizedView() const;
    [[nodiscard]] bool ConsumeMaximizeChange();

    // --- host requests ----------------------------------------------------------------------
    struct ExternalDropRequest
    {
        GUIView* view = nullptr;
        NLS::Maths::Vector2 point{};
    };
    [[nodiscard]] bool ConsumeExternalDrop(ExternalDropRequest& out);

    // Docking a pane relative to this leaf. A split requires a DockWindow; a standalone area
    // cannot invent one, so these return false there.
    bool DockPane(GUIView& view, DockDropZone zone);
    bool DockPane(GUIView& view, DockDropZone zone, GUIView* target);
    GUIView& AddPaneOwned(std::unique_ptr<GUIView> pane, DockDropZone zone, GUIView* target = nullptr);

    [[nodiscard]] DockDropZone HitTestDropZone(NLS::Maths::Vector2 point) const;
    // Pane-body edge zones exclude the tab strip, matching SplitView rather than the legacy whole
    // dock rect that HitTestDropZone uses.
    [[nodiscard]] DockDropZone HitTestPaneDropZone(NLS::Maths::Vector2 point) const;
    [[nodiscard]] NLS::Maths::Rect GetPaneDropPreviewRect(DockDropZone zone) const;
    [[nodiscard]] NLS::Maths::Rect GetDropPreviewRect(DockDropZone zone) const;
    // Cross-area tab insertion: the index is into m_panes and the slot is the tab rectangle before
    // the -width*0.25 drag offset.
    [[nodiscard]] bool GetTabInsertionAt(NLS::Maths::Vector2 point, std::size_t& index,
                                         NLS::Maths::Rect& slotRect) const;
    [[nodiscard]] float GetDragTabWidth() const;
    bool InsertPane(GUIView& view, std::size_t index);
    // Preview owned by a host-level drag controller when the dragged tab is not a tab of this area.
    void ShowExternalDropPreview(DockDropZone zone, NLS::Maths::Rect rect, bool tabSlot,
                                 std::size_t tabInsertIndex, float tabWidth);
    void ClearExternalDropPreview();
    [[nodiscard]] bool HasExternalDropPreview() const { return m_externalDropPreview; }
    // Clears only the in-area preview fields while leaving the armed/dragging identity intact.
    void ClearTransientDragPreview();
    // The host-level drag window renders the ghost; the source strip must not also paint one.
    void SetSuppressDragGhost(bool suppress) { m_suppressDragGhost = suppress; }

private:
    [[nodiscard]] GUIView* FindPointerInteractionPane(uint32_t pointerId) const;
    void UpdatePaneRects();
    void UpdatePaneSizeConstraints(const GUIView& pane);
    struct TabStripLayout
    {
        std::vector<NLS::Maths::Rect> tabs;
        // m_panes index for each drawn tab: the dragged tab is skipped while it is lifted.
        std::vector<std::size_t> viewIndices;
        bool hasPlaceholder = false;
        NLS::Maths::Rect placeholder{};
        NLS::Maths::Rect previousArrow{};
        NLS::Maths::Rect nextArrow{};
        NLS::Maths::Rect menuButton{};
        bool overflow = false;
        float visibleWidth = 0.0f;
        float maxScrollOffset = 0.0f;
    };
    [[nodiscard]] TabStripLayout ComputeTabStrip(bool includePreview = true) const;
    [[nodiscard]] float TabContentWidth() const;
    [[nodiscard]] float TabWidth(std::size_t index) const;
    [[nodiscard]] float ExtraButtonsWidth() const;

    bool HandleTabScrollerClick(NLS::Maths::Vector2 point);
    bool HandleTabScrollerPress(NLS::Maths::Vector2 point);
    bool HandleTabExtraButtonPress(NLS::Maths::Vector2 point);
    bool HandleWindowControlPress(NLS::Maths::Vector2 point);
    void AdvanceHeldTabScroll();
    void NormalizeTabScrollOffset();
    void DrawTabStripChrome(NLS::UI::UIDrawSnapshot& snapshot, std::vector<NLS::UI::UIDrawTextRun>& textRuns) const;
    [[nodiscard]] std::string TabDisplayText(const GUIView& view, float availableWidth) const;
    [[nodiscard]] bool OpenWindowMenuAt(NLS::Maths::Vector2 point);
    bool BuildPaneFrame(GUIView& view, const NLS::Maths::Rect& contentRect,
                        NLS::UI::UIDrawSnapshot& snapshot, uint64_t frameId);
    bool BuildMaximizedFrame(GUIView& view, NLS::UI::UIDrawSnapshot& snapshot, uint64_t frameId);
    void DrawDragFeedback(NLS::UI::UIDrawSnapshot& snapshot) const;
    void ResetDragState();

    void DrawTabMenu(NLS::UI::UIDrawSnapshot& snapshot) const;
    bool OpenTabMenuAt(NLS::Maths::Vector2 point);
    void OpenTabMenuForPane(std::size_t pane, NLS::Maths::Vector2 point);

    std::string m_identity;
    // Owned panes are used only while the area is standalone; a host borrows them instead.
    std::vector<std::unique_ptr<GUIView>> m_ownedPanes;
    std::vector<GUIView*> m_panes;
    std::size_t m_selected = 0u;
    // m_LastSelected: the tab that was selected before the current one, restored when the
    // current tab closes.
    std::size_t m_lastSelected = 0u;
    bool m_tabStripVisible = false;
    float m_tabHeight = 22.0f;
    uint16_t m_tabFontSize = 12u;
    float m_tabScrollOffset = 0.0f;
    float m_holdScrollDirection = 0.0f;
    std::chrono::steady_clock::time_point m_holdScrollTimestamp{};
    bool m_showWindowMenuButton = true;
    bool m_showWindowControls = false;
    std::function<void(WindowControl)> m_windowControlHandler;
    mutable std::unordered_map<std::string, std::string> m_tabTextCache;
    bool m_tabDragArmed = false;
    uint32_t m_dragPointerId = 0u;
    bool m_draggingTab = false;
    std::size_t m_dragSource = static_cast<std::size_t>(-1);
    std::size_t m_dragTarget = static_cast<std::size_t>(-1);
    NLS::Maths::Vector2 m_dragStart{};
    NLS::Maths::Vector2 m_dragPoint{};
    GUIView* m_dragView = nullptr;
    bool m_externalDropPreview = false;
    bool m_suppressDragGhost = false;
    float m_externalDragTabWidth = 0.0f;
    DockDropZone m_previewZone = DockDropZone::None;
    NLS::Maths::Rect m_previewRect{};
    NLS::Maths::Rect m_previewTabRect{};
    bool m_hasPreviewTab = false;
    bool m_dragTabPreviewSlot = false;
    std::size_t m_previewTabIndex = static_cast<std::size_t>(-1);
    std::size_t m_hoverTab = static_cast<std::size_t>(-1);
    bool m_hasExternalDrop = false;
    ExternalDropRequest m_externalDrop{};
    GenericMenu m_tabMenu;
    std::size_t m_tabMenuPane = static_cast<std::size_t>(-1);
    std::function<std::vector<std::string>()> m_addTabProvider;
    std::function<void(const std::string&)> m_addTabHandler;
    std::function<void(Panel&, GenericMenu&)> m_extendTabMenu;
    std::function<bool()> m_tabActionAllowed;
    std::function<bool(const GUIView&)> m_paneClosable;
    std::function<bool(const GUIView&)> m_paneCanMaximize;
    std::function<void(GUIView&)> m_tabDetachedHandler;
    std::function<void(GUIView&)> m_tabAddedHandler;
    std::function<void(GUIView&)> m_tabRemovedHandler;
    std::function<void(GUIView&)> m_tabDraggingHandler;
    std::vector<TabExtraButton> m_tabExtraButtons;
    std::size_t m_pendingExternalTab = static_cast<std::size_t>(-1);
    std::chrono::steady_clock::time_point m_pendingExternalTabSince{};
    // Local maximize keeps standalone DockArea tests useful; a window-hosted area delegates to
    // DockWindow so the maximized pane covers the whole window.
    GUIView* m_maximizedView = nullptr;
    bool m_maximizeChanged = false;
    GUIView* m_pendingClose = nullptr;
    NLS::Maths::Vector2 m_lastPointer{};
    std::size_t m_lastTabPressPane = static_cast<std::size_t>(-1);
    std::chrono::steady_clock::time_point m_lastTabPress{};
};
} // namespace NLS::UI
