#pragma once

#include <Math/Rect.h>
#include <Windowing/Cursor/ECursorShape.h>
#include <Math/Vector2.h>
#include <UI/Events/UIWindowInput.h>
#include <UI/Panels/DockArea.h>

#include "Input/InputTypes.h"

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace NLS::Context
{
class Device;
}
namespace NLS::Windowing
{
class Window;
class PlatformInputBackend;
}

namespace NLS::Input
{
class InputSystem;
}
namespace NLS::Render
{
class Driver;
}
namespace NLS::UI
{
class Panel;
class DockWindow;
struct UIInputEvent;
}
namespace NLS::Editor
{
class EditorUiOverlayPresenter;

// One torn-out dock panel living in its own native window.
//
// This is the editor's ContainerWindow: the window owns its swapchain and input registration, the
// panel keeps its own view tree, and the dock layout no longer holds a pane for it. The dock
// windows are the same shape, which is why the panel can be moved between the workspace and a
// window without rebuilding its content.
class EditorFloatingWindows final
{
public:
    EditorFloatingWindows(NLS::Context::Device& device, NLS::Render::Driver& driver,
        NLS::Input::InputSystem& inputSystem, NLS::Windowing::PlatformInputBackend* inputBackend);
    ~EditorFloatingWindows();

    EditorFloatingWindows(const EditorFloatingWindows&) = delete;
    EditorFloatingWindows& operator=(const EditorFloatingWindows&) = delete;

    // Shows `panel` in its own native window at the requested desktop position. Returns false when
    // the window or its swapchain could not be created, so the caller can fall back to the in-canvas
    // floating dock instead of leaving the panel invisible.
    bool Show(NLS::UI::Panel& panel, NLS::Maths::Vector2 screenPosition, NLS::Maths::Vector2 size);

    // A host-owned floating dock window: one native window renders the whole dock tree, including
    // its tab strip, so several panels can share one floating window as tabs.
    bool ShowDockWindow(NLS::UI::DockWindow& dock, const std::string& title,
        NLS::Maths::Vector2 screenPosition, NLS::Maths::Vector2 size);
    void CloseDockWindow(const std::string& identity);
    /**
     * @brief Finds a visible floating dock in native stacking order.
     * @param accepts Tests whether a dock can receive the current pointer operation.
     * @return The frontmost eligible dock, or null.
     */
    [[nodiscard]] NLS::UI::DockWindow* FindFrontmostDock(const std::function<bool(const NLS::UI::DockWindow&)>& accepts) const;

    // The dock tree's input, and the real client rectangle it occupies relative to the main window.
    using DockInputHandler =
        std::function<bool(NLS::UI::DockWindow& dock, const NLS::UI::UIInputEvent& localInput)>;
    using DockRectHandler =
        std::function<void(const std::string& identity, NLS::Maths::Rect localRect)>;
    using DockCloseHandler = std::function<bool(const std::string& identity)>;
    void SetDockWindowHandlers(DockInputHandler input, DockRectHandler rect, DockCloseHandler close);

    // Destroys the panel's window and releases its swapchain. Used when the panel is closed or
    // docked back into the workspace.
    void Close(const NLS::UI::Panel& panel);
    void CloseAll();

    [[nodiscard]] bool IsOpen(const NLS::UI::Panel& panel) const;
    [[nodiscard]] NLS::Windowing::Window* FindNativeWindow(const NLS::UI::Panel& panel) const;
    /// @brief Synchronizes the active cursor across floating workspace windows.
    /// @param shape Cursor resolved by the editor for the current frame.
    void ApplyCursor(NLS::Cursor::ECursorShape shape);
    [[nodiscard]] std::size_t GetWindowCount() const { return m_windows.size(); }

    // Paints every floating window's panel into that window's own swapchain and presents it. Called
    // after the main window has presented, so the single pending-UI-snapshot slot is free for each
    // floating window in turn. Presenting is throttled: a dock panel does not need one present per
    // main tick, and doing so would stall the main window's GPU queue.
    void RenderFrames(NLS::Render::Driver& driver, uint64_t frameId);

    // Routes input addressed to these windows into their panels. Coordinates arrive in the window's
    // client space, which is exactly what PanelView-style dispatch expects.
    void DispatchInput(const NLS::Input::InputSystem& inputSystem,
        const NLS::Windowing::Window& mainWindow);

    // The editor's global asset drag needs pointer positions over floating windows in main-window
    // host coordinates. The handler receives the converted point and the primary button state.
    using GlobalDragPointerHandler =
        std::function<void(NLS::Maths::Vector2 hostPoint, bool primaryDown, uint32_t modifiers, bool cancelPressed)>;
    void SetGlobalDragPointerHandler(GlobalDragPointerHandler handler);

    // A file dropped on a floating window selects the tab under the pointer and is imported through
    // the same editor pipeline as a main-window drop.
    using FileDropHandler = std::function<void(const std::vector<std::string>& paths)>;
    void SetFileDropHandler(FileDropHandler handler) { m_fileDrop = std::move(handler); }

    // Caption buttons drawn on the self-drawn floating title strip.
    void HandleWindowControl(const std::string& identity, NLS::UI::DockArea::WindowControl control);

    // Handlers the editor installs so the dock can take a panel back. `redock` receives the
    // host-local point under the window's title bar and returns true when the workspace adopted it;
    // `close` runs when the OS close button was used.
    using RedockHandler = std::function<bool(NLS::UI::Panel&, NLS::Maths::Vector2 localPoint)>;
    // `close` runs when the OS close button was used and returns false when a panel vetoed the
    // close, so the native window must stay alive.
    using PanelCloseHandler = std::function<bool(NLS::UI::Panel&)>;
    void SetRedockHandlers(RedockHandler redock, PanelCloseHandler close);

