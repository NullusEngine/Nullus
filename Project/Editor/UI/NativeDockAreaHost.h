#pragma once

#include "UI/EditorCanvasInput.h"

#include <Input/InputTypes.h>
#include <Math/Rect.h>
#include <Math/Vector2.h>
#include <Windowing/Cursor/ECursorShape.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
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
class DockArea;
class DockWindow;
}

namespace NLS::Editor
{
class EditorUiOverlayPresenter;
class EditorViewHost;

// One native child window and swapchain per DockArea.
//
// This is the M6 platform host: each tab group renders its tab strip and selected pane into its
// own WS_CHILD surface, while the parent window paints only the fixed chrome and the splitter
// layout. The driver already supports secondary swapchains; this class owns the child windows,
// their lifecycle, presentation and per-window input routing.
//
// Windows-only. On other platforms `IsSupported()` is false and the editor keeps the single-window
// composition path.
class NativeDockAreaHost final
{
public:
    NativeDockAreaHost(NLS::Context::Device& device, NLS::Render::Driver& driver,
        NLS::Input::InputSystem& inputSystem, NLS::Windowing::PlatformInputBackend* inputBackend,
        NLS::Windowing::Window& mainWindow);
    ~NativeDockAreaHost();

    NativeDockAreaHost(const NativeDockAreaHost&) = delete;
    NativeDockAreaHost& operator=(const NativeDockAreaHost&) = delete;

    [[nodiscard]] static bool IsSupported();

    // Creates, moves, resizes and hides the child surfaces for `areas`. `hideAll` is used while a
    // parent-rendered menu or a maximized pane must cover the workspace.
    void Sync(NLS::UI::DockWindow& window, const std::vector<NLS::UI::DockArea*>& areas,
        float dpiScale, bool hideAll);

    // Builds each DockArea snapshot, translates it into its child client space, presents it on the
    // area's own swapchain, and returns to the main swapchain.
    void RenderFrames(NLS::Render::Driver& driver, uint64_t frameId);

    // Routes each child window's queued input through the editor host. Pointer positions are
    // converted from child client pixels to host logical points.
    void DispatchInput(NLS::Input::InputSystem& inputSystem,
        std::span<const NLS::Windowing::TextInputOperation> text,
        const NLS::Windowing::TextCompositionState& composition,
        EditorViewHost& host);

    void DestroyAll();
    [[nodiscard]] bool IsEmpty() const { return m_entries.empty(); }
    [[nodiscard]] bool ConsumedPointerInput() const { return m_consumedPointer; }
    [[nodiscard]] bool ConsumedKeyboardInput() const { return m_consumedKeyboard; }

    // Cursor position in the main window's logical surface coordinates. Child-window input reports
    // child-local pixels, so the editor cannot use InputSystem::GetMousePosition for host-space
    // hover/drag routing once native surfaces are active.
    [[nodiscard]] Maths::Vector2 GetHostPointer() const;

    /**
     * @brief Updates the hovered child and clears cached cursors on other surfaces.
     * @param shape Cursor for the current hit.
     */
    void ApplyCursor(NLS::Cursor::ECursorShape shape);

private:
    struct Entry
    {
        NLS::UI::DockArea* area = nullptr;
        std::unique_ptr<NLS::Windowing::Window> window;
        std::unique_ptr<EditorUiOverlayPresenter> presenter;
        NLS::Editor::EditorCanvasInput input;
        NLS::Input::WindowId windowId{};
        uint32_t width = 0u;
        uint32_t height = 0u;
        std::chrono::steady_clock::time_point resizeStarted{};
        std::chrono::steady_clock::time_point lastResizeChange{};
        // Host-space rectangle that the child window actually covers. The area's rect can be clipped
        // by its parent (the workspace split), so the snapshot and input offsets must use this instead
        // of the unclipped DockArea rect.
        NLS::Maths::Rect hostRect{};
        float logicalWidth = 0.0f;
        float logicalHeight = 0.0f;
        bool visible = false;
        bool focused = false;
        bool clipWarningLogged = false;
        // Swapchain recreation is throttled after a failure: retrying every Sync would destroy
        // and recreate each frame while the previous swapchain is still draining.
        std::chrono::steady_clock::time_point nextSwapchainRetry{};
    };

    [[nodiscard]] Entry* Find(NLS::UI::DockArea* area);
    [[nodiscard]] Entry* Ensure(NLS::UI::DockArea* area, uint32_t width, uint32_t height,
        int32_t x, int32_t y, float logicalWidth, float logicalHeight);
    [[nodiscard]] std::unique_ptr<NLS::Windowing::Window> CreateChildWindow(
        NLS::UI::DockArea* area, uint32_t width, uint32_t height, int32_t x, int32_t y);
    void DestroyEntry(Entry& entry);
    void RecreateSwapchain(Entry& entry, uint32_t width, uint32_t height);

    NLS::Context::Device& m_device;
    NLS::Render::Driver& m_driver;
    NLS::Input::InputSystem& m_inputSystem;
    NLS::Windowing::PlatformInputBackend* m_inputBackend = nullptr;
    NLS::Windowing::Window& m_mainWindow;
    float m_dpiScale = 1.0f;
    bool m_consumedPointer = false;
    bool m_consumedKeyboard = false;
    std::unordered_map<NLS::UI::DockArea*, std::unique_ptr<Entry>> m_entries;
};
} // namespace NLS::Editor
