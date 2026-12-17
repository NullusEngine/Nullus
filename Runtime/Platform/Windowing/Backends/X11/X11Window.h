#pragma once
#include "PlatformDef.h"

#include <cstdint>
#include <string>
#include <string_view>

// Linux X11 window backend.
//
// What this replaces
// ------------------
// On Linux the engine used to reach a window through a windowing library: creation, hints,
// position, monitor queries and so on. That made the library part of the Linux link
// closure even though the engine only needs a window that other layers can draw into.
//
// This backend owns a real X11 window instead. X11 rather than Wayland on purpose: the engine
// depends on absolute window coordinates and on warping the pointer (`SetPosition`,
// `GetPosition`, `WarpCursor`, `InfiniteCursorWrapState`), and the Wayland protocol deliberately
// does not let a client place its own window or move the pointer -- an equivalent would need
// xdg-shell plus pointer-lock/relative-pointer and a semantic redesign. X11 exposes both directly,
// needs no code generation, and still runs everywhere through XWayland.
//
// The contract below mirrors the Win32 backend deliberately: same parameter struct, same state
// struct, same method names. Window.cpp and the tests can then treat both platforms identically
// instead of growing a third shape.

namespace NLS::Platform
{
// A translated X11 event, in engine terms.
//
// This exists so the X11 event loop can hand events to the input backend without that backend
// including <X11/Xlib.h>: the boundary between the backend and the rest of the engine stays at a
// small POD type, exactly as the Win32 backend keeps its registration at a void* handle.
enum class WindowEventType : uint8_t
{
    KeyDown, KeyUp, MouseDown, MouseUp, PointerMove, Wheel,
    Character, FocusGained, FocusLost, Resized, Moved, CloseRequested
};

struct X11WindowEvent
{
    WindowEventType type = WindowEventType::KeyDown;
    // Engine key code (NlsKeyCode.h numbering), 0 for non-key events.
    int key = 0;
    // X11 hardware keycode, kept so callers can round-trip the physical key.
    int scanCode = 0;
    // Engine modifier bits (1<<0 shift, 1<<1 control, 1<<2 alt, 1<<3 super).
    uint32_t modifiers = 0u;
    double x = 0.0;
    double y = 0.0;
    // Wheel delta: positive is up/right, matching the engine convention.
    double wheelX = 0.0;
    double wheelY = 0.0;
    // Mouse button index, 0-based.
    uint32_t button = 0u;
    // Committed character for Character events.
    uint32_t character = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    bool pointerWarp = false;
};

// Everything needed to create a window, translated from the engine's WindowSettings.
struct WindowCreateParams
{
    std::string title;
    uint32_t width = 0u;
    uint32_t height = 0u;
    bool resizable = true;
    bool decorated = true;
    bool visible = true;
    // Keep the window hidden while it is being prepared, then show it: avoids the flash of an
    // unpainted window at the wrong size during start-up.
    bool showAfterCreate = false;
    bool maximized = false;
    bool minimized = false;
    // -1 == DontCare (matches WindowSettings::DontCare and the Win32 convention).
    int16_t minimumWidth = -1;
    int16_t minimumHeight = -1;
    int16_t maximumWidth = -1;
    int16_t maximumHeight = -1;
    // Optional initial position; -1 == centre on the primary monitor.
    int32_t x = -1;
    int32_t y = -1;
};

// A window's observable state, sampled from X11 rather than from a mirror of it.
//
// `clientWidth`/`clientHeight` and `framebufferWidth`/`framebufferHeight` are kept separate even
// though X11 has no equivalent split: callers already depend on both names, and on a
// integer-scaled display they are equal.
struct WindowState
{
    bool valid = false;
    bool visible = false;
    bool minimized = false;
    bool maximized = false;
    bool focused = false;
    bool resizable = false;
    bool decorated = false;
    uint32_t clientWidth = 0u;
    uint32_t clientHeight = 0u;
    uint32_t framebufferWidth = 0u;
    uint32_t framebufferHeight = 0u;
    int32_t positionX = 0;
    int32_t positionY = 0;
    float dpiScale = 1.0f;
    bool shouldClose = false;
};

// An owned X11 window.
//
// The X server connection is shared per process (see GetSharedConnection) because a program must
// not open one connection per window: Xlib serialises on the connection, and separate connections
// cannot share a window manager's focus/stacking state cleanly.
class NLS_PLATFORM_API X11Window
{
public:
    X11Window() = default;
    ~X11Window();

    X11Window(const X11Window&) = delete;
    X11Window& operator=(const X11Window&) = delete;

    // Creates the window. Returns false and fills `outError` when the X server refuses; the caller
    // turns that into an exception so a headless run fails loudly instead of drawing nowhere.
    bool Create(const WindowCreateParams& params, unsigned long* outError = nullptr);

    // Destroys the window. Safe to call more than once.
    void Destroy();

    [[nodiscard]] bool IsValid() const { return m_window != 0u; }

    // The native handle as an opaque pointer: the X11 Window id, i.e. an XID. The Vulkan Xlib WSI
    // consumes it through the shared Display connection.
    [[nodiscard]] void* GetNativeHandle() const;

    [[nodiscard]] WindowState QueryState() const;
    [[nodiscard]] bool GetClientOriginOnScreen(int32_t& outX, int32_t& outY) const;

