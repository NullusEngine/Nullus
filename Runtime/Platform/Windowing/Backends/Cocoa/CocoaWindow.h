#pragma once
#include "PlatformDef.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

// macOS Cocoa window backend.
//
// What this replaces
// ------------------
// macOS used to reach a window through a windowing library. This backend replaces that path
// engine only needs a window it can draw into through Metal, and AppKit offers exactly that: an
// NSWindow hosting an NSView whose layer can be handed to CAMetalLayer. This backend owns that
// pair natively.
//
// Scope note, and it matters
// --------------------------
// With it in place the macOS window path needs no third-party library.
// on macOS until either a Cocoa ImGui backend is written or macOS stops promising an editor GUI.
//
// Design constraint that shapes this file
// ---------------------------------------
// Everything here is Objective-C++ (.mm), and the engine's headers are C++. The boundary is kept at
// C++ types -- the same WindowCreateParams/WindowState contract the Win32 and X11 backends use -- so
// `Window.cpp` compiles identically on all three platforms and never includes an AppKit header. The
// opaque NSWindow/NSSView pointers are carried as `void*` for exactly that reason.

namespace NLS::Platform
{
// The engine event types this backend can produce. Mirrors NLS::Platform::WindowEventType so
// the input backend can treat the platforms alike.
enum class WindowEventType : uint8_t
{
    KeyDown, KeyUp, MouseDown, MouseUp, PointerMove, Wheel, Swipe,
    Character, FocusGained, FocusLost, Resized, Moved, CloseRequested
};

struct WindowEvent
{
    WindowEventType type = WindowEventType::KeyDown;
    // Engine key code (NlsKeyCode.h numbering), 0 for non-key events.
    int key = 0;
    // Platform scan/index value, kept so callers can round-trip the physical key.
    int scanCode = 0;
    // Engine modifier bits (1<<0 shift, 1<<1 control, 1<<2 alt, 1<<3 super).
    uint32_t modifiers = 0u;
    double x = 0.0;
    double y = 0.0;
    double wheelX = 0.0;
    double wheelY = 0.0;
    uint32_t button = 0u;
    uint32_t character = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    bool pointerWarp = false;
};

// Everything needed to create a window, mirroring the other backends' parameter struct.
struct WindowCreateParams
{
    std::string title;
    uint32_t width = 0u;
    uint32_t height = 0u;
    bool resizable = true;
    bool decorated = true;
    bool visible = true;
    bool showAfterCreate = false;
    bool maximized = false;
    bool minimized = false;
    int16_t minimumWidth = -1;
    int16_t minimumHeight = -1;
    int16_t maximumWidth = -1;
    int16_t maximumHeight = -1;
    int32_t x = -1;
    int32_t y = -1;
};

// A window's observable state, sampled from AppKit rather than mirrored.
//
// Cocoa's points are logical units and the framebuffer is in pixels, so the two size pairs differ
// exactly when the display is scaled -- this is the platform where keeping them separate earns its
// keep.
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

// An owned NSWindow + content NSView.
//
// The class is plain C++ so Window.cpp can hold it by unique_ptr without knowing about AppKit; the
// implementation lives in the .mm and talks to AppKit through void* handles.
class NLS_PLATFORM_API CocoaWindow
{
public:
    CocoaWindow();
    ~CocoaWindow();

    CocoaWindow(const CocoaWindow&) = delete;
    CocoaWindow& operator=(const CocoaWindow&) = delete;

    // Creates the window. Returns false and fills `outError` when AppKit refuses; the caller turns
    // that into an exception so a headless run fails loudly instead of drawing nowhere.
    bool Create(const WindowCreateParams& params, unsigned long* outError = nullptr);

    void Destroy();

    [[nodiscard]] bool IsValid() const;

    // The native handle the renderer needs: an NSView* whose layer CAMetalLayer is attached to.
    // Returned as void* so this header stays free of Objective-C types.
    [[nodiscard]] void* GetNativeHandle() const;

    [[nodiscard]] WindowState QueryState() const;
    [[nodiscard]] bool GetClientOriginOnScreen(int32_t& outX, int32_t& outY) const;

    void SetTitle(const std::string& title);
    bool SetClipboardText(std::string_view text) const;
    void SetSize(uint32_t width, uint32_t height);
    void SetPosition(int32_t x, int32_t y);
    void SetSizeLimits(int16_t minimumWidth, int16_t minimumHeight,
        int16_t maximumWidth, int16_t maximumHeight);
    void SetVisible(bool visible);
    void Minimize();
    void Maximize();
    void Restore();
    void Focus();
    void SetShouldClose(bool value);
    [[nodiscard]] bool ShouldClose() const;

    // Moves the pointer to a CLIENT-relative position. Cocoa's coordinate origin is bottom-left,
    // unlike Win32/X11 top-left, so the conversion lives in the implementation.
    void WarpPointer(double x, double y);
    // Reads the pointer position in CLIENT coordinates (top-left origin, engine convention).
    bool QueryPointer(double& outX, double& outY) const;

    // Installs the NSView/NSWindow delegate that forwards AppKit events to the sink, and returns
    // whether it succeeded. Separate from Create so a test can create a window without a sink.
    bool SelectEngineEventMask();

    [[nodiscard]] bool ConsumeCloseRequested();

    // --- Event dispatch -----------------------------------------------------------------------
    using EventSink = void (*)(void* context, const WindowEvent& event);
    void SetEventSink(EventSink sink, void* context);

    /// @brief Dispatch application-wide AppKit events on the main thread.
    /// @param timeoutMilliseconds Maximum wait for the first event, or zero to poll.
    /// @return Whether the AppKit event loop was available.
    static bool PumpAndDispatch(uint32_t timeoutMilliseconds = 0u);

private:
    // The AppKit objects, held as void* so this class can be declared in a C++ header.
    struct Impl;
    Impl* m_impl = nullptr;
};

// Sets a window's icon from RGBA pixels. macOS windows do not carry an icon (the application icon
// comes from the bundle), so this intentionally does nothing beyond keeping the call sites uniform.
NLS_PLATFORM_API void ApplyWindowIconFromRgba(void* nativeWindowHandle, const uint8_t* rgbaPixels,
    uint32_t width, uint32_t height);

// Removes the icon property. Present for symmetry with the other backends.
NLS_PLATFORM_API void ReleaseWindowIcons(void* nativeWindowHandle);

// --- Monitor ----------------------------------------------------------------------------------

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
NLS_PLATFORM_API float GetPrimaryMonitorDpiScale();
} // namespace NLS::Platform
