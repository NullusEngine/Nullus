#pragma once
#include "PlatformDef.h"
#include "Platform/SystemInfo.h"
#include "Windowing/WindowTitleBar.h"

#include <cstdint>
#include <string>
#include <vector>

namespace NLS::Platform
{
// S1: the Win32 window backend's core — create/destroy a real HWND and query its state.
//
// Scope note (important): this is NOT the whole Window backend. It is the layer that replaces
// This backend replaces the window creation, destruction, hint and state-query calls
// that used to come from a windowing library, including the 7 places that ran the handle
// own the HWND. Everything above it (the 60-method Window facade, ImGui viewport plumbing) still
// runs on the existing code path and is untouched.
//
// Why this split is safe: `Window.cpp` already performs its Win32 work through an HWND obtained
// through a library accessor (7 sites). Once the HWND comes from here instead, those call sites keep
// working unchanged — they only need the handle, not its provenance.
//
// Everything below is verifiable without a GPU or a visible desktop: creating a hidden window needs
// no renderer, which is what makes this layer testable in CI.

// How a frame is presented: the meaningful subset of what used to be configured at creation.
enum class WindowPresentMode : uint8_t
{
    // VSync on: the swapchain present is paced by the compositor.
    VSync,
    // No vsync: present as fast as possible.
    Immediate,
};

// Style/behaviour inputs translated from WindowSettings. Kept as plain data so the mapping from
// engine settings to Win32 flags is itself testable (it is the part most easily got wrong:
// WS_OVERLAPPEDWINDOW vs WS_POPUP changes whether the client area is resizeable).
struct WindowCreateParams
{
    std::string title;
    uint32_t width = 0u;
    uint32_t height = 0u;
    bool resizable = true;
    bool decorated = true;
    bool visible = true;
    // Keep the window hidden while it is being prepared, then show it: this avoids the classic
    // "white flash at the wrong size" during start-up.
    bool showAfterCreate = false;
    // Non-zero means "clamp to this monitor work area" rather than allow overhang.
    bool maximized = false;
    bool minimized = false;
    // -1 == DontCare (matches WindowSettings::DontCare).
    int16_t minimumWidth = -1;
    int16_t minimumHeight = -1;
    int16_t maximumWidth = -1;
    int16_t maximumHeight = -1;
    // Optional initial position; -1 == centre on the primary monitor.
    int32_t x = -1;
    int32_t y = -1;
    WindowPresentMode presentMode = WindowPresentMode::VSync;
    // Non-null creates a WS_CHILD window under this native parent. Child coordinates are
    // parent-client, the window is clipped by the parent, and no frame/taskbar entry is created.
    void* parentHandle = nullptr;
    // Non-null creates an owned top-level popup (owner stays below it; no taskbar entry).
    void* ownerHandle = nullptr;
    bool child = false;
    bool focusOnCreate = true;
};

// The Win32 styles a params set produces. Exposed separately because the mapping is the part a
// test can pin without creating a window.
struct WindowStyleSet
{
    uint32_t style = 0u;
    uint32_t exStyle = 0u;
};

// Translate engine params into Win32 style bits. Pure function.
NLS_PLATFORM_API WindowStyleSet ComputeWindowStyles(const WindowCreateParams& params);

// A window's observable state, sampled from Win32 directly.
struct WindowState
{
    bool valid = false;
    bool visible = false;
    bool minimized = false;
    bool maximized = false;
    bool focused = false;
    bool resizable = false;
    bool decorated = false;
    // Client area in pixels, and the framebuffer size. On a DPI-aware process these are equal;
    // they are kept separate because callers depend on both.
    uint32_t clientWidth = 0u;
    uint32_t clientHeight = 0u;
    uint32_t framebufferWidth = 0u;
    uint32_t framebufferHeight = 0u;
    int32_t positionX = 0;
    int32_t positionY = 0;
    // Monitor DPI scale, 1.0 at 96 DPI.
    float dpiScale = 1.0f;
    bool nativeResizeInProgress = false;
    bool shouldClose = false;
};

// An owned Win32 window. Move-only; destroying it releases the HWND and the window class.
//
// The class is registered lazily and reference-counted per process, because registering the same
// class twice fails with ERROR_CLASS_ALREADY_EXISTS and the engine creates several windows.
class NLS_PLATFORM_API Win32Window
{
public:
    Win32Window() = default;
    ~Win32Window();

    Win32Window(const Win32Window&) = delete;
    Win32Window& operator=(const Win32Window&) = delete;
    Win32Window(Win32Window&& other) noexcept;
    Win32Window& operator=(Win32Window&& other) noexcept;