    // Polls the windows for a drag-back: a floating window whose title bar rests inside the main
    // window for a moment is adopted by the workspace and its OS window is destroyed.
    void Update(NLS::Windowing::Window& mainWindow);

    /**
     * @brief Uses the workspace scale for native dock windows and drag previews.
     * @param scale Native client units per editor layout point.
     */
    void SetClientScale(float scale) { m_clientPerPoint = scale; }
    // Consumes WM_CLOSE requests recorded by each window's close listener. Runs from the render pass
    // so a kept-open window still closes when the redock pass is suspended.
    void ProcessCloseRequests();

    // Validation hook: moves a floating window to a desktop position as if the user had dragged it.
    bool MoveWindowForValidation(const std::string& panelIdentity, NLS::Maths::Vector2 screenPosition);

    // A small borderless window that follows the pointer while a tab is dragged outside the editor,
    // the way a dock tab becomes a window under the cursor. It carries only the title; the real
    // floating window is created on release.
    enum class DragProxyForm
    {
        // PaneDragTab forms: a tab lifted over its strip, a preview of an edge drop target, or a
        // scaled pane window when the pointer is over no drop target.
        Tab,
        Pane,
        Window
    };
    /**
     * @brief Opens a native preview without reflowing the dragged pane.
     * @param title Caption of the lifted tab.
     * @param screenRect Initial screen bounds in pixels.
     * @param form Appearance for the current destination.
     */
    void BeginTabDragProxy(const std::string& title, NLS::Maths::Rect screenRect, DragProxyForm form);
    void UpdateTabDragProxy(NLS::Maths::Rect screenRect, DragProxyForm form);
    // Paints the drag window once per size/mode change; its content is static while it is dragged.
    void RenderTabDragProxy(NLS::Render::Driver& driver, uint64_t frameId);
    // The proxy lives exactly as long as one drag, like a pane drag tab: it is created when the
    // drag begins and destroyed by EndTabDragProxy. It is owned by the editor window so the backend
    // creates it as a tool window that never enters the taskbar or Alt+Tab.
    void SetDragProxyOwner(void* nativeHandle) { m_dragProxyOwner = nativeHandle; }
    void EndTabDragProxy();
    [[nodiscard]] bool HasTabDragProxy() const { return m_dragProxy != nullptr; }

private:
    struct Entry
    {
        std::string identity;
        NLS::UI::Panel* panel = nullptr;
        NLS::UI::DockWindow* dock = nullptr;
        std::string dockTitle;
        std::unique_ptr<NLS::Windowing::Window> window;
        std::unique_ptr<EditorUiOverlayPresenter> presenter;
        float width = 0.0f;
        float height = 0.0f;
        bool closeRequested = false;
        bool hasStablePosition = false;
        NLS::Maths::Vector2 stablePosition{};
        std::chrono::steady_clock::time_point stableSince{};
        std::chrono::steady_clock::time_point lastMoveTime{};
        NLS::Maths::Vector2 creationPosition{};
        bool hasUserMove = false;
        std::chrono::steady_clock::time_point nextSwapchainRetry{};
        std::chrono::steady_clock::time_point nextPresent{};
        NLS::Input::WindowId windowId{};
        uint64_t lastActivation = 0u;
        UI::UIWindowInput input;
        bool primaryDown = false;

        // Floating window dock-tab interaction (tab behaviour on the window's own strip).
        bool maximized = false;
        NLS::Maths::Vector2 restorePosition{};
        NLS::Maths::Vector2 restoreSize{};
        bool menuOpen = false;
        NLS::Maths::Vector2 menuPosition{};
        int menuHover = -1;
    };

    NLS::Context::Device& m_device;
    float m_clientPerPoint = 1.0f;
    NLS::Render::Driver& m_driver;
    NLS::Input::InputSystem& m_inputSystem;
    NLS::Windowing::PlatformInputBackend* m_inputBackend = nullptr;
    void CloseByIdentity(const std::string& identity);
    void CreateTabDragProxy(const NLS::Maths::Rect& screenRect);
    // A floating window is borderless and uses its dock strip as the title bar. This publishes the
    // strip's control rects to the native window so tab clicks stay HTCLIENT while the empty part of
    // the strip keeps dragging the window through HTCAPTION.
    void UpdateChromeHitRegions(Entry& entry);
    void ToggleMaximize(Entry& entry);
    bool HandleFloatingWindowButton(Entry& entry, const NLS::UI::UIInputEvent& event);
    void HandleFileDrop(const std::string& identity, const std::vector<std::string>& paths,
        NLS::Maths::Vector2 point);
    struct DragProxy
    {
        std::string title;
        std::unique_ptr<NLS::Windowing::Window> window;
        std::unique_ptr<EditorUiOverlayPresenter> presenter;
        float width = 0.0f;
        float height = 0.0f;
        DragProxyForm form = DragProxyForm::Tab;
        bool rendered = false;
    };
    std::unique_ptr<DragProxy> m_dragProxy;
    RedockHandler m_redock;
    PanelCloseHandler m_closePanel;
    DockInputHandler m_dockInput;
    DockRectHandler m_dockRect;
    DockCloseHandler m_dockClose;
    GlobalDragPointerHandler m_globalDragPointer;
    FileDropHandler m_fileDrop;
    void* m_dragProxyOwner = nullptr;
    std::vector<Entry> m_windows;
};
}
