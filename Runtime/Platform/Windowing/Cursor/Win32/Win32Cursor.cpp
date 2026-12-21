#include "Win32Cursor.h"
#include "Containers/Map.h"

#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <algorithm>
#include <utility>

namespace NLS::Platform
{
namespace
{
// ICONINFO for CreateIconIndirect needs a colour and a mask bitmap. The mask is all-zero because
// the colour bitmap already carries an alpha channel; using a zero mask means "use the alpha".
struct IconBitmaps
{
    HBITMAP colour = nullptr;
    HBITMAP mask = nullptr;

    ~IconBitmaps()
    {
        if (colour != nullptr)
            DeleteObject(colour);
        if (mask != nullptr)
            DeleteObject(mask);
    }
};

std::mutex g_iconMutex;
NLS::Map<HWND, HICON, NLS::Base::AllocationCategory::Engine>& WindowIcons()
{
    static NLS::Map<HWND, HICON, NLS::Base::AllocationCategory::Engine> icons;
    return icons;
}

bool BuildIconBitmaps(const uint8_t* bgraPixels, uint32_t width, uint32_t height,
                      IconBitmaps& out)
{
    if (bgraPixels == nullptr || width == 0u || height == 0u)
        return false;

    BITMAPV5HEADER header{};
    header.bV5Size = sizeof(header);
    header.bV5Width = static_cast<LONG>(width);
    // A negative height requests top-down rows, which is how the engine stores images.
    header.bV5Height = -static_cast<LONG>(height);
    header.bV5Planes = 1;
    header.bV5BitCount = 32u;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000u;
    header.bV5GreenMask = 0x0000FF00u;
    header.bV5BlueMask = 0x000000FFu;
    header.bV5AlphaMask = 0xFF000000u;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    if (screen == nullptr)
        return false;
    out.colour = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0u);
    ReleaseDC(nullptr, screen);
    if (out.colour == nullptr || bits == nullptr)
        return false;

    std::memcpy(bits, bgraPixels, static_cast<size_t>(width) * height * 4u);

    // A monochrome mask of the same size, all zero.
    const size_t maskStride = ((static_cast<size_t>(width) + 31u) / 32u) * 4u;
    std::vector<uint8_t> maskBits(maskStride * height, 0u);
    out.mask = CreateBitmap(static_cast<int>(width), static_cast<int>(height), 1u, 1u, maskBits.data());
    return out.mask != nullptr;
}
} // namespace

uint32_t SystemCursorIdForShape(const NLS::Cursor::ECursorShape shape)
{
    // IDC_* values are stable system resource ids.
    switch (shape)
    {
        case NLS::Cursor::ECursorShape::ARROW:
            return 32512u; // IDC_ARROW
        case NLS::Cursor::ECursorShape::IBEAM:
            return 32513u; // IDC_IBEAM
        case NLS::Cursor::ECursorShape::CROSSHAIR:
            return 32515u; // IDC_CROSS
        case NLS::Cursor::ECursorShape::HAND:
            return 32649u; // IDC_HAND
        case NLS::Cursor::ECursorShape::HRESIZE:
            return 32644u; // IDC_SIZEWE
        case NLS::Cursor::ECursorShape::VRESIZE:
            return 32645u; // IDC_SIZENS
        case NLS::Cursor::ECursorShape::NOT_ALLOWED:
            return 32648u; // IDC_NO
        default:
            // The image-based shapes (FPS_VIEW, PAN_VIEW, ...) have no standard equivalent. 0 means
            // "caller falls back", rather than inventing a wrong standard cursor.
            return 0u;
    }
}

CursorHandle LoadSystemCursor(const NLS::Cursor::ECursorShape shape)
{
    using Shape = NLS::Cursor::ECursorShape;
    // OLE's default drag cursors are module resources, separate from the IDC_* system IDs.
    constexpr std::pair<Shape, WORD> dragCursors[] = {
        {Shape::DRAG_MOVE, 2},
        {Shape::COPY, 3},
        {Shape::LINK, 4}};
    for (const auto& [operation, resource] : dragCursors)
    {
        if (shape != operation)
            continue;

        if (HMODULE ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        {
            HANDLE cursor = LoadImageW(ole, MAKEINTRESOURCEW(resource), IMAGE_CURSOR, 0, 0, LR_DEFAULTSIZE);
            FreeLibrary(ole);
            if (cursor)
                return {cursor, CursorKind::ProcessOwned};
        }
        return LoadSystemCursor(Shape::ARROW);
    }

    CursorHandle result;
    const uint32_t id = SystemCursorIdForShape(shape);
    if (id == 0u)
        return result;

    result.handle = LoadCursorW(nullptr, MAKEINTRESOURCEW(id));
    // LoadCursorW returns a SHARED handle: destroying it would corrupt a system resource for every
    // process. The tag is what makes Device's dedup-and-destroy path safe.
    result.kind = CursorKind::SystemShared;
    return result;
}

CursorHandle CreateImageCursor(const uint8_t* bgraPixels, const uint32_t width,
                               const uint32_t height, const int32_t hotspotX, const int32_t hotspotY)
{
    CursorHandle result;
    IconBitmaps bitmaps;
    if (!BuildIconBitmaps(bgraPixels, width, height, bitmaps))
        return result;

    ICONINFO info{};
    info.fIcon = FALSE; // a cursor, not an icon
    // A hotspot outside the image would make the click point ambiguous; clamp rather than fail.
    const int32_t clampedX = (std::max)(0, (std::min)(hotspotX, static_cast<int32_t>(width) - 1));
    const int32_t clampedY = (std::max)(0, (std::min)(hotspotY, static_cast<int32_t>(height) - 1));
    info.xHotspot = static_cast<DWORD>(clampedX);
    info.yHotspot = static_cast<DWORD>(clampedY);
    info.hbmMask = bitmaps.mask;
    info.hbmColor = bitmaps.colour;

    result.handle = CreateIconIndirect(&info);
    // Owned by this process and must be destroyed.
    result.kind = CursorKind::ProcessOwned;
    return result;
}

void ReleaseCursor(CursorHandle& cursor)
{
    if (cursor.handle == nullptr)
        return;

    // Only destroy what we created. A SystemShared handle belongs to Windows.
    if (cursor.kind == CursorKind::ProcessOwned)
        DestroyCursor(static_cast<HCURSOR>(cursor.handle));

    cursor.handle = nullptr;
    cursor.kind = CursorKind::SystemShared;
}

void ApplyCursor(void* nativeWindowHandle, const CursorHandle& cursor)
{
    if (nativeWindowHandle == nullptr)
        return;

    HCURSOR handle = static_cast<HCURSOR>(cursor.handle);
    if (handle == nullptr)
        // A null cursor restores the default arrow; do the same rather than leaving the
        // previous cursor stuck.
        handle = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512u));

    // WM_SETCURSOR restores each HWND's own handle. Dock children share the window class.
    if (GetCursor() != handle)
        SetCursor(handle);
}