    // Create the HWND. Returns false and leaves `IsValid()` false on failure; `outError` (if given)
    // receives GetLastError's value so a caller can log something actionable.
    bool Create(const WindowCreateParams& params, unsigned long* outError = nullptr);

    // Destroy the HWND. Safe to call more than once.
    void Destroy();

    [[nodiscard]] bool IsValid() const { return m_hwnd != nullptr; }
    // The raw handle, for Win32 calls elsewhere (SetWindowLongPtr, timers, ImGui's win32 backend).
    [[nodiscard]] void* GetNativeHandle() const { return m_hwnd; }

    // True while this window covers a monitor as a borderless fullscreen window.
    //
    // Used by the window procedure to decide whether WM_WINDOWPOSCHANGING has to pin the geometry
    // back onto its monitor. It is a plain flag rather than a style query because WS_POPUP is also
    // what a decorated-less window uses; the two are not the same thing.
    [[nodiscard]] bool IsNativeFullscreenWindow() const { return m_nativeFullscreenWindow; }
    void SetNativeFullscreenWindow(bool value) { m_nativeFullscreenWindow = value; }

    // Sample the current state via Win32. Cheap; callers may poll it per frame.
    [[nodiscard]] WindowState QueryState() const;

    // --- setters, each a thin Win32 call ------------------------------------------------
    void SetTitle(const std::string& title);
    [[nodiscard]] bool SetBorderColor(uint8_t red, uint8_t green, uint8_t blue);
    [[nodiscard]] bool SetTitleBarColors(uint8_t red, uint8_t green, uint8_t blue,
        uint8_t textRed, uint8_t textGreen, uint8_t textBlue);
    [[nodiscard]] bool SetTitleBarClientAreaEnabled(bool enabled);
    [[nodiscard]] uint32_t GetTitleBarClientAreaHeight() const;
    void SetTitleBarInteractiveRegions(std::vector<Windowing::TitleBarInteractiveRegion> regions);
    [[nodiscard]] const std::vector<Windowing::TitleBarInteractiveRegion>& GetTitleBarInteractiveRegions() const
    {
        return m_titleBarInteractiveRegions;
    }
    void SetSize(uint32_t width, uint32_t height);
    void SetPosition(int32_t x, int32_t y);
    void SetSizeLimits(int16_t minimumWidth, int16_t minimumHeight,
        int16_t maximumWidth, int16_t maximumHeight);

    // --- window style at runtime ----------------------------------------------------------------
    // A mode change rewrites the frame style when a window enters or leaves fullscreen. Win32 does
    // not let a style change take effect on its own: GWL_STYLE has to be rewritten and then
    // SetWindowPos with SWP_FRAMECHANGED must run so the non-client area is recomputed. Without that
    // pair the frame disappears but the client rect keeps its old offset, and the picture ends up
    // misaligned.
    //
    // Both preserve the CLIENT area size: the frame grows or shrinks around it rather than the
    // drawable region moving. That is what makes toggling decoration safe in the middle of a session.
    void SetDecorated(bool decorated);
    void SetResizable(bool resizable);

    // The cursor currently in force, or nullptr when the default arrow applies.
    //
    // Tracked because WM_SETCURSOR has to re-apply it: Windows resets the cursor to the class
    // default on every pointer move and activation, so a caller that sets a custom shape once would
    // see it revert on the next mouse motion without a stored handle to put back.
    [[nodiscard]] void* GetActiveCursor() const { return m_activeCursor; }
    void SetActiveCursor(void* cursor) { m_activeCursor = cursor; }
    void SetVisible(bool visible);
    void Minimize();
    void Maximize();
    void Restore();
    void Focus();
    void SetShouldClose(bool value);
    [[nodiscard]] bool ShouldClose() const { return m_shouldClose; }

    // DPI scale from the window's monitor, 1.0 when unknown.
    [[nodiscard]] float GetMonitorDpiScale() const;

    // True while the user is dragging a window border or moving the window: Windows runs a modal
    // sizing loop during that period and re-enters the window procedure. The engine must not
    // present nested frames then (see the resize state-machine contract).
    [[nodiscard]] bool IsNativeResizeInProgress() const { return m_nativeResizeInProgress; }

    // Called by the window procedure on WM_ENTERSIZEMOVE / WM_EXITSIZEMOVE. Exposed so the modal
    // state is owned here rather than duplicated at each call site.
    void NoteModalSizingLoop(bool entered) { m_nativeResizeInProgress = entered; }

    // Track sizes are the FRAME sizes Win32 reports in WM_GETMINMAXINFO (client limits converted
    // through AdjustWindowRectEx), because that is the unit Windows uses there.
    struct SizeLimits
    {
        long minTrackWidth = 0;
        long minTrackHeight = 0;
        long maxTrackWidth = 0;
        long maxTrackHeight = 0;
    };

