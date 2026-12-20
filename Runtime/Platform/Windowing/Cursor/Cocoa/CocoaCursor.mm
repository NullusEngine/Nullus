#include "CocoaCursor.h"

#import <AppKit/AppKit.h>

#include <algorithm>

namespace NLS::Platform
{
namespace
{
// AppKit's hidden cursor is a 1x1 transparent image. Built once and kept for the process lifetime,
// which is why it is never released -- it is a singleton, not a leak.
NSCursor* HiddenCursor()
{
    static NSCursor* cursor = nil;
    if (cursor == nil)
    {
        NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(1, 1)];
        cursor = [[NSCursor alloc] initWithImage:image hotSpot:NSMakePoint(0, 0)];
        [image release];
    }
    return cursor;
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
    NSCursor* cursor = nil;
    switch (shape)
    {
        case StandardCursorShape::Arrow:
            cursor = [NSCursor arrowCursor];
            break;
        case StandardCursorShape::IBeam:
            cursor = [NSCursor IBeamCursor];
            break;
        case StandardCursorShape::Crosshair:
            cursor = [NSCursor crosshairCursor];
            break;
        case StandardCursorShape::Hand:
            cursor = [NSCursor pointingHandCursor];
            break;
        case StandardCursorShape::HResize:
            cursor = [NSCursor resizeLeftRightCursor];
            break;
        case StandardCursorShape::VResize:
            cursor = [NSCursor resizeUpDownCursor];
            break;
        case StandardCursorShape::Copy:
            cursor = [NSCursor dragCopyCursor];
            break;
        case StandardCursorShape::Link:
            cursor = [NSCursor dragLinkCursor];
            break;
        case StandardCursorShape::NotAllowed:
            cursor = [NSCursor operationNotAllowedCursor];
            break;
        default:
            cursor = [NSCursor arrowCursor];
            break;
    }

    CursorHandle handle{};
    handle.cursor = (__bridge void*)cursor;
    // AppKit owns its standard cursors for the life of the process, so this handle must not be
    // released -- the same distinction Win32 draws between shared system cursors and its own.
    handle.ownsCursor = false;
    return handle;
}

CursorHandle CreateImageCursor(const uint8_t* rgbaPixels, uint32_t width, uint32_t height,
    uint32_t hotspotX, uint32_t hotspotY)
{
    CursorHandle handle{};
    if (rgbaPixels == nullptr || width == 0u || height == 0u)
        return handle;

    // An NSBitmapImageRep is the raster the NSImage copies from; the RGBA bytes go in as-is with
    // alpha, which is what the engine's cursor assets already are.
    NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc]
        initWithBitmapDataPlanes:nullptr
                      pixelsWide:static_cast<NSInteger>(width)
                      pixelsHigh:static_cast<NSInteger>(height)
                   bitsPerSample:8
                 samplesPerPixel:4
                        hasAlpha:YES
                        isPlanar:NO
                  colorSpaceName:NSCalibratedRGBColorSpace
                     bytesPerRow:static_cast<NSInteger>(width) * 4
                    bitsPerPixel:32];
    if (bitmap == nil)
        return handle;

    unsigned char* target = [bitmap bitmapData];
    if (target == nullptr)
    {
        [bitmap release];
        return handle;
    }
    for (size_t index = 0u; index < static_cast<size_t>(width) * height * 4u; ++index)
        target[index] = rgbaPixels[index];

    NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(width, height)];
    [image addRepresentation:bitmap];
    // The image retained the representation; the local alloc is balanced here.
    [bitmap release];

    // AppKit's hotspot origin is bottom-left, so a top-left hotspot has to be flipped.
    const NSPoint hotSpot = NSMakePoint(static_cast<CGFloat>(hotspotX),
        static_cast<CGFloat>(height) - static_cast<CGFloat>(hotspotY));
    NSCursor* cursor = [[NSCursor alloc] initWithImage:image hotSpot:hotSpot];
    // Same for the image: the cursor retains what it needs.
    [image release];

    if (cursor == nil)
        return handle;

    handle.cursor = (__bridge_retained void*)cursor;
    // This cursor was created here, so the release path must balance the retained bridge.
    handle.ownsCursor = true;
    return handle;
}

void ReleaseCursor(CursorHandle& cursor)
{
    if (cursor.cursor != nullptr && cursor.ownsCursor)
    {
        // Balances the __bridge_retained in CreateImageCursor.
        NSCursor* owned = (__bridge_transfer NSCursor*)cursor.cursor;
        (void)owned;
    }
    cursor.cursor = nullptr;
    cursor.ownsCursor = false;
}

void ApplyCursor(void* nativeWindowHandle, const CursorHandle& cursor)
{
    (void)nativeWindowHandle;
    NSCursor* target = cursor.IsValid() ? (__bridge NSCursor*)cursor.cursor : [NSCursor arrowCursor];
    if (target != nil)
        [target set];
}

void ApplyCursorMode(void* nativeWindowHandle, int cursorMode, bool hidden)
{
    (void)nativeWindowHandle;
    (void)cursorMode;
    if (hidden)
        [HiddenCursor() set];
    else
        [[NSCursor arrowCursor] set];
}

void ReleaseCursorMode(void* nativeWindowHandle)
{
    (void)nativeWindowHandle;
    [[NSCursor arrowCursor] set];
}

} // namespace NLS::Platform