void ApplyCursorMode(void* nativeWindowHandle, const CursorVisibility mode)
{
    if (nativeWindowHandle == nullptr)
        return;

    HWND hwnd = static_cast<HWND>(nativeWindowHandle);

    switch (mode)
    {
        case CursorVisibility::Normal:
            // Undo whatever the previous mode did, in the reverse order it was applied. The pointer
            // position is deliberately NOT moved: leaving the pointer where the game pinned it would
            // make the cursor jump the moment a menu opens, while the clip release alone is enough to
            // let it move again.
            ClipCursor(nullptr);
            ShowCursor(TRUE);
            break;
        case CursorVisibility::Hidden:
            ClipCursor(nullptr);
            ShowCursor(FALSE);
            break;
        case CursorVisibility::Disabled:
        {
            // Confine to the client area so relative motion never escapes the window, then pin the
            // physical position to the centre: with the pointer invisible, the OS still clamps at the
            // screen edge, and without re-centring the reported position drifts away from the centre.
            RECT client{};
            if (GetClientRect(hwnd, &client) != FALSE)
            {
                POINT topLeft{client.left, client.top};
                POINT bottomRight{client.right, client.bottom};
                ClientToScreen(hwnd, &topLeft);
                ClientToScreen(hwnd, &bottomRight);
                RECT screenRect{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
                ClipCursor(&screenRect);

                const int centreX = (screenRect.left + screenRect.right) / 2;
                const int centreY = (screenRect.top + screenRect.bottom) / 2;
                SetCursorPos(centreX, centreY);
            }
            ShowCursor(FALSE);
            break;
        }
    }
}

void ReleaseCursorMode(void* nativeWindowHandle)
{
    // Losing focus must never leave the pointer trapped. Both the clip and the hidden state are
    // process-wide, so this runs regardless of the window.
    (void)nativeWindowHandle;
    ClipCursor(nullptr);
    while (ShowCursor(TRUE) < 0)
    {
        // ShowCursor is a counter, not a boolean: pair every FALSE with a TRUE.
    }
}

void ApplyWindowIconFromRgba(void* nativeWindowHandle, const uint8_t* rgbaPixels,
                             const uint32_t width, const uint32_t height)
{
    if (nativeWindowHandle == nullptr || rgbaPixels == nullptr || width == 0u || height == 0u)
        return;

    HWND hwnd = static_cast<HWND>(nativeWindowHandle);

    // The builder expects BGRA the same way CreateImageCursor does; the engine hands out RGBA, so
    // swap the red and blue bytes rather than silently producing a colour-shifted icon.
    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u);
    for (size_t i = 0u; i + 3u < bgra.size(); i += 4u)
    {
        bgra[i + 0u] = rgbaPixels[i + 2u];
        bgra[i + 1u] = rgbaPixels[i + 1u];
        bgra[i + 2u] = rgbaPixels[i + 0u];
        bgra[i + 3u] = rgbaPixels[i + 3u];
    }

    IconBitmaps bitmaps;
    if (!BuildIconBitmaps(bgra.data(), width, height, bitmaps))
        return;

    ICONINFO info{};
    // An icon, not a cursor: hotspots are ignored for icons, and fIcon must be TRUE or Windows treats
    // the handle as a cursor and renders nothing in the title bar.
    info.fIcon = TRUE;
    info.hbmMask = bitmaps.mask;
    info.hbmColor = bitmaps.colour;

    HICON icon = CreateIconIndirect(&info);
    if (icon == nullptr)
        return;

    // Both slots: setting only the big one leaves the taskbar (small) showing the previous icon.
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));

    // The window keeps its own reference, so the handle created here must be destroyed by whoever
    // replaces it. Track it so ReleaseWindowIcons can do that.
    {
        std::lock_guard lock(g_iconMutex);
        auto& tracked = WindowIcons()[hwnd];
        if (tracked != nullptr)
            DestroyIcon(tracked);
        tracked = icon;
    }
}

void ReleaseWindowIcons(void* nativeWindowHandle)
{
    if (nativeWindowHandle == nullptr)
        return;

    HWND hwnd = static_cast<HWND>(nativeWindowHandle);
    std::lock_guard lock(g_iconMutex);
    const auto found = WindowIcons().find(hwnd);
    if (found == WindowIcons().end())
        return;

    if (found->second != nullptr)
        DestroyIcon(found->second);
    WindowIcons().erase(found);
}

} // namespace NLS::Platform