    // False when no limits were ever set, so the window procedure can leave ptMinTrackSize alone.
    [[nodiscard]] bool GetSizeLimits(SizeLimits& out) const;

    // --- custom title-bar drag region (undecorated windows only) ---------------------------
    //
    // A borderless window has no title bar, so it cannot be moved by dragging. This defines a
    // strip at the top of the client area that the window procedure reports as HTCAPTION, which
    // makes Windows move the window instead of sending a client-area mouse message.
    //
    // `height == 0` disables the region. `rightInset` keeps the trailing corner free for a
    // close/control button so those stay clickable.
    void SetTitleBarDragRegion(uint32_t height, uint32_t rightInset = 0u);
    void ClearTitleBarDragRegion()
    {
        m_titleBarDragHeight = 0u;
        m_titleBarDragRightInset = 0u;
    }
    [[nodiscard]] uint32_t GetTitleBarDragHeight() const { return m_titleBarDragHeight; }
    [[nodiscard]] uint32_t GetTitleBarDragRightInset() const { return m_titleBarDragRightInset; }

    // Enable/disable OS file-drop acceptance (DragAcceptFiles). Without this, WM_DROPFILES is
    // never delivered even though the procedure handles it.
    void SetAcceptFileDrops(bool accept);
    [[nodiscard]] bool AcceptsFileDrops() const { return m_acceptsFileDrops; }

    // --- loop events delivered from the window procedure -----------------------------------
    //
    // These are declared INSIDE the class on purpose. The window procedure is a static member
    // function (declared below), so it lives in class scope and can name these types directly. An
    // earlier attempt put the procedure in the translation unit's anonymous namespace, where the
    // nested types were not visible and MSVC failed to resolve `Win32Window::LoopEvent`.
    enum class LoopEvent : uint8_t
    {
        // The user began dragging a border or the title bar. Windows now runs a MODAL sizing loop
        // that re-enters this window procedure synchronously and blocks the normal frame loop.
        ModalSizingEntered,
        // The modal loop finished.
        ModalSizingExited,
        // SetTimer fired during the modal loop. The host may refresh here but must not present
        // nested frames (the S4 prohibition in the resize contract).
        ModalRefreshTick,
        // WM_CLOSE: the user asked to close. The host decides when to tear down.
        CloseRequested,
        Resized,
        Moved,
        FocusGained,
        FocusLost,
        // FilesDropped: paths are UTF-8 and valid only for the duration of the callback.
        FilesDropped,
        // WM_DPICHANGED: the window moved to a monitor with a different scale factor. The payload's
        // dpiScale carries the new value; the host re-lays-out at the new scale rather than waiting
        // for the next query.
        DpiChanged,
        // WM_DISPLAYCHANGE: a monitor was added, removed, or had its mode changed. The cached display
        // and mode lists are no longer trustworthy and must be re-enumerated.
        DisplayChanged,
        // WM_DEVICECHANGE: a HID device arrived or left. The host re-enumerates gamepads.
        DeviceChange,
    };

    struct WindowEventPayload
    {
        uint32_t width = 0u;
        uint32_t height = 0u;
        int32_t x = 0;
        int32_t y = 0;
        const char* const* droppedPaths = nullptr;
        uint32_t droppedPathCount = 0u;
        // DpiChanged only: the new scale factor (1.0 at 96 DPI). Also the suggested window rect the
        // OS wants applied, in physical pixels, in x/y/width/height above -- Windows sends a
        // rectangle sized for the new DPI and expects it to be honoured or the window ends up
        // either cramped or oversized after a drag between monitors.
        float dpiScale = 1.0f;
    };

    // Called from inside the window procedure. Must not throw (Win32 cannot unwind through it)
    // and must not block: during a modal sizing loop this runs while the loop is blocked.
    using LoopEventCallback = void (*)(void* userData, LoopEvent event,
        const WindowEventPayload& payload);

    [[nodiscard]] LoopEventCallback GetLoopCallback() const { return m_loopCallback; }
    [[nodiscard]] void* GetLoopCallbackUserData() const { return m_loopCallbackUser; }

    void SetLoopEventCallback(LoopEventCallback callback, void* userData)
    {
        m_loopCallback = callback;
        m_loopCallbackUser = userData;
    }

private:
    void* m_hwnd = nullptr;
    bool m_shouldClose = false;
    bool m_nativeResizeInProgress = false;
    bool m_isChild = false;

