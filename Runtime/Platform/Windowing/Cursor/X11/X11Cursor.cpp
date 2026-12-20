#include "X11Cursor.h"
#include "Windowing/Backends/X11/X11Window.h"

#include <X11/Xlib.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xrender.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace NLS::Platform
{
namespace
{
// The cursor font glyph for each shape. XC_left_ptr and friends are the standard X cursors, so the
 // server owns them and they need no cleanup.
unsigned int FontGlyphForShape(StandardCursorShape shape)
{
    switch (shape)
    {
        case StandardCursorShape::Arrow:
            return XC_left_ptr;
        case StandardCursorShape::IBeam:
            return XC_xterm;
        case StandardCursorShape::Crosshair:
            return XC_crosshair;
        case StandardCursorShape::Hand:
            return XC_hand2;
        case StandardCursorShape::HResize:
            return XC_sb_h_double_arrow;
        case StandardCursorShape::VResize:
            return XC_sb_v_double_arrow;
        case StandardCursorShape::Copy:
            return XC_hand2;
        case StandardCursorShape::Link:
            return XC_hand2;
        case StandardCursorShape::NotAllowed:
            return XC_X_cursor;
        default:
            return XC_left_ptr;
    }
}
} // namespace

StandardCursorShape StandardShapeFromIndex(uint32_t shapeIndex)
{
    switch (shapeIndex)
    {
        case 0u:
            return StandardCursorShape::Arrow;
        case 1u:
            return StandardCursorShape::IBeam;
        case 2u:
            return StandardCursorShape::Crosshair;
        case 3u:
            return StandardCursorShape::Hand;
        case 4u:
            return StandardCursorShape::HResize;
        case 5u:
            return StandardCursorShape::VResize;
        case 6u:
            return StandardCursorShape::Copy;
        case 7u:
            return StandardCursorShape::Link;
        case 8u:
            return StandardCursorShape::NotAllowed;
        default:
            return StandardCursorShape::Arrow;
    }
}

CursorHandle LoadSystemCursor(StandardCursorShape shape)
{
    CursorHandle handle{};
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr)
        return handle;

    const unsigned int glyph = FontGlyphForShape(shape);
    // XCreateFontCursor returns a server-owned cursor: XFreeCursor would be a no-op for it, and the
    // handle must not be treated as process-owned.
    const Cursor cursor = XCreateFontCursor(display, glyph);
    if (cursor == None)
        return handle;

    handle.cursor = static_cast<unsigned long>(cursor);
    handle.ownsCursor = false;
    return handle;
}

CursorHandle CreateImageCursor(const uint8_t* rgbaPixels, uint32_t width, uint32_t height,
    uint32_t hotspotX, uint32_t hotspotY)
{
    CursorHandle handle{};
    if (rgbaPixels == nullptr || width == 0u || height == 0u)
        return handle;

    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr)
        return handle;

    // X11 image cursors need both a source and a mask, in ARGB32 and 1-bit respectively. Rendering
    // them from RGBA means premultiplying the alpha into the colour, which is what XRender expects
    // for ARGB32; doing it here keeps the caller's buffer untouched and non-premultiplied.
    const int screen = DefaultScreen(display);
    const int depth = 32;

    XImage* source = XCreateImage(display, DefaultVisual(display, screen), static_cast<unsigned int>(depth),
        ZPixmap, 0, nullptr, width, height, 32, 0);
    XImage* mask = XCreateImage(display, DefaultVisual(display, screen), 1u,
        ZPixmap, 0, nullptr, width, height, 32, 0);
    if (source == nullptr || mask == nullptr)
    {
        if (source != nullptr) XDestroyImage(source);
        if (mask != nullptr) XDestroyImage(mask);
        return handle;
    }

    source->data = static_cast<char*>(std::calloc(static_cast<size_t>(source->bytes_per_line) * height, 1u));
    mask->data = static_cast<char*>(std::calloc(static_cast<size_t>(mask->bytes_per_line) * height, 1u));
    if (source->data == nullptr || mask->data == nullptr)
    {
        // XDestroyImage frees the data block through its own cleanup, so failure here is already
        // covered by the same path.
        XDestroyImage(source);
        XDestroyImage(mask);
        return handle;
    }

    for (uint32_t y = 0u; y < height; ++y)
    {
        for (uint32_t x = 0u; x < width; ++x)
        {
            const size_t offset = (static_cast<size_t>(y) * width + x) * 4u;
            const uint8_t red = rgbaPixels[offset + 0u];
            const uint8_t green = rgbaPixels[offset + 1u];
            const uint8_t blue = rgbaPixels[offset + 2u];
            const uint8_t alpha = rgbaPixels[offset + 3u];

            const uint32_t premultipliedRed = (static_cast<uint32_t>(red) * alpha + 127u) / 255u;
            const uint32_t premultipliedGreen = (static_cast<uint32_t>(green) * alpha + 127u) / 255u;
            const uint32_t premultipliedBlue = (static_cast<uint32_t>(blue) * alpha + 127u) / 255u;
            const uint32_t value = (static_cast<uint32_t>(alpha) << 24u)
                | (premultipliedRed << 16u) | (premultipliedGreen << 8u) | premultipliedBlue;

            XPutPixel(source, static_cast<int>(x), static_cast<int>(y), static_cast<unsigned long>(value));
            // The mask marks where the cursor is opaque at all; a fully transparent pixel is a hole.
            XPutPixel(mask, static_cast<int>(x), static_cast<int>(y), alpha > 0u ? 1ul : 0ul);
        }
    }

    // Pixmaps must outlive the XCreatePixmapCursor call that reads them and be freed afterwards;
    // leaving them behind is a server-side leak that grows with every cursor created.
    Pixmap sourcePixmap = XCreatePixmap(display, RootWindow(display, screen), width, height,
        static_cast<unsigned int>(depth));
    Pixmap maskPixmap = XCreatePixmap(display, RootWindow(display, screen), width, height, 1u);

    // XPutImage blits the XImage into the pixmap. The GC is process-owned and must be freed.
    GC sourceGc = XCreateGC(display, sourcePixmap, 0u, nullptr);
    GC maskGc = XCreateGC(display, maskPixmap, 0u, nullptr);
    XPutImage(display, sourcePixmap, sourceGc, source, 0, 0, 0, 0, width, height);
    XPutImage(display, maskPixmap, maskGc, mask, 0, 0, 0, 0, width, height);
    XFreeGC(display, sourceGc);
    XFreeGC(display, maskGc);

    XColor unusedForeground{};
    XColor unusedBackground{};
    std::memset(&unusedForeground, 0, sizeof(unusedForeground));
    std::memset(&unusedBackground, 0, sizeof(unusedBackground));

    const Cursor cursor = XCreatePixmapCursor(display, sourcePixmap, maskPixmap, &unusedForeground,
        &unusedBackground, static_cast<int>(hotspotX), static_cast<int>(hotspotY));

    XFreePixmap(display, sourcePixmap);
    XFreePixmap(display, maskPixmap);
    XDestroyImage(source);
    XDestroyImage(mask);

    if (cursor == None)
        return handle;

    handle.cursor = static_cast<unsigned long>(cursor);
    // This cursor was created by the process, so release must free it.
    handle.ownsCursor = true;
    return handle;
}

