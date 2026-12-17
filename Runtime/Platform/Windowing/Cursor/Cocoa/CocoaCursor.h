#pragma once
#include "PlatformDef.h"

#include <cstdint>

// macOS Cocoa cursor backend.
//
// What this replaces
// ------------------
// macOS cursors used to come from a windowing library (create / set), which tied the
// cursor table to it even after the window path went native. AppKit has the same cursor shapes
// built in (`NSCursor`), so the table can be filled without a third-party library.
//
// The handle mirrors Win32's CursorHandle and X11's: a tagged native pointer plus a flag saying
// whether this process owns it. AppKit's cursor objects are process-lifetime singletons owned by
// the system, so nothing is ever destroyed here -- the flag exists only to keep the three backends'
// release paths identical.

namespace NLS::Platform
{
// Which standard shape a handle refers to. Matches NLS::Cursor::ECursorShape one-to-one, kept as a
// local enum so this header does not depend on the engine's cursor header.
enum class StandardCursorShape : uint8_t
{
    Arrow = 0,
    IBeam,
    Crosshair,
    Hand,
    HResize,
    VResize
};

struct CursorHandle
{
    // An NSCursor* held as an opaque pointer so this header stays free of Objective-C.
    void* cursor = nullptr;
    bool ownsCursor = false;

    [[nodiscard]] bool IsValid() const { return cursor != nullptr; }
};

// Maps an engine cursor shape onto the backend's local enum. Kept as a free function so the mapping
// is testable without creating a cursor.
NLS_PLATFORM_API StandardCursorShape StandardShapeFromIndex(uint32_t shapeIndex);

// The standard cursor for a shape, from AppKit's built-in set.
NLS_PLATFORM_API CursorHandle LoadSystemCursor(StandardCursorShape shape);

// A cursor built from an RGBA image.
//
// macOS needs an NSImage rather than raw pixels, and the hotspot is baked into the NSCursor at
// creation; the implementation lives in a .mm because it touches AppKit.
NLS_PLATFORM_API CursorHandle CreateImageCursor(const uint8_t* rgbaPixels, uint32_t width,
    uint32_t height, uint32_t hotspotX, uint32_t hotspotY);

// Destroys the cursor when this process owns it. Safe on an already-released or shared handle.
NLS_PLATFORM_API void ReleaseCursor(CursorHandle& cursor);

// Applies a cursor to a window (an NSView* as void*). An invalid handle resets to the arrow.
NLS_PLATFORM_API void ApplyCursor(void* nativeWindowHandle, const CursorHandle& cursor);

// Cursor visibility for the window. Hidden/disabled hides the cursor; disabled additionally lets the
// engine keep receiving motion, which AppKit does as long as the window is key.
NLS_PLATFORM_API void ApplyCursorMode(void* nativeWindowHandle, int cursorMode, bool hidden);

// Releases whatever ApplyCursorMode installed.
NLS_PLATFORM_API void ReleaseCursorMode(void* nativeWindowHandle);
} // namespace NLS::Platform
