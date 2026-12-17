#pragma once

#include "UI/UIDef.h"
#include "UI/Events/InputEventQueue.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <cstdint>

namespace NLS::UI
{
class DockWindow;
class SplitView;

// One node in a dock window's view tree.
//
// This is the structural counterpart of View: a DockArea is a tab group, a SplitView
// divides its children, and a DockWindow owns the root. Nodes carry their rectangle in surface
// coordinates, so BuildFrame can append to one snapshot without a second composition pass.
class NLS_UI_API DockView
{
public:
    virtual ~DockView() = default;

    DockView(const DockView&) = delete;
    DockView& operator=(const DockView&) = delete;

    [[nodiscard]] const NLS::Maths::Rect& GetRect() const { return m_rect; }
    // Setting a node's rectangle reflows it. A SplitView lays its children out; a DockArea has no
    // child views and only keeps the rectangle for its tab strip and selected pane.
    virtual void SetRect(const NLS::Maths::Rect& rect);

    [[nodiscard]] SplitView* GetParent() const { return m_parent; }
    [[nodiscard]] DockWindow* GetWindow() const { return m_window; }

    void SetParent(SplitView* parent) { m_parent = parent; }
    // Propagates the window to the subtree. SplitView overrides this so every descendant knows
    // which window owns the tree.
    virtual void SetWindow(DockWindow* window) { m_window = window; }

    // A fixed-size child keeps its pixel extent on the split axis instead of taking a share of the
    // remaining space. Fixed editor chrome (menu bar, toolbar, status bar) uses this; dock panes
    // leave it at zero.
    [[nodiscard]] float GetFixedSize() const { return m_fixedSize; }
    void SetFixedSize(float size) { m_fixedSize = (size > 0.0f) ? size : 0.0f; }

    // Constraint on the split axis. A zero max component means "unbounded"
    // SplitterState where maxSizes[i] == 0 disables the upper bound.
    [[nodiscard]] const NLS::Maths::Vector2& GetMinSize() const { return m_minSize; }
    void SetMinSize(NLS::Maths::Vector2 size) { m_minSize = size; }
    [[nodiscard]] const NLS::Maths::Vector2& GetMaxSize() const { return m_maxSize; }
    void SetMaxSize(NLS::Maths::Vector2 size) { m_maxSize = size; }

    [[nodiscard]] float GetDPI() const { return m_dpi; }

    [[nodiscard]] virtual bool IsSplitView() const { return false; }
    [[nodiscard]] virtual bool IsDockArea() const { return false; }

    // An invisible view keeps its rectangle so the tree does not reflow around it; it only stops
    // painting and routing input. Maximization uses this to suppress the workspace while leaving
    // the main window's chrome in place.
    [[nodiscard]] bool IsVisible() const { return m_visible; }
    void SetVisible(bool visible) { m_visible = visible; }

    // True when a platform host paints this view into its own native child window/swapchain. A
    // parent SplitView then leaves the view's rectangle unpainted and does not route input to it.
    [[nodiscard]] bool IsNativeSurface() const { return m_nativeSurface; }
    void SetNativeSurface(bool nativeSurface) { m_nativeSurface = nativeSurface; }

    // Re-arranges children after a rectangle or child changed. DockArea has nothing to arrange.
    virtual void Reflow() {}
    virtual bool BuildFrame(NLS::UI::UIDrawSnapshot& snapshot, uint64_t frameId) = 0;
    virtual bool Dispatch(const UIInputEvent& input) = 0;
    virtual void SetDPI(float pixelsPerPoint) { m_dpi = pixelsPerPoint > 0.0f ? pixelsPerPoint : 1.0f; }

protected:
    DockView() = default;

    NLS::Maths::Rect m_rect{};
    bool m_visible = true;
    bool m_nativeSurface = false;
    SplitView* m_parent = nullptr;
    DockWindow* m_window = nullptr;
    float m_fixedSize = 0.0f;
    NLS::Maths::Vector2 m_minSize{0.0f, 0.0f};
    NLS::Maths::Vector2 m_maxSize{0.0f, 0.0f};
    float m_dpi = 1.0f;
};
} // namespace NLS::UI