void ReleaseCursor(CursorHandle& cursor)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display != nullptr && cursor.cursor != 0ul && cursor.ownsCursor)
        XFreeCursor(display, static_cast<Cursor>(cursor.cursor));
    cursor.cursor = 0ul;
    cursor.ownsCursor = false;
}

void ApplyCursor(void* nativeWindowHandle, const CursorHandle& cursor)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || nativeWindowHandle == nullptr)
        return;

    const Window window = static_cast<Window>(reinterpret_cast<uintptr_t>(nativeWindowHandle));
    // A null cursor means "reset to the window default", which X11 spells as the default cursor.
    if (cursor.IsValid())
        XDefineCursor(display, window, static_cast<Cursor>(cursor.cursor));
    else
        XUndefineCursor(display, window);
    XFlush(display);
}

void ApplyCursorMode(void* nativeWindowHandle, int cursorMode, bool hidden)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr || nativeWindowHandle == nullptr)
        return;

    const Window window = static_cast<Window>(reinterpret_cast<uintptr_t>(nativeWindowHandle));
    const int screen = DefaultScreen(display);

    if (!hidden)
    {
        XUngrabPointer(display, CurrentTime);
        XUndefineCursor(display, window);
        XFlush(display);
        return;
    }

    // Hiding a cursor on X11 is done by defining an invisible cursor rather than by any "hide"
    // request. The grab is what keeps the pointer from leaving
    // the window while it is hidden, which is the disabled-cursor behaviour.
    static Cursor blankCursor = None;
    if (blankCursor == None)
    {
        char dummy[1]{};
        Pixmap bitmap = XCreateBitmapFromData(display, RootWindow(display, screen), dummy, 1u, 1u);
        XColor black{};
        std::memset(&black, 0, sizeof(black));
        blankCursor = XCreatePixmapCursor(display, bitmap, bitmap, &black, &black, 0u, 0u);
        XFreePixmap(display, bitmap);
    }

    if (blankCursor != None)
        XDefineCursor(display, window, blankCursor);
    XGrabPointer(display, window, False, 0u, GrabModeAsync, GrabModeAsync, window, None, CurrentTime);
    XFlush(display);
}

void ReleaseCursorMode(void* nativeWindowHandle)
{
    Display* display = static_cast<Display*>(GetSharedConnection());
    if (display == nullptr)
        return;

    XUngrabPointer(display, CurrentTime);
    if (nativeWindowHandle != nullptr)
        XUndefineCursor(display, static_cast<Window>(reinterpret_cast<uintptr_t>(nativeWindowHandle)));
    XFlush(display);
}

} // namespace NLS::Platform
