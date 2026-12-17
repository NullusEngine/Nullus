#pragma once
#include "PlatformDef.h"

#include <cstdint>

// Linux X11 cursor backend.
//
// What this replaces
// ------------------
// Linux cursors used to come from a windowing library (create / set / destroy),
// which is why the Platform target needed to link it even though the window is native. X11 has
// its own font cursors for the standard shapes, so the same six shapes can be produced without a
// third-party library.
//
// The handle is a plain XID behind a tagged struct, mirroring Win32's CursorHandle: the tag is what
// tells the release path whether the process owns the cursor or it is shared. Standard font cursors
// belong to the server's cursor font, so they must NOT be destroyed; image cursors created here are
// process-owned and must be.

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
    // The X cursor, or 0 when the handle is invalid.
    unsigned long cursor = 0ul;
    // True when DestroyCursor must be called on it; false for the shared font cursor.
    bool ownsCursor = false;

    [[nodiscard]] bool IsValid() const { return cursor != 0ul; }
};

// Maps an engine cursor shape onto the backend's local enum. Kept as a free function so the mapping
// is testable without creating a cursor.
NLS_PLATFORM_API StandardCursorShape StandardShapeFromIndex(uint32_t shapeIndex);

// The standard cursor for a shape. Backed by X's cursor font (XC_left_ptr etc.), which the server
// owns: the returned handle is not to be destroyed.
NLS_PLATFORM_API CursorHandle LoadSystemCursor(StandardCursorShape shape);

// A cursor built from an RGBA image. Unlike the Win32 backend this is fully implemented rather
// than deferred: X11 has everything needed (XCursorFromImage from Xcursor and XRender), so there
// is no reason to degrade to a standard shape.
NLS_PLATFORM_API CursorHandle CreateImageCursor(const uint8_t* rgbaPixels, uint32_t width,
    uint32_t height, uint32_t hotspotX, uint32_t hotspotY);

// Destroys the cursor when this process owns it. Safe on an already-destroyed or shared handle.
NLS_PLATFORM_API void ReleaseCursor(CursorHandle& cursor);

// Applies a cursor to a window (an XID as void*), or resets it when the handle is invalid.
NLS_PLATFORM_API void ApplyCursor(void* nativeWindowHandle, const CursorHandle& cursor);

// Cursor visibility/hiding for the window. Hidden uses a blank cursor plus a grab, matching what
// the hidden/disabled cursor modes do on Linux.
NLS_PLATFORM_API void ApplyCursorMode(void* nativeWindowHandle, int cursorMode, bool hidden);

// Releases whatever ApplyCursorMode installed. Called from the window's destructor path.
NLS_PLATFORM_API void ReleaseCursorMode(void* nativeWindowHandle);

} // namespace NLS::Platform
