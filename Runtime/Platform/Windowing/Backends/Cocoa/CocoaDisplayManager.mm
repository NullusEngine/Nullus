#include "Windowing/Backends/Cocoa/CocoaDisplayManager.h"

#if defined(__APPLE__)
#include "Windowing/Backends/Cocoa/CocoaWindow.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <CoreVideo/CVDisplayLink.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#endif

namespace NLS::Platform
{
#if defined(__APPLE__)
namespace
{
// Modes are filtered to the pixel encoding the engine's swapchain can use.
//
// Without this filter a mode list contains wide-gamut and HDR variants whose encoding a
// plain 32-bit present cannot target, and the fall-back ladder would happily select one
// and then fail to create a swapchain for it.
bool IsSupportedPixelEncoding(CGDisplayModeRef mode)
{
    if (mode == nullptr)
        return false;
    CFStringRef encoding = ::CGDisplayModeCopyPixelEncoding(mode);
    if (encoding == nullptr)
        return false;
    const bool supported = ::CFStringCompare(encoding, CFSTR(IO32BitDirectPixels), 0) == kCFCompareEqualTo;
    ::CFRelease(encoding);
    return supported;
}

// CGDisplayModeGetRefreshRate returns a double and reports 0 for panels where the rate is
// not exposed. When it is 0, a temporary CVDisplayLink reports the nominal period instead.
//
// Returns an exact ratio rather than a rounded integer, because Nullus's Resolution keeps
// numerator/denominator so a 59.94 Hz panel can still select its native mode.
void FillRefreshRatio(const double refreshRate, const CGDirectDisplayID displayID,
    NLS::Windowing::Resolution& out)
{
    out.refreshNumerator = 0u;
    out.refreshDenominator = 0u;

    double rate = refreshRate;
    bool fromDisplayLink = false;
    if (rate <= 0.0)
    {
        // Create the link, read the NOMINAL period (the actual period can be zero while the
        // nominal one is guaranteed to be some ideal value), and release it.
        CVDisplayLinkRef link = nullptr;
        if (::CVDisplayLinkCreateWithCGDisplay(displayID, &link) == kCVReturnSuccess && link != nullptr)
        {
            const CVTime period = ::CVDisplayLinkGetNominalOutputVideoRefreshPeriod(link);
            if ((period.flags & kCVTimeIsIndefinite) == 0 && period.timeValue != 0)
                rate = static_cast<double>(period.timeScale) / static_cast<double>(period.timeValue);
            ::CVDisplayLinkRelease(link);
        }
        fromDisplayLink = true;
    }

    (void)fromDisplayLink;
    if (rate < 1.0 || !std::isfinite(rate))
        return;

    // Express the rate as an integer ratio with a bounded denominator. 1000 covers the common fractional
    // rates (59.94, 23.976, 29.97) exactly enough that SameRefresh comparisons work, while keeping the
    // numerator far inside uint32.
    const uint64_t denominator = 1000ull;
    const uint64_t numerator = static_cast<uint64_t>(std::llround(rate * 1000.0));
    if (numerator == 0ull || numerator > 0xffffffffull)
        return;

    // Reduce by GCD so a mode read back from a settings file compares by the same rational.
    uint64_t gcdA = numerator;
    uint64_t gcdB = denominator;
    while (gcdB != 0ull)
    {
        const uint64_t remainder = gcdA % gcdB;
        gcdA = gcdB;
        gcdB = remainder;
    }
    out.refreshNumerator = static_cast<uint32_t>(gcdA > 1ull ? numerator / gcdA : numerator);
    out.refreshDenominator = static_cast<uint32_t>(gcdA > 1ull ? denominator / gcdA : denominator);
}

// CGDisplayBounds is in POINTS (that is the desktop coordinate space macOS positions windows
// in), while modes are in pixels. Keep currentPointW/H beside currentResPixels so the two
// never mix; here bounds are points and dpi carries the conversion.
NLS::Windowing::MonitorRect BoundsToMonitorRect(const CGRect bounds)
{
    NLS::Windowing::MonitorRect rect;
    // CGDisplayBounds already uses a top-left origin in the global display space, unlike AppKit's
    // bottom-left NSRect, so no flip is needed -- and applying one here would invert every Y value.
    rect.left = static_cast<int32_t>(bounds.origin.x);
    rect.top = static_cast<int32_t>(bounds.origin.y);
    rect.right = rect.left + static_cast<int32_t>(bounds.size.width);
    rect.bottom = rect.top + static_cast<int32_t>(bounds.size.height);
    return rect;
}

// The work area for a display, from the NSScreen that owns it when AppKit knows it.
//
// GetPrimaryMonitorWorkArea (CocoaWindow.mm) uses visibleFrame and flips AppKit's
// bottom-left origin to the engine's top-left convention. The per-display version here
// follows the same rules rather than inventing a second definition.
// second convention: a Dock on the left and a menu bar on top are both legitimate on macOS.
bool TryGetWorkArea(const CGDirectDisplayID displayID, NLS::Windowing::MonitorRect& out)
{
    out = NLS::Windowing::MonitorRect{};
    const CGRect bounds = ::CGDisplayBounds(displayID);

    for (NSScreen* screen in [NSScreen screens])
    {
        // Match the NSScreen to the display by its display ID, not by index: the arrays are not
        // guaranteed to be in the same order, and pairing them by position is how a work area ends up on
        // the wrong monitor.
        NSNumber* screenNumber = [[screen deviceDescription] objectForKey:@"NSScreenNumber"];
        if (screenNumber == nil || static_cast<CGDirectDisplayID>([screenNumber unsignedIntValue]) != displayID)
            continue;

        const NSRect visible = [screen visibleFrame];
        // Convert AppKit's bottom-left, screen-local rectangle into the global top-left space.
        const CGFloat globalBottom = bounds.origin.y + bounds.size.height;
        const int32_t left = static_cast<int32_t>(visible.origin.x);
        const int32_t top = static_cast<int32_t>(globalBottom - visible.origin.y - visible.size.height);
        if (visible.size.width <= 0 || visible.size.height <= 0)
            return false;

        out.left = left;
        out.top = top;
        out.right = left + static_cast<int32_t>(visible.size.width);
        out.bottom = top + static_cast<int32_t>(visible.size.height);
        return true;
    }
    return false;
}

// The user-visible name. DisplayInfo wants one so a settings UI can tell two identical monitors apart;
// CoreGraphics has no name, AppKit does. Absent (a CG-only context) leaves it empty, which DisplayInfo
// documents as acceptable.
std::string TryGetName(const CGDirectDisplayID displayID)
{
    for (NSScreen* screen in [NSScreen screens])
    {
        NSNumber* screenNumber = [[screen deviceDescription] objectForKey:@"NSScreenNumber"];
        if (screenNumber == nil || static_cast<CGDirectDisplayID>([screenNumber unsignedIntValue]) != displayID)
            continue;
        NSString* name = [screen localizedName];
        if (name == nil)
            return {};
        const char* utf8 = [name UTF8String];
        return utf8 != nullptr ? std::string(utf8) : std::string{};
    }
    return {};
}

NLS::Windowing::DisplayInfo MakeDisplayInfo(const CGDirectDisplayID displayID, const bool isPrimary)
{
    NLS::Windowing::DisplayInfo info;
    info.bounds = BoundsToMonitorRect(::CGDisplayBounds(displayID));
    info.workArea = info.bounds;
    TryGetWorkArea(displayID, info.workArea);
    if (!info.workArea.IsValid())
        info.workArea = info.bounds;

    // The points-to-pixels ratio on this display. CGDisplayPixelsWide is in pixels and CGDisplayBounds is
    // in points, so their quotient IS the backing scale -- the same fact [NSScreen backingScaleFactor]
    // reports, derived from CoreGraphics so it works without AppKit too.
    const CGRect bounds = ::CGDisplayBounds(displayID);
    float scale = 1.0f;
    if (bounds.size.width > 0 && bounds.size.height > 0)
    {
        const CGFloat pixelsWide = ::CGDisplayPixelsWide(displayID);
        if (pixelsWide > 0)
            scale = static_cast<float>(pixelsWide) / static_cast<float>(bounds.size.width);
    }
    if (scale < 0.5f || scale > 8.0f)
        scale = 1.0f;
    // DisplayInfo's dpi is in the 96-baseline unit (DpiScale() divides by 96), so the scale is expressed
    // as 96 * backingScale rather than as the raw factor.
    info.dpi = 96.0f * scale;

    info.name = TryGetName(displayID);
    info.nativeHandle = reinterpret_cast<void*>(static_cast<uintptr_t>(displayID));
    info.isPrimary = isPrimary;
    return info;
}

// Enumerates the active displays in the order CoreGraphics reports them.
std::vector<NLS::Windowing::DisplayInfo> EnumerateActiveDisplays()
{
    std::vector<NLS::Windowing::DisplayInfo> result;

    uint32_t count = 0u;
    if (::CGGetActiveDisplayList(0u, nullptr, &count) != kCGErrorSuccess || count == 0u)
        return result;

    std::vector<CGDirectDisplayID> ids(count);
    if (::CGGetActiveDisplayList(count, ids.data(), &count) != kCGErrorSuccess)
        return result;
    ids.resize(count);

    const CGDirectDisplayID primary = ::CGMainDisplayID();
    result.reserve(ids.size());
    for (const CGDirectDisplayID id : ids)
        result.push_back(MakeDisplayInfo(id, id == primary));

    // DisplayInfo's contract wants exactly one primary. CGMainDisplayID should always be in the active
    // list, but a mirrored configuration can leave it out; the first display then takes the role so no
    // caller has to handle "none of them" separately.
    bool anyPrimary = false;
    for (const auto& info : result)
        anyPrimary = anyPrimary || info.isPrimary;
    if (!anyPrimary && !result.empty())
        result.front().isPrimary = true;
    return result;
}
} // namespace
#endif

std::vector<NLS::Windowing::DisplayInfo> CocoaDisplayManager::EnumerateDisplays() const
{
#if defined(__APPLE__)
    return EnumerateActiveDisplays();
#else
    return {};
#endif
}

NLS::Windowing::MonitorRect CocoaDisplayManager::GetVirtualDesktopBounds() const
{
#if defined(__APPLE__)
    // The union of every monitor's rectangle, which is what the Windows and X11 backends report.
    const std::vector<NLS::Windowing::DisplayInfo> displays = EnumerateActiveDisplays();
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

NLS::Windowing::DisplayInfo CocoaDisplayManager::GetDisplayAtPoint(const int32_t x, const int32_t y) const
{
#if defined(__APPLE__)
    for (const auto& info : EnumerateActiveDisplays())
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

NLS::Windowing::DisplayModes CocoaDisplayManager::QueryDisplayModes(void* nativeDisplayHandle) const
{
    NLS::Windowing::DisplayModes modes;
#if defined(__APPLE__)
    // The caller's display, or the main display when it passes null -- the same convention the X11
    // backend uses. An unknown handle yields an empty list rather than another monitor's modes.
    //
    // The null case is handled here; a handle that resolves to display 0 needs no special case,
    // because CGDisplayCopyAllDisplayModes on an inactive display simply returns no list and the
    // function reports empty. (An earlier draft compared against kCGNullDirectDisplay, a constant not
    // confirmed to exist outside a macOS SDK -- this machine has none, so unconfirmed symbols are
    // removed rather than shipped.)
    const CGDirectDisplayID display = nativeDisplayHandle != nullptr
        ? static_cast<CGDirectDisplayID>(reinterpret_cast<uintptr_t>(nativeDisplayHandle))
        : ::CGMainDisplayID();

    modes.display = MakeDisplayInfo(display, display == ::CGMainDisplayID());

    // The current mode, which DisplayModes keeps separate from the list because a third-party app can
    // have programmed something the desktop's own bookkeeping does not reflect.
    if (CGDisplayModeRef current = ::CGDisplayCopyDisplayMode(display))
    {
        NLS::Windowing::Resolution resolution;
        resolution.width = static_cast<uint32_t>(::CGDisplayModeGetPixelWidth(current));
        resolution.height = static_cast<uint32_t>(::CGDisplayModeGetPixelHeight(current));
        FillRefreshRatio(::CGDisplayModeGetRefreshRate(current), display, resolution);
        modes.currentMode = resolution;
        ::CGDisplayModeRelease(current);
    }

    // Every mode the display accepts, in the server's order. DisplayModes documents that callers run
    // FindClosestResolution rather than re-sorting, so the three backends cannot disagree about selection.
    if (CFArrayRef modeList = ::CGDisplayCopyAllDisplayModes(display, nullptr))
    {
        const CFIndex modeCount = ::CFArrayGetCount(modeList);
        modes.resolutions.reserve(static_cast<size_t>(modeCount));
        for (CFIndex index = 0; index < modeCount; ++index)
        {
            CGDisplayModeRef mode = static_cast<CGDisplayModeRef>(
                const_cast<void*>(::CFArrayGetValueAtIndex(modeList, index)));
            if (!IsSupportedPixelEncoding(mode))
                continue;

            NLS::Windowing::Resolution resolution;
            resolution.width = static_cast<uint32_t>(::CGDisplayModeGetPixelWidth(mode));
            resolution.height = static_cast<uint32_t>(::CGDisplayModeGetPixelHeight(mode));
            FillRefreshRatio(::CGDisplayModeGetRefreshRate(mode), display, resolution);
            if (resolution.IsValid())
                modes.resolutions.push_back(resolution);
        }
        ::CFRelease(modeList);
    }
#else
    (void)nativeDisplayHandle;
#endif
    return modes;
}

NLS::Windowing::DisplayInfo CocoaDisplayManager::GetDisplayForWindow(void* nativeWindowHandle) const
{
#if defined(__APPLE__)
    if (nativeWindowHandle == nullptr)
        return {};

    // The handle is the content NSView the renderer attaches its CAMetalLayer to (CocoaWindow.h:125-127).
    // Ascending to the window and reading its frame is what tells us which screen it is on: a window can
    // be dragged between displays, and the answer must follow that rather than a remembered position.
    NSView* view = (__bridge NSView*)nativeWindowHandle;
    NSWindow* window = [view window];
    if (window == nil)
        return {};

    NSScreen* screen = [window screen];
    if (screen == nil)
        return {};
    NSNumber* screenNumber = [[screen deviceDescription] objectForKey:@"NSScreenNumber"];
    if (screenNumber == nil)
        return {};

    const CGDirectDisplayID display = static_cast<CGDirectDisplayID>([screenNumber unsignedIntValue]);
    return MakeDisplayInfo(display, display == ::CGMainDisplayID());
#else
    (void)nativeWindowHandle;
    return {};
#endif
}
} // namespace NLS::Platform
