#include "Windowing/Backends/X11/X11DisplayManager.h"

#if defined(__linux__)
#include "Windowing/Backends/X11/X11Window.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xrandr.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
#endif

namespace NLS::Platform
{
#if defined(__linux__)
namespace
{
// Physical DPI from the crtc's pixel size and the output's millimetre size. Returns the documented 96
// baseline when XRandR reports nothing usable, rather than inventing a scale factor.
float ComputeDpi(const XRRCrtcInfo& crtc, const XRROutputInfo* output)
{
    if (output == nullptr || crtc.width == 0u || crtc.height == 0u)
        return 96.0f;

    const long widthMm = output->mm_width;
    const long heightMm = output->mm_height;
    if (widthMm <= 0 || heightMm <= 0)
        return 96.0f;

    const float horizontal = static_cast<float>(crtc.width) * 25.4f / static_cast<float>(widthMm);
    const float vertical = static_cast<float>(crtc.height) * 25.4f / static_cast<float>(heightMm);
    const float average = (horizontal + vertical) * 0.5f;
    // A physically impossible result means the server reported nonsense; 96 is safer than 2 DPI.
    return average < 1.0f ? 96.0f : average;
}

// The EWMH work area, when it describes this monitor.
//
// Linux desktops reserve part of the screen for panels and docks and publish the result in
// _NET_WORKAREA rather than assuming bounds == workArea. The property
// describes the whole desktop in a fixed order, with no per-output form, so it is only accepted when its
// rectangle overlaps this crtc -- applying another monitor's work area would silently move every window.
bool ReadWorkArea(Display* display, const XRRCrtcInfo& crtc, NLS::Windowing::MonitorRect& out)
{
    const Atom property = XInternAtom(display, "_NET_WORKAREA", True);
    if (property == None)
        return false;

    Atom actualType = None;
    int actualFormat = 0;
    unsigned long count = 0u;
    unsigned long remaining = 0u;
    unsigned char* data = nullptr;
    const int status = XGetWindowProperty(display, RootWindow(display, DefaultScreen(display)), property,
        0L, 4L, False, XA_CARDINAL, &actualType, &actualFormat, &count, &remaining, &data);

    if (status != Success || data == nullptr || count < 4u || actualFormat != 32)
    {
        if (data != nullptr)
            XFree(data);
        return false;
    }

    const long* values = reinterpret_cast<const long*>(data);
    const int32_t x = static_cast<int32_t>(values[0]);
    const int32_t y = static_cast<int32_t>(values[1]);
    const int32_t width = static_cast<int32_t>(values[2]);
    const int32_t height = static_cast<int32_t>(values[3]);
    XFree(data);

    const int32_t crtcLeft = static_cast<int32_t>(crtc.x);
    const int32_t crtcTop = static_cast<int32_t>(crtc.y);
    const int32_t crtcRight = crtcLeft + static_cast<int32_t>(crtc.width);
    const int32_t crtcBottom = crtcTop + static_cast<int32_t>(crtc.height);
    if (x >= crtcRight || y >= crtcBottom || x + width <= crtcLeft || y + height <= crtcTop)
        return false;
    if (width <= 0 || height <= 0)
        return false;

    out.left = x;
    out.top = y;
    out.right = x + width;
    out.bottom = y + height;
    return true;
}

struct ScreenScan
{
    std::vector<NLS::Windowing::DisplayInfo> displays;
    XID primary = 0u;
};

// Walks the XRandR outputs and builds one DisplayInfo per usable monitor.
ScreenScan ScanDisplays(Display* display)
{
    ScreenScan result;
    int eventBase = 0;
    int errorBase = 0;
    if (XRRQueryExtension(display, &eventBase, &errorBase) == 0)
        return result;

    const Window root = RootWindow(display, DefaultScreen(display));
    XRRScreenResources* resources = XRRGetScreenResourcesCurrent(display, root);
    if (resources == nullptr)
        return result;

    result.primary = static_cast<XID>(XRRGetOutputPrimary(display, root));

    for (int outputIndex = 0; outputIndex < resources->noutput; ++outputIndex)
    {
        const XID outputId = static_cast<XID>(resources->outputs[outputIndex]);
        XRROutputInfo* outputInfo = XRRGetOutputInfo(display, resources, outputId);

        // Only a connected output with a crtc has geometry a caller could use. A disconnected output has
        // none, and including it would put a zero-sized display in the list.
        if (outputInfo == nullptr || outputInfo->crtc == 0u || outputInfo->connection != RR_Connected)
        {
            if (outputInfo != nullptr)
                XRRFreeOutputInfo(outputInfo);
            continue;
        }

        XRRCrtcInfo* crtcInfo = XRRGetCrtcInfo(display, resources, outputInfo->crtc);
        if (crtcInfo == nullptr)
        {
            XRRFreeOutputInfo(outputInfo);
            continue;
        }

        if (crtcInfo->width != 0u && crtcInfo->height != 0u)
        {
            NLS::Windowing::DisplayInfo info;
            info.bounds.left = static_cast<int32_t>(crtcInfo->x);
            info.bounds.top = static_cast<int32_t>(crtcInfo->y);
            info.bounds.right = info.bounds.left + static_cast<int32_t>(crtcInfo->width);
            info.bounds.bottom = info.bounds.top + static_cast<int32_t>(crtcInfo->height);
            info.workArea = info.bounds;
            ReadWorkArea(display, *crtcInfo, info.workArea);
            info.dpi = ComputeDpi(*crtcInfo, outputInfo);
            info.name = outputInfo->name != nullptr ? outputInfo->name : "";
            info.nativeHandle = reinterpret_cast<void*>(outputId);
            result.displays.push_back(std::move(info));
        }

        XRRFreeCrtcInfo(crtcInfo);
        XRRFreeOutputInfo(outputInfo);
    }

    XRRFreeScreenResources(resources);
    return result;
}

// Marks exactly one display primary, which DisplayInfo's contract requires.
//
// The server's primary output wins when it appears in the list. Otherwise the first connected output
// takes the role: "no primary" is a valid X server state, but callers still need an answer to position
// defaults against, and leaving every entry false would be the less useful option.
void AssignPrimary(ScreenScan& scan)
{
    if (scan.primary != 0u)
    {
        for (auto& display : scan.displays)
        {
            if (static_cast<XID>(reinterpret_cast<uintptr_t>(display.nativeHandle)) == scan.primary)
            {
                display.isPrimary = true;
                return;
            }
        }
    }
    if (!scan.displays.empty())
        scan.displays.front().isPrimary = true;
}

// Fills a Resolution's exact refresh ratio from an XRandR mode.
//
// XRandR reports dotClock in Hz and the totals in pixels and lines, so the refresh rate IS the rational
// dotClock/(hTotal*vTotal) -- no rounding is needed or wanted. Resolution (Settings/Resolution.h:14-23)
// keeps the numerator and denominator separate so a 59.94 Hz panel can still select its native mode;
// collapsing to whole hertz here would defeat that on Linux, where 59.94 and 60 Hz commonly appear
// side by side in one mode list.
void FillRefreshRatio(const XRRModeInfo& mode, NLS::Windowing::Resolution& resolution)
{
    uint64_t denominator = static_cast<uint64_t>(mode.hTotal) * static_cast<uint64_t>(mode.vTotal);
    if (denominator == 0u || mode.dotClock == 0u)
    {
        // No usable ratio: leave both fields zero, which RefreshRateHz() reports as "unknown".
        resolution.refreshNumerator = 0u;
        resolution.refreshDenominator = 0u;
        return;
    }

    // Reduce by the GCD so the stored rational is the smallest equivalent one; comparisons
    // (SameRefresh) cross-multiply, so an unreduced pair would still compare correctly, but a reduced
    // one survives being written to a settings file and read back.
    uint64_t numerator = static_cast<uint64_t>(mode.dotClock);
    uint64_t gcdA = numerator;
    uint64_t gcdB = denominator;
    while (gcdB != 0u)
    {
        const uint64_t remainder = gcdA % gcdB;
        gcdA = gcdB;
        gcdB = remainder;
    }
    if (gcdA > 1u)
    {
        numerator /= gcdA;
        denominator /= gcdA;
    }

    // A ratio whose halves do not fit in 32 bits cannot be represented; report it as unknown rather
    // than silently truncating to a wrong rate.
    if (numerator > 0xffffffffull || denominator > 0xffffffffull)
    {
        resolution.refreshNumerator = 0u;
        resolution.refreshDenominator = 0u;
        return;
    }
    resolution.refreshNumerator = static_cast<uint32_t>(numerator);
    resolution.refreshDenominator = static_cast<uint32_t>(denominator);
}
} // namespace
#endif

std::vector<NLS::Windowing::DisplayInfo> X11DisplayManager::EnumerateDisplays() const
{
#if defined(__linux__)
    Display* display = static_cast<Display*>(OpenConnection());
    if (display == nullptr)
        return {};

    ScreenScan scan = ScanDisplays(display);
    AssignPrimary(scan);
    return std::move(scan.displays);
#else
    return {};
#endif
}

NLS::Windowing::MonitorRect X11DisplayManager::GetVirtualDesktopBounds() const
{
#if defined(__linux__)
    // The union of every monitor's rectangle, which is what the Windows backend reports and what a caller
    // clamping a window needs. Computed from the scan rather than from DisplayWidth/DisplayHeight: with
    // XRandR the server screen can be larger than the area the monitors actually occupy.
    const std::vector<NLS::Windowing::DisplayInfo> displays = EnumerateDisplays();
    if (displays.empty())
        return {};

    NLS::Windowing::MonitorRect bounds = displays.front().bounds;
    for (const auto& info : displays)
    {
        bounds.left = std::min(bounds.left, info.bounds.left);
        bounds.top = std::min(bounds.top, info.bounds.top);
        bounds.right = std::max(bounds.right, info.bounds.right);
        bounds.bottom = std::max(bounds.bottom, info.bounds.bottom);
    }
    return bounds;
#else
    return {};
#endif
}

NLS::Windowing::DisplayInfo X11DisplayManager::GetDisplayAtPoint(const int32_t x, const int32_t y) const
{
#if defined(__linux__)
    for (const auto& info : EnumerateDisplays())
    {
        if (x >= info.bounds.left && x < info.bounds.right && y >= info.bounds.top && y < info.bounds.bottom)
            return info;
    }
#else
    (void)x;
    (void)y;
#endif
    return {};
}

NLS::Windowing::DisplayModes X11DisplayManager::QueryDisplayModes(void* nativeDisplayHandle) const
{
    NLS::Windowing::DisplayModes modes;
#if defined(__linux__)
    Display* display = static_cast<Display*>(OpenConnection());
    if (display == nullptr)
        return modes;

    int eventBase = 0;
    int errorBase = 0;
    if (XRRQueryExtension(display, &eventBase, &errorBase) == 0)
        return modes;

    const Window root = RootWindow(display, DefaultScreen(display));
    XRRScreenResources* resources = XRRGetScreenResourcesCurrent(display, root);
    if (resources == nullptr)
        return modes;

    // Resolve which monitor the list belongs to: the caller's output, or the server's primary when null.
    // An unknown handle yields an empty list rather than another monitor's modes.
    XID target = nativeDisplayHandle != nullptr
        ? static_cast<XID>(reinterpret_cast<uintptr_t>(nativeDisplayHandle))
        : static_cast<XID>(XRRGetOutputPrimary(display, root));

    XRROutputInfo* outputInfo = target != 0u ? XRRGetOutputInfo(display, resources, target) : nullptr;
    if (outputInfo == nullptr)
    {
        XRRFreeScreenResources(resources);
        return modes;
    }

    // The monitor's rectangle and current mode, so display and currentMode describe the same monitor the
    // resolution list came from.
    if (outputInfo->crtc != 0u)
    {
        XRRCrtcInfo* crtcInfo = XRRGetCrtcInfo(display, resources, outputInfo->crtc);
        if (crtcInfo != nullptr)
        {
            modes.display.bounds.left = static_cast<int32_t>(crtcInfo->x);
            modes.display.bounds.top = static_cast<int32_t>(crtcInfo->y);
            modes.display.bounds.right = modes.display.bounds.left + static_cast<int32_t>(crtcInfo->width);
            modes.display.bounds.bottom = modes.display.bounds.top + static_cast<int32_t>(crtcInfo->height);
            modes.display.workArea = modes.display.bounds;
            ReadWorkArea(display, *crtcInfo, modes.display.workArea);
            modes.display.dpi = ComputeDpi(*crtcInfo, outputInfo);
            modes.display.nativeHandle = reinterpret_cast<void*>(target);
            modes.display.isPrimary = target == static_cast<XID>(XRRGetOutputPrimary(display, root));
            modes.display.name = outputInfo->name != nullptr ? outputInfo->name : "";

            if (crtcInfo->mode != 0u)
            {
                for (int modeIndex = 0; modeIndex < resources->nmode; ++modeIndex)
                {
                    if (resources->modes[modeIndex].id != crtcInfo->mode)
                        continue;
                    const XRRModeInfo& mode = resources->modes[modeIndex];
                    modes.currentMode.width = mode.width;
                    modes.currentMode.height = mode.height;
                    FillRefreshRatio(mode, modes.currentMode);
                    break;
                }
            }
            XRRFreeCrtcInfo(crtcInfo);
        }
    }

    // Every mode this output accepts, left in the server's order as DisplayModes documents: callers run
    // FindClosestResolution instead of re-sorting, so selection cannot disagree between layers.
    for (unsigned int index = 0; index < outputInfo->nmode; ++index)
    {
        const RRMode wanted = outputInfo->modes[index];
        for (int modeIndex = 0; modeIndex < resources->nmode; ++modeIndex)
        {
            if (resources->modes[modeIndex].id != wanted)
                continue;
            const XRRModeInfo& mode = resources->modes[modeIndex];
            NLS::Windowing::Resolution resolution;
            resolution.width = mode.width;
            resolution.height = mode.height;
            FillRefreshRatio(mode, resolution);
            modes.resolutions.push_back(resolution);
            break;
        }
    }

    XRRFreeOutputInfo(outputInfo);
    XRRFreeScreenResources(resources);
#else
    (void)nativeDisplayHandle;
#endif
    return modes;
}

NLS::Windowing::DisplayInfo X11DisplayManager::GetDisplayForWindow(void* nativeWindowHandle) const
{
#if defined(__linux__)
    Display* display = static_cast<Display*>(OpenConnection());
    const Window window = static_cast<Window>(reinterpret_cast<uintptr_t>(nativeWindowHandle));
    if (display == nullptr || window == 0u)
        return {};

    // Read the window's live geometry rather than trusting a remembered position: a window manager can
    // move a window asynchronously, and "which display is this window on" must follow that.
    XWindowAttributes attributes{};
    if (XGetWindowAttributes(display, window, &attributes) == 0 || attributes.screen == nullptr)
        return {};

    // XGetWindowAttributes reports the window's origin relative to its PARENT, so the position is
    // translated to root coordinates before the point lookup. Without this a reparenting window manager
    // (the common case) would put every managed window at its frame's offset and pick the wrong monitor.
    int rootX = 0;
    int rootY = 0;
    Window childReturned = 0u;
    if (XTranslateCoordinates(display, window, attributes.root, 0, 0, &rootX, &rootY, &childReturned) == 0)
    {
        // Translation failed: fall back to the raw attributes rather than returning nothing. They are
        // parent-relative, which is only wrong for reparented windows -- better than no answer at all.
        rootX = attributes.x;
        rootY = attributes.y;
    }

    const int32_t centreX = static_cast<int32_t>(rootX) + attributes.width / 2;
    const int32_t centreY = static_cast<int32_t>(rootY) + attributes.height / 2;
    return GetDisplayAtPoint(centreX, centreY);
#else
    (void)nativeWindowHandle;
    return {};
#endif
}
} // namespace NLS::Platform