    void SetTitle(const std::string& title);
    bool SetClipboardText(std::string_view text);
    // Moves the pointer to a CLIENT-relative position. X11's XWarpPointer takes coordinates
    // relative to the destination window, so no conversion is needed here -- unlike Win32, whose
    // SetCursorPos is screen-relative.
    void WarpPointer(double x, double y);
    // Reads the pointer position in CLIENT coordinates. Returns false when the pointer is outside
    // this window (XQueryPointer reports that through its child/root fields).
    bool QueryPointer(double& outX, double& outY) const;    void SetSize(uint32_t width, uint32_t height);
    void SetPosition(int32_t x, int32_t y);
    void SetSizeLimits(int16_t minimumWidth, int16_t minimumHeight,
        int16_t maximumWidth, int16_t maximumHeight);
    void SetVisible(bool visible);
    void Minimize();
    void Maximize();
    void Restore();
    void Focus();
    void SetShouldClose(bool value) { m_shouldClose = value; }
    [[nodiscard]] bool ShouldClose() const { return m_shouldClose; }

    // Registers interest in the event masks the engine needs (key/button/pointer/configure) and
    // selects the WM_DELETE_WINDOW protocol so the window manager's close button reaches our loop
    // instead of killing the client.
    bool SelectEngineEventMask();

    // Drain pending X events and dispatch the ones for this window into the engine's
    // WindowInputEvent path. Returns false when the connection is gone.
    bool PumpEvents();

    // Drain pending X events only to keep the connection's queue from growing (used while a modal
    // sizing/moving loop blocks the caller, mirroring Win32's NoteModalSizingLoop).
    void PumpEventsKeepAlive();

    // True once the window manager has asked to close this window (WM_DELETE_WINDOW).
    [[nodiscard]] bool ConsumeCloseRequested();

    // --- Event dispatch ----------------------------------------------------------------------
    //
    // X11 is queue-based where Win32 is callback-based: there is no window procedure to install, so
    // the pump must poll the connection and translate events. The sink receives already-translated
    // engine events, which keeps Xlib out of PlatformInputBackend.
    using EventSink = void (*)(void* context, const X11WindowEvent& event);

    void SetEventSink(EventSink sink, void* context) { m_eventSink = sink; m_eventContext = context; }

    // Drains the connection queue and dispatches this window's events to the sink. Returns false
    // when the connection is gone. Called once per frame from Device::PollEvents.
    bool PumpAndDispatch();

    // Geometry the window manager expects for a requested client size, excluding frames when the
    // window is decorated. Exposed because it is the piece that is easy to get wrong.
    static void ExtendRequestedSize(int width, int height, bool decorated, int& outWidth, int& outHeight);

private:
    void ApplySizeHints() const;
    void DispatchOne(const X11WindowEvent& event);

    std::string m_clipboardText;
    unsigned long m_window = 0u;
    bool m_shouldClose = false;
    EventSink m_eventSink = nullptr;
    void* m_eventContext = nullptr;
};

// --- Shared X server connection ---------------------------------------------------------------
//
// One Display per process. OpenConnection returns null when DISPLAY is unset or unreachable, which
// is how a headless CI machine reports "no display" instead of crashing inside Xlib.
NLS_PLATFORM_API void* OpenConnection();
NLS_PLATFORM_API void* GetSharedConnection();
NLS_PLATFORM_API void CloseConnection();

// True when a display connection exists; cheap to call from tests.
NLS_PLATFORM_API bool HasDisplay();

// --- Monitor ----------------------------------------------------------------------------------
//
// The engine asks for "primary monitor" bounds, work area and refresh rate. There is no portable
// X11 notion of a primary monitor, so this uses the RandR outputs when available and falls back to
// the whole screen. `outUsedFallback` lets the caller log that the value is approximate.
struct MonitorRect
{
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;

    [[nodiscard]] int32_t Width() const { return right - left; }
    [[nodiscard]] int32_t Height() const { return bottom - top; }
    [[nodiscard]] bool IsValid() const { return right > left && bottom > top; }
};

NLS_PLATFORM_API MonitorRect GetPrimaryMonitorBounds(bool* outUsedFallback = nullptr);
NLS_PLATFORM_API MonitorRect GetPrimaryMonitorWorkArea(bool* outUsedFallback = nullptr);
NLS_PLATFORM_API int32_t GetPrimaryMonitorRefreshRate();

// DPI scale derived from the screen's physical size, 1.0 when the size is unknown.
NLS_PLATFORM_API float GetPrimaryMonitorDpiScale();

// Sets a window's icon from RGBA pixels.
//
// X11 has no window icon: it publishes icons as _NET_WM_ICON, a 32-bit ARGB array that the window
// manager reads. The shape is a (width, height, then one ARGB word per pixel) layout, which is why
// the first two entries of the property are the dimensions rather than metadata elsewhere.
NLS_PLATFORM_API void ApplyWindowIconFromRgba(void* nativeWindowHandle, const uint8_t* rgbaPixels,
    uint32_t width, uint32_t height);

// Removes the icon property. Called from the window teardown path.
NLS_PLATFORM_API void ReleaseWindowIcons(void* nativeWindowHandle);

} // namespace NLS::Platform
