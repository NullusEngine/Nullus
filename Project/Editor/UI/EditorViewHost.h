#pragma once

#include <UI/Panels/DockArea.h>
#include <UI/Panels/DockWindow.h>
#include <UI/Panels/Panel.h>
#include <UI/Panels/PanelView.h>
#include <UI/Panels/SplitView.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace NLS::Editor
{
class PanelsManager;
struct IconId;

// The Editor production host.
//
// M1 keeps a real view tree alive across frames: one DockWindow with a SplitView root for the
// main window and one small DockWindow for each detached canvas panel. Panels sharing a tab group
// stay in the same DockArea; the workspace is a SplitView subtree, so selection and scroll are no
// longer rebuilt from text every frame.
class EditorViewHost final
{
public:
    EditorViewHost() = default;
    ~EditorViewHost();

    EditorViewHost(const EditorViewHost&) = delete;
    EditorViewHost& operator=(const EditorViewHost&) = delete;

    void Sync(PanelsManager& panels, Maths::Vector2 surface,
              uint64_t frameId, const std::function<void(UI::UICursor)>& cursorChanged = {});
    bool BuildFrame(UI::UIDrawSnapshot& snapshot, uint64_t frameId = 0u);
    bool Dispatch(const UI::UIInputEvent& input);
    // Pointer/scroll input that arrived on a native DockArea child window. `input.position` is in
    // host logical coordinates. Non-pointer events fall back to the focused panel path.
    bool DispatchNativeDockArea(UI::DockArea& area, const UI::UIInputEvent& input);
    /**
     * @brief Whether the last key event dispatched here was acted on by a control.
     * @return True only when a control consumed the key; false when it merely reached a panel.
     * @note Dispatch reports delivery. A host that must not also run its own shortcut for a key
     * a focused control already handled has to ask this instead of trusting the return value.
     */
    [[nodiscard]] bool WasLastKeyConsumed() const { return m_lastKeyConsumed; }
    // Makes the area's selected pane the editor's focused panel (child-window focus gain).
    void FocusNativeDockArea(UI::DockArea& area);
    /**
     * @brief Refresh the hovered pane and optionally resolve the final pointer shape.
     * @param position Pointer position in host points.
     * @param updateCursor Set only after the current input batch has been dispatched.
     */
    void UpdatePointerHover(Maths::Vector2 position, bool updateCursor = true);
    void CancelInput(bool cancelDrags = true);
    void SetDPI(float pixelsPerPoint);
    /**
     * @brief Supplies themed atlas icons for the dock title bar.
     * @param resolver Resolves a semantic icon at the current display scale.
     */
    void SetTabIconResolver(std::function<UI::IconButtonSpec(IconId)> resolver) { m_tabIconResolver = std::move(resolver); }
    void Clear();

    /**
     * @brief Checks whether a dock gesture or a panel owns this pointer.
     * @param pointerId Pointer being routed.
     * @return True when all intermediate motion samples must be delivered.
     */
    [[nodiscard]] bool HasActivePointerInteraction(uint32_t pointerId) const;
    [[nodiscard]] bool IsDraggingTab() const;
    [[nodiscard]] bool IsTabDragActive() const;
    [[nodiscard]] bool IsSplitterDragging() const;
    [[nodiscard]] std::string GetDraggedPaneTitle() const;
    [[nodiscard]] UI::Panel* GetDraggedPanel() const;
    void CancelTabDrag();
    [[nodiscard]] bool GetDragWindowState(NLS::Maths::Vector2& dragPoint, bool& hasTarget,
                                          NLS::Maths::Rect& targetRect, bool& tabSlot, NLS::Maths::Vector2& paneSize) const;
    // The workspace subtree. It exposes the tab and docking helpers the editor previously asked a
    // flat DockArea for.
    [[nodiscard]] UI::SplitView* GetWorkspaceDock() const { return m_workspace; }
    [[nodiscard]] UI::DockWindow* GetMainWindow() const { return m_mainWindow.get(); }
    [[nodiscard]] std::string DebugDockSummary() const;
    /**
     * @brief Resolves the visible panel under a drag, excluding the tab strip.
     * @param point Pointer in main client coordinates.
     * @param local Receives the content-local position on a hit.
     * @return The selected panel in the frontmost window, or null.
     */
    [[nodiscard]] UI::Panel* FindPanelContentAt(Maths::Vector2 point, Maths::Vector2& local) const;
    [[nodiscard]] UI::DockArea* FindDockContaining(const std::string& paneTitle) const;

    // Enables per-DockArea native child surfaces. When enabled, the workspace leaves are marked as
    // native surfaces so the parent SplitView leaves them unpainted and input-free; the editor's
    // NativeDockAreaHost owns their windows and swapchains.
    void SetNativeDockAreasEnabled(bool enabled) { m_nativeDockAreasEnabled = enabled; }
    [[nodiscard]] bool AreNativeDockAreasEnabled() const { return m_nativeDockAreasEnabled; }

    using FloatToNativeWindowHandler = std::function<bool(UI::Panel& panel, Maths::Vector2 localPoint, Maths::Vector2 size)>;
    void SetFloatToNativeWindowHandler(FloatToNativeWindowHandler handler);
    void SetNativeWindowPanelPredicate(std::function<bool(const UI::Panel&)> predicate);

    // A production editor renders its floating dock windows in real OS windows. Without a presenter
    // the host paints them into the main snapshot itself, which is what headless tests use.
    using FloatingWindowPresenter = std::function<void(UI::DockWindow& window, const std::string& title)>;
    using FloatingWindowCloser = std::function<void(const std::string& identity)>;
    void SetFloatingWindowPresenter(FloatingWindowPresenter presenter, FloatingWindowCloser closer);
    /** @brief Tests a floating dock against the current pointer operation. */
    using FloatingWindowFilter = std::function<bool(const UI::DockWindow&)>;
    /** @brief Selects the frontmost visible dock accepted by the host. */
    using FloatingWindowPicker = std::function<UI::DockWindow*(const FloatingWindowFilter&)>;

    /**
     * @brief Resolves eligible floating docks in native stacking order.
     * @param picker Returns the frontmost matching window, or null when none match.
     */
    void SetFloatingWindowPicker(FloatingWindowPicker picker)
    {
        m_floatingWindowPicker = std::move(picker);
    }
    [[nodiscard]] bool HasNativeFloatingWindows() const { return static_cast<bool>(m_floatingWindowPresenter); }

    // Caption buttons on a floating window: the host forwards minimize,
    // maximize/restore and close to the native window presenter.
    using FloatingWindowControlHandler = std::function<void(UI::DockWindow& window, UI::DockArea::WindowControl control)>;
    void SetFloatingWindowControlHandler(FloatingWindowControlHandler handler)
    {
        m_floatingWindowControl = std::move(handler);
    }

    // A panel owned by a popup window is excluded from normal dock/floating reconciliation; the
    // popup host renders it directly.
    using PanelPredicate = std::function<bool(const UI::Panel&)>;
    void SetExcludedPanelPredicate(PanelPredicate predicate) { m_excludedPanel = std::move(predicate); }

    // The OS window reports its client rect in main-window-local coordinates, so drag targets and
    // persistence see the real position of a moved or resized floating window.
    void SetNativeFloatingRect(const std::string& identity, Maths::Rect rect);
    // Input arrives in a native window's client coordinates. The host adds the dock rect origin before
    // routing it through the dock tree, then processes the requests the same way it does for main.
    bool DispatchNativeFloating(UI::DockWindow& window, const UI::UIInputEvent& localInput);
    // The OS close button closes the window and the panels it holds.
    bool CloseNativeFloating(const std::string& identity);

    // DockArea.DragUpdated/DragPerform for an external payload: the area under the pointer
    // selects the hovered tab after 0.25 s, every other area clears its pending selection.
    void UpdateExternalAssetTabHover(Maths::Vector2 point, bool dragging);

    // OS file drop: a release over a tab selects that tab, matching the dock drag-over of an
    // external object. Returns true when a tab claimed the drop; the asset import path still runs
    // independently for the files themselves.
    bool HandleExternalFileDrop(const std::vector<std::string>& paths, Maths::Vector2 point);

    bool DockPanelIntoWorkspace(UI::Panel& panel, Maths::Vector2 localPoint);

private:
    struct PanelPlacement
    {
        UI::Panel* panel = nullptr;
        std::string tabWith;
        UI::EPanelDock dock = UI::EPanelDock::Center;
    };

    // The drag source, placeholder and current DropInfo live in shared static state so
    // every window can answer DragOver. The host owns that state here.
    struct DragSession
    {
        bool active = false;
        bool dragging = false;
        UI::DockArea* sourceArea = nullptr;
        UI::DockWindow* sourceWindow = nullptr;
        UI::GUIView* view = nullptr;
        UI::DockWindow* targetWindow = nullptr;
        UI::DockArea* targetArea = nullptr;
        UI::SplitView* targetRoot = nullptr;
        UI::DockDropZone zone = UI::DockDropZone::None;
        bool rootWindow = false;
        bool tabSlot = false;
        std::size_t tabInsertIndex = static_cast<std::size_t>(-1);
        NLS::Maths::Rect targetRect{};
        NLS::Maths::Vector2 point{};
    };

    std::unique_ptr<UI::PanelView> CreatePanelView(UI::Panel& panel);
    void EnsureMainWindow();
    void ReconcileFixedAreas(const std::vector<PanelPlacement>& top,
                             const std::vector<PanelPlacement>& bottom);
    void ReconcileWorkspace(const std::vector<PanelPlacement>& workspace,
                            std::vector<PanelPlacement>& floating,
                            bool rebuildLayout);
    void ReconcileFloatingWindows(const std::vector<PanelPlacement>& floating,
                                  bool applySavedRects);
    void UpdateFloatingPanelRects(UI::DockWindow& window);
    void ApplyAreaMetrics(UI::DockArea& area) const;
    void AttachTabMenu(UI::DockArea& area, UI::DockWindow* window);
    void UpdateTabExtraButtons(UI::DockArea& area);
    UI::GUIView& EnsurePaneView(UI::Panel& panel);
    void DetachPaneEverywhere(UI::GUIView& view);
    void RemovePaneView(const std::string& identity);
    /**
     * @brief Detaches a pane and notifies its panel after close approval.
     * @param identity Registry identity of the panel to close.
     */
    void ClosePane(const std::string& identity);
    void ErasePaneViewsNotIn(const std::unordered_set<std::string>& keep);
    void PruneEmptyWorkspaceAreas();
    UI::DockArea* EnsureDefaultWorkspaceArea();
    /**
     * @brief Places panels absent from the active dock tree after restoring existing tabs.
     * @param workspace Open workspace panels with their preferred tab anchors.
     * @param floating Receives unplaced panels that should open as floating windows.
     */
    void PlaceMissingPanes(const std::vector<PanelPlacement>& workspace, std::vector<PanelPlacement>& floating);
    void UpdateMainPanelRects();
    bool HandleExternalDrop(UI::DockArea& source, const UI::DockArea::ExternalDropRequest& request);
    void FloatDraggedPane(UI::GUIView& view, Maths::Vector2 point);
    void FlushHostRequests();

    bool DispatchWindowInput(UI::DockWindow& window, const UI::UIInputEvent& input);
    /**
     * @brief Locates the window which started a dock gesture across native surfaces.
     * @return The source window while a tab or splitter is held, otherwise null.
     */
    [[nodiscard]] UI::DockWindow* FindDragWindow() const;
    /**
     * @brief Finds the dock window holding a panel press or capture.
     * @param pointerId Pointer being routed.
     * @return The interaction owner, or null for a free pointer.
     */
    [[nodiscard]] UI::DockWindow* FindPointerInteractionWindow(uint32_t pointerId) const;
    bool BeginDragSession();
    bool UpdateDragSession(const UI::UIInputEvent& input);
    void ComputeDragTarget(Maths::Vector2 point);
    void ClearDragPreview();
    void EndDragSession(bool cancelSource);
    void PruneSourceArea(UI::DockArea& area);
    [[nodiscard]] UI::DockWindow* FindWindowAt(Maths::Vector2 point, bool includeDockEdges) const;
    [[nodiscard]] UI::DockWindow* FindWindowForArea(const UI::DockArea& area) const;
    [[nodiscard]] UI::SplitView* DragRootForWindow(const UI::DockWindow& window) const;
    [[nodiscard]] bool IsWorkspaceArea(const UI::DockArea& area) const;
    // isTopRightPane: only that pane draws the floating window's caption buttons.
    [[nodiscard]] bool IsTopRightArea(const UI::DockArea& area) const;
    void SetPanelDockForZone(UI::Panel& panel, UI::DockDropZone zone);

    std::unique_ptr<UI::DockWindow> m_mainWindow;
    UI::SplitView* m_workspace = nullptr;
    std::vector<std::unique_ptr<UI::DockWindow>> m_floatingDocks;
    std::unordered_map<std::string, std::unique_ptr<UI::GUIView>> m_paneViews;
    uint64_t m_appliedWorkspaceLayoutRevision = 0u;
    bool m_mainWindowBuilt = false;
    bool m_nativeDockAreasEnabled = false;
    std::unordered_map<std::string, UI::EntityId> m_entities;
    Maths::Vector2 m_surface{};
    float m_dpi = 1.0f;
    uint32_t m_nextEntityIndex = 1u;
    std::function<void(UI::UICursor)> m_cursorChanged;
    bool m_panelCursorActive = false;
    std::function<UI::IconButtonSpec(IconId)> m_tabIconResolver;
    FloatToNativeWindowHandler m_floatToNativeWindow;
    std::function<bool(const UI::Panel&)> m_nativeWindowPanel;
    PanelsManager* m_panels = nullptr;
    DragSession m_dragSession;
    UI::DockArea* m_dragPreviewArea = nullptr;
    FloatingWindowPresenter m_floatingWindowPresenter;
    FloatingWindowCloser m_floatingWindowCloser;
    FloatingWindowPicker m_floatingWindowPicker;
    FloatingWindowControlHandler m_floatingWindowControl;
    PanelPredicate m_excludedPanel;
    bool m_lastKeyConsumed = false;
};
} // namespace NLS::Editor
