#pragma once

#include <Input/InputTypes.h>
#include <Math/Rect.h>
#include <Math/Vector2.h>
#include <UI/Events/UIWindowInput.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace NLS::Context
{
class Device;
}

namespace NLS::Input
{
class InputSystem;
}

namespace NLS::Render
{
class Driver;
}

namespace NLS::Windowing
{
class PlatformInputBackend;
class Window;
struct TextInputOperation;
}

namespace NLS::UI
{
class Panel;
}

namespace NLS::Editor
{
class EditorUiOverlayPresenter;

// Top-level popup windows for the editor.
//
// Parent-rendered menus cannot cover the per-DockArea child HWNDs, so popup content lives in its
// own owned, borderless native window with an independent swapchain. The window captures the
// pointer while open, dismisses on an outside click or Escape, and routes input back into the
// owning Panel. The main menu uses this today; dropdowns/tooltips can move here without changing
// the contract.
class EditorPopupWindows final
{
public:
    EditorPopupWindows(NLS::Context::Device& device, NLS::Render::Driver& driver,
        NLS::Input::InputSystem& inputSystem, NLS::Windowing::PlatformInputBackend* inputBackend,
        NLS::Windowing::Window& mainWindow);
    ~EditorPopupWindows();

    EditorPopupWindows(const EditorPopupWindows&) = delete;
    EditorPopupWindows& operator=(const EditorPopupWindows&) = delete;

    // Shows `panel` at a rectangle in main-window logical coordinates. `onDismiss` runs when the
    // popup closes itself (outside click, Escape, or focus loss); it must close the owning panel.
    bool Show(NLS::UI::Panel& panel, NLS::Maths::Rect hostRect,
        std::function<void()> onDismiss = {});
    void Hide(NLS::UI::Panel& panel);
    void HideAll();

    // Creates/moves/resizes/hides the native windows from the current panel state.
    void Sync();
    // Presents each popup into its own swapchain. Runs after the main window has presented.
    void RenderFrames(NLS::Render::Driver& driver, uint64_t frameId);
    // Routes the popup windows' queued input into their panels.
    void DispatchInput(const NLS::Input::InputSystem& inputSystem,
        std::span<const NLS::Windowing::TextInputOperation> text);

    [[nodiscard]] bool IsPopupPanel(const NLS::UI::Panel& panel) const;
    [[nodiscard]] bool IsShowing() const;
    [[nodiscard]] bool HasWindowFor(const NLS::UI::Panel& panel) const;
    /**
     * @brief Reports whether the current mouse gesture started on a popup surface.
     * @return True from the press that dismissed a menu until the button is released.
     * @note The menu closes on the press, but the matching release still belongs to the menu
     *       click: the panel underneath must not read the completed press-and-release pair as its
     *       own click, or a menu click selects whatever sits behind the menu.
     */
    [[nodiscard]] bool SwallowsCurrentClick() const { return m_swallowClickUntilRelease; }

private:
    struct Entry
    {
        NLS::UI::Panel* panel = nullptr;
        std::unique_ptr<NLS::Windowing::Window> window;
        std::unique_ptr<EditorUiOverlayPresenter> presenter;
        NLS::Input::WindowId windowId{};
        NLS::Maths::Rect hostRect{};
        std::vector<std::array<int, 4>> menuRegion;
        uint32_t width = 0u;
        uint32_t height = 0u;
        float logicalWidth = 0.0f;
        float logicalHeight = 0.0f;
        UI::UIWindowInput input;
        std::function<void()> onDismiss;
        // A popup keeps its window and swapchain between openings, the way the
        // ContainerWindow does: only the visibility changes, so opening a menu never pays for
        // CreateWindowEx + CreateSwapChainForHwnd again.
        bool open = false;
        // A reused window still holds the previous opening's back buffers. It stays hidden until
        // the new frame has been presented, so the old menu never flashes before the new one.
        bool awaitingFirstPresent = false;
    };

    [[nodiscard]] Entry* Find(const NLS::UI::Panel& panel);
    [[nodiscard]] const Entry* Find(const NLS::UI::Panel& panel) const;
    Entry* Ensure(NLS::UI::Panel& panel, NLS::Maths::Rect hostRect);
    void RecordRefusedPanel(NLS::UI::Panel& panel);
    void Destroy(Entry& entry);
    void Dismiss(Entry& entry);
    void UpdateWindow(Entry& entry);
    void ReleaseCaptureFor(const Entry& entry) const;

    NLS::Context::Device& m_device;
    NLS::Render::Driver& m_driver;
    NLS::Input::InputSystem& m_inputSystem;
    NLS::Windowing::PlatformInputBackend* m_inputBackend = nullptr;
    NLS::Windowing::Window& m_mainWindow;
    std::vector<std::unique_ptr<Entry>> m_entries;
    // Windows and swapchains are not destroyed with the popup; this bounds how many idle ones are
    // kept so a long session cannot accumulate an OS window per panel that ever opened a menu.
    std::size_t m_idleWindowBudget = 2u;
    // A panel whose popup window or swapchain was refused is not retried every frame: the editor
    // would otherwise recreate a doomed HWND each sync and flood the log. The menu is drawn by the
    // docked panel until this many syncs have passed.
    struct RefusedPanel
    {
        const NLS::UI::Panel* panel = nullptr;
        uint64_t retryAfterSync = 0u;
    };
    std::vector<RefusedPanel> m_refusedPanels;
    uint64_t m_syncSerial = 0u;
    static constexpr uint64_t kRefusedPanelRetrySyncs = 120u;
    // Set when a popup dismisses itself on a press. The release that follows belongs to that
    // press, not to whatever panel lies under the menu, so the scene must not act on it.
    bool m_swallowClickUntilRelease = false;
    // The release has been observed; the guard is dropped on the next dispatch so the frame that
    // paints the release still sees it.
    bool m_swallowClickReleaseSeen = false;
};
} // namespace NLS::Editor
