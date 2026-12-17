#pragma once

#include "UI/Panels/DockTypes.h"
#include "UI/Panels/DockView.h"

#include <Math/Rect.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace NLS::UI
{
class DockArea;
class GUIView;

// ContainerWindow caption buttons on a floating dock header.
enum class DockWindowControl : uint8_t
{
    Minimize,
    Maximize,
    Close
};

// A container that owns one dock tree.
//
// This is the M1 counterpart of ContainerWindow: the main editor window owns a root tree
// with fixed chrome and the workspace split, and each detached canvas panel owns a small tree of
// its own. Native floating windows still present a Panel directly until M5.
class NLS_UI_API DockWindow final
{
public:
    explicit DockWindow(std::string identity, bool mainWindow = false);
    ~DockWindow() = default;

    DockWindow(const DockWindow&) = delete;
    DockWindow& operator=(const DockWindow&) = delete;

    [[nodiscard]] const std::string& GetIdentity() const { return m_identity; }
    [[nodiscard]] bool IsMainWindow() const { return m_mainWindow; }

    /**
     * @brief Reserve the floating window's 2px dock borders inside SetRect.
     * @param enabled True for a pane hosted in a native floating window with a title strip.
     */
    void SetFloatingBorder(bool enabled) { m_floatingBorder = enabled; }

    void SetRoot(std::unique_ptr<DockView> root);
    [[nodiscard]] DockView* GetRoot() const { return m_root.get(); }
    [[nodiscard]] std::unique_ptr<DockView> TakeRoot();

    void SetRect(const NLS::Maths::Rect& rect);
    [[nodiscard]] const NLS::Maths::Rect& GetRect() const { return m_rect; }
    void SetDPI(float pixelsPerPoint);
    void SetCursorChangedCallback(std::function<void(UICursor)> callback)
    {
        m_cursorChanged = std::move(callback);
    }
    void SetCursor(UICursor cursor) const
    {
        if (m_cursorChanged)
            m_cursorChanged(cursor);
    }

    // Tab metrics a maximized view needs when it is painted over its maximize area.
    void SetTabHeight(float height) { m_tabHeight = (height > 0.0f) ? height : 22.0f; }
    void SetTabFontSize(uint16_t pixelSize) { m_tabFontSize = (pixelSize > 0u) ? pixelSize : 12u; }
    // The maximized strip forwards its caption buttons here; floating windows wire this to the host.
    void SetWindowControlHandler(std::function<void(DockWindowControl)> handler)
    {
        m_windowControl = std::move(handler);
    }
    // The rectangle a maximized pane covers. The main window passes its workspace rectangle so
    // maximizing a dock does not paint over the menu bar, toolbar or status bar.
    void SetMaximizeArea(const NLS::Maths::Rect& rect) { m_maximizeArea = rect; }
    // The workspace subtree, hidden while a pane is maximized. It is only a paint switch; the
    // layout and its descendants keep their rectangles.
    void SetWorkspaceView(DockView* view) { m_workspaceView = view; }

    bool BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, uint64_t frameId);
    bool Dispatch(const UIInputEvent& input);

    // --- tree queries -----------------------------------------------------------------------
    void CollectAreas(std::vector<DockArea*>& areas) const;
    [[nodiscard]] DockArea* GetFirstArea() const;
    [[nodiscard]] DockArea* FindAreaAt(NLS::Maths::Vector2 point) const;
    [[nodiscard]] DockArea* FindAreaContaining(const GUIView& view) const;
    [[nodiscard]] bool ContainsPane(const GUIView& view) const;
    [[nodiscard]] GUIView* GetSelectedAt(NLS::Maths::Vector2 point) const;
    [[nodiscard]] std::size_t GetPaneCount() const;
    [[nodiscard]] GUIView* GetPane(std::size_t index) const;

    // --- docking ----------------------------------------------------------------------------
    bool DockPane(GUIView& view, DockDropZone zone, DockArea* target = nullptr);
    bool RemovePane(GUIView& view);
    // Drops an empty leaf after its last pane was moved away by a host-level drag controller.
    void PruneArea(DockArea& area) { PruneEmptyAreas(area); }

    // --- maximize ---------------------------------------------------------------------------
    void ToggleMaximize(GUIView& view);
    [[nodiscard]] bool IsMaximized() const { return m_maximizedArea != nullptr; }
    /**
     * @brief Returns the panel displayed over the workspace.
     * @return The maximized view, or null when the split layout is visible.
     */
    [[nodiscard]] GUIView* GetMaximizedView() const;

    /**
     * @brief Accesses the active maximized header for host-provided controls.
     * @return The presentation area while maximized, otherwise null.
     */
    [[nodiscard]] DockArea* GetMaximizedArea() const { return m_maximizedArea.get(); }
    bool ConsumeMaximizeChange();

    // --- in-progress input ------------------------------------------------------------------
    [[nodiscard]] DockArea* FindActiveTabDragArea() const;
    [[nodiscard]] DockArea* FindPointerInteractionArea(uint32_t pointerId) const;
    [[nodiscard]] bool IsTabDragActive() const;
    [[nodiscard]] bool IsDraggingTab() const;
    [[nodiscard]] bool IsSplitterDragging() const;
    /**
     * @brief Update the splitter under the pointer or the active splitter drag.
     * @param point Pointer position in host points.
     * @param pointerOverWindow Whether this window can claim a new hover.
     * @return True while a splitter owns the cursor.
     */
    bool UpdateSplitterCursorHover(NLS::Maths::Vector2 point, bool pointerOverWindow = true);
    [[nodiscard]] SplitView* FindActiveSplitterView();
    void CancelSplitterDrag();
    [[nodiscard]] DockDropZone GetDragPreviewZone() const;
    [[nodiscard]] NLS::Maths::Rect GetDragPreviewRect() const;
    void CancelTabDrag();

private:
    void PruneEmptyAreas(DockArea& area);
    void UpdateMaximizedArea();

    std::string m_identity;
    bool m_mainWindow = false;
    bool m_floatingBorder = false;
    std::unique_ptr<DockView> m_root;
    NLS::Maths::Rect m_rect{};
    NLS::Maths::Rect m_maximizeArea{};
    DockView* m_workspaceView = nullptr;
    float m_tabHeight = 22.0f;
    uint16_t m_tabFontSize = 12u;
    // Floating windows forward the maximized strip's caption buttons to the native host.
    std::function<void(DockWindowControl)> m_windowControl;
    // A restore action can release the window's reference during the area's own Dispatch.
    std::shared_ptr<DockArea> m_maximizedArea;
    bool m_maximizeChanged = false;
    std::function<void(UICursor)> m_cursorChanged;
};
} // namespace NLS::UI