    // The style bits currently applied, tracked so SetDecorated/SetResizable can rebuild from the
    // other flag without asking Win32 for it twice. QueryState still reads them from Win32, since a
    // user can change them through the window procedure.
    bool m_decorated = true;
    bool m_resizable = true;
    bool m_titleBarClientAreaEnabled = false;

    // Set while the window covers a monitor as a borderless fullscreen window. Distinct from
    // `decorated == false`: an undecorated window is still free to be moved off the monitor.
    bool m_nativeFullscreenWindow = false;

    // The custom cursor in force, re-applied on WM_SETCURSOR. Non-owning: the caller that loaded the
    // cursor owns the handle (Win32 system cursors are shared and must not be destroyed).
    void* m_activeCursor = nullptr;

    // Rewrite GWL_STYLE/GWL_EXSTYLE and keep the client area in place. Shared by both setters.
    void ApplyFrameStyle(uint32_t style, uint32_t exStyle);

    bool m_hasSizeLimits = false;
    long m_minTrackWidth = 0;
    long m_minTrackHeight = 0;
    long m_maxTrackWidth = 0;
    long m_maxTrackHeight = 0;

    LoopEventCallback m_loopCallback = nullptr;
    void* m_loopCallbackUser = nullptr;

    uint32_t m_titleBarDragHeight = 0u;
    uint32_t m_titleBarDragRightInset = 0u;
    std::vector<Windowing::TitleBarInteractiveRegion> m_titleBarInteractiveRegions;
    bool m_acceptsFileDrops = false;
};

// --- process-wide helpers (testable, and used by the backend) --------------------------------

// The window class name this backend registers. It is unique to this backend, so a
// window created elsewhere can never be mistaken for one of ours.
NLS_PLATFORM_API const wchar_t* GetWindowClassName();

// Number of live Win32Window instances, for leak assertions in tests.
NLS_PLATFORM_API uint32_t GetLiveWindowCount();

// The window procedure installed for this class.
//
// Declared at NAMESPACE scope (not in an anonymous namespace inside the .cpp) on purpose. The
// translation-unit-only version could not name `Win32Window::LoopEvent` / `WindowEventPayload`,
// because those are nested types and an anonymous namespace does not give the definition access to
// the enclosing namespace's class. Declaring it here makes the definition sit in
// `NLS::Platform::Win32`, where the nested types resolve normally.
//
// `void*` / `long long` are used instead of HWND/WPARAM/LPARAM so this header stays independent of
// <Windows.h>; the .cpp casts them back. The signature is ABI-compatible with WNDPROC on Win64
// (HANDLE is void*, WPARAM is unsigned __int64, LPARAM is __int64, LRESULT is __int64).
NLS_PLATFORM_API long long NullusWin32WindowProc(void* hwnd, unsigned int message,
    unsigned long long wParam, long long lParam);

// Looks up the Win32Window owning an HWND, or nullptr. Namespace-scope for the same reason.
NLS_PLATFORM_API Win32Window* FindWin32WindowForHandle(void* hwnd);

// --- DPI awareness ---------------------------------------------------------------------------
//
// A process that declares nothing is treated by Windows as "DPI unaware": on a 125%/150%/200%
// display the OS renders the whole window at 96 DPI and then bitmap-stretches it. Text and the
// 3D viewport come out blurry, and the client rect the engine computes is no longer the real pixel
// size -- which breaks the backend's documented assumption that the client rect equals the
// framebuffer rect (Win32Window.h: "Client area in pixels, and the framebuffer size. On a DPI-aware
// process these are equal").
//
// This must be declared BEFORE any window is created: Windows caches the awareness of a process the
// first time a window is made, and changing it afterwards only affects newly created windows.

// Declare the process-level DPI awareness.
//
// Returns the awareness actually in effect afterwards. That is NOT always what was asked for:
//   * a process can only raise its awareness, never lower it, so a second call asking for less is
//     ignored by Windows;
//   * the manifest of the embedding executable wins over an API call;
//   * older Windows versions support only the system-aware level.
// Callers should therefore read the result rather than assume success, and the reason this returns
// the effective value instead of bool is so a caller can log "asked for per-monitor, got
// system-aware" instead of silently shipping a blurry UI.
//
// This is a deliberate opt-in rather than something the backend does at start-up: switching a
// process to per-monitor DPI changes layout behaviour, so it must be an explicit decision by the
// application.
// The current process/thread awareness, for diagnostics and tests.

// DPI of the monitor a window is on, in dots per inch (96 == 100%, 120 == 125%, 144 == 150%).
// Returns 96 when the query is unavailable, which is the neutral value every caller divides by.
NLS_PLATFORM_API uint32_t GetWindowDpi(void* nativeWindowHandle);

} // namespace NLS::Platform


