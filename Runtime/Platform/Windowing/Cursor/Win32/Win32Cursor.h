#pragma once
#include "PlatformDef.h"

#include "Windowing/Cursor/ECursorShape.h"

#include <cstdint>

namespace NLS::Platform
{
// S1: the native cursor backend.
//
// What a "cursor object" is here
// ------------------------------
// A library cursor would hand back an opaque pointer to pass back on use. Win32 has no such
// object: a cursor is an `HCURSOR`, which for standard shapes is a shared system resource that must
// NOT be destroyed, and for image cursors is one this process creates and must destroy.
//
// That distinction matters and is the reason this backend tags its handle: destroying a
// `LoadCursor` handle would corrupt a system-wide resource, while failing to destroy a
// `CreateCursor` handle leaks. The tag makes the destroy path correct instead of guessing.

// Which Win32 resource kind backs a cursor handle.
enum class CursorKind : uint8_t
{
    // From LoadCursorW; shared with the system. NEVER destroy.
    SystemShared,
    // From CreateCursor/CreateIconIndirect; owned by this process. Must destroy.
    ProcessOwned,
};

// An opaque cursor handle plus how it must be released.
struct CursorHandle
{
    void* handle = nullptr;
    CursorKind kind = CursorKind::SystemShared;

    [[nodiscard]] bool IsValid() const { return handle != nullptr; }
};

// Map an engine cursor shape to its Win32 system cursor id (IDC_*).
//
// Exposed as a pure function so the mapping is testable without creating any cursor. Returns 0 for
// a shape with no standard equivalent (the image-based shapes), which the caller treats as "fall
// back to the arrow".
NLS_PLATFORM_API uint32_t SystemCursorIdForShape(NLS::Cursor::ECursorShape shape);

// Load the standard cursor for a shape. Never needs destroying: the result is SystemShared.
// Returns an invalid handle (not a throw) when the system call fails, so cursor creation cannot
// abort start-up.
NLS_PLATFORM_API CursorHandle LoadSystemCursor(NLS::Cursor::ECursorShape shape);

// Create an image cursor from 32-bit BGRA pixels.
//
// `hotspotX`/`hotspotY` are in pixels from the top-left; they are clamped into range rather than
// rejected, because an out-of-range hotspot is a cosmetic mistake, not a reason to lose the cursor.
NLS_PLATFORM_API CursorHandle CreateImageCursor(const uint8_t* bgraPixels, uint32_t width,
    uint32_t height, int32_t hotspotX, int32_t hotspotY);

// Release a cursor created by this backend. A SystemShared handle is ignored, which is what makes
// the shared-dedup in Device::DestroyCursors safe.
NLS_PLATFORM_API void ReleaseCursor(CursorHandle& cursor);

// Apply a cursor to a window. An invalid handle means "use the system arrow", matching what
// the library's null-cursor call did.
NLS_PLATFORM_API void ApplyCursor(void* nativeWindowHandle, const CursorHandle& cursor);

// Which of the three pointer behaviours is in effect.
enum class CursorVisibility : uint8_t
{
    // Pointer visible and free to move.
    Normal,
    // Pointer invisible but still free to move (a game that draws its own crosshair).
    Hidden,
    // Pointer invisible and confined to the client area, with the OS position pinned to the centre
    // so relative motion keeps working (mouse-look).
    Disabled,
};

// Apply a pointer mode to a window.
//
// This replaces a library call that conflated three separate Win32
// mechanisms. Getting only one of them right is a real bug: hiding the cursor without confining it
// lets a mouse-look camera fire while the pointer is over another window; confining without pinning
// makes the position drift when the OS clamps at the screen edge.
NLS_PLATFORM_API void ApplyCursorMode(void* nativeWindowHandle, CursorVisibility mode);

// Release any capture or confinement this backend applied. Must be called when the window loses
// focus, or the pointer stays trapped after the user alt-tabs away.
NLS_PLATFORM_API void ReleaseCursorMode(void* nativeWindowHandle);

// Build a window icon from 32-bit RGBA pixels and apply it via WM_SETICON.
//
// Separate from the cursor path because an icon is NOT a cursor: Icon must be TRUE and the
// hotspot fields are ignored. Reusing the cursor builder here would produce a cursor-shaped handle
// that Windows renders wrong in the taskbar.
//
// Both the small (16x16-ish) and large (32x32-ish) slots are set from the same image, scaled by
// Windows; setting only one leaves the taskbar or the alt-tab entry with the old icon.
NLS_PLATFORM_API void ApplyWindowIconFromRgba(void* nativeWindowHandle, const uint8_t* rgbaPixels,
    uint32_t width, uint32_t height);

// Release the icon handles previously applied to this window.
//
// DestroyIcon is required for handles this backend created, and a window keeps its own copy, so the
// handles are tracked here rather than leaked on every icon change.
NLS_PLATFORM_API void ReleaseWindowIcons(void* nativeWindowHandle);

} // namespace NLS::Platform
