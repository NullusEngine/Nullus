#include "Windowing/ScreenState.h"

// Each backend header exists only on its own platform (the directories are excluded elsewhere), so the
// includes are conditional and the dispatch below has exactly one live branch.
#if defined(_WIN32)
#include "Windowing/Backends/Win32/Win32DisplayManager.h"
#elif defined(__linux__)
#include "Windowing/Backends/X11/X11DisplayManager.h"
#elif defined(__APPLE__)
#include "Windowing/Backends/Cocoa/CocoaDisplayManager.h"
#endif

#include <vector>

namespace NLS::Platform
{
namespace ScreenState
{
namespace
{
// The platform's display manager type. A type alias rather than a runtime switch, because exactly one
// backend exists per build: the other headers are not even compiled here.
#if defined(_WIN32)
using PlatformDisplayManagerType = NLS::Platform::Win32DisplayManager;
#elif defined(__linux__)
using PlatformDisplayManagerType = NLS::Platform::X11DisplayManager;
#elif defined(__APPLE__)
using PlatformDisplayManagerType = NLS::Platform::CocoaDisplayManager;
#else
using PlatformDisplayManagerType = NLS::Windowing::DisplayManager;
#endif

// A manager per call rather than a cached one: every backend re-reads the display server, so caching
// would turn a cheap query into a lifetime question for no gain.
PlatformDisplayManagerType MakePlatformDisplayManager()
{
    return PlatformDisplayManagerType{};
}
} // namespace

NLS::Windowing::Resolution GetSystemResolution(void* nativeDisplayHandle)
{
    const PlatformDisplayManagerType manager = MakePlatformDisplayManager();

    // With no handle the caller wants the display it is currently on, which the platform manager can
    // only answer through a window -- so the primary display is used, the same fallback as "monitor for the
    // main window" fallback shape.
    if (nativeDisplayHandle == nullptr)
    {
        const std::vector<NLS::Windowing::DisplayInfo> displays = manager.EnumerateDisplays();
        if (displays.empty())
            return {};
        const NLS::Windowing::DisplayInfo* primary = &displays.front();
        for (const auto& info : displays)
        {
            if (info.isPrimary)
            {
                primary = &info;
                break;
            }
        }
        const NLS::Windowing::DisplayModes modes = manager.QueryDisplayModes(primary->nativeHandle);
        return modes.currentMode;
    }

    // The DESKTOP mode of that display, which is what DisplayModes::currentMode reports: the mode the OS
    // has programmed, independent of what the application requested.
    const NLS::Windowing::DisplayModes modes = manager.QueryDisplayModes(nativeDisplayHandle);
    return modes.currentMode;
}

bool IsMultiDisplayEnabled()
{
    const PlatformDisplayManagerType manager = MakePlatformDisplayManager();
    // More than one ACTIVE display. EnumerateDisplays already skips outputs a window cannot be placed on
    // (disconnected ones on X11), so a raw count is the OS condition the caller is asking about.
    return manager.EnumerateDisplays().size() > 1u;
}

int GetScreenTimeout()
{
    // -1 == never sleep (kNeverSleep), which is the desktop behaviour.
    return -1;
}

void SetScreenTimeout(const int seconds)
{
    // Accepted and ignored: see the header. SetThreadExecutionState would be the mechanism, and it
    // changes machine-wide power behaviour, which is a product decision rather than a window property.
    (void)seconds;
}

ScreenOrientation GetScreenOrientation()
{
    return ScreenOrientation::Unknown;
}

void RequestOrientation(const ScreenOrientation orientation)
{
    // Recording a mobile concept on a platform that has no orientation would be a value nothing reads.
    (void)orientation;
}

bool GetAllowLayeredRendering()
{
    // The desktop answer: the default, with no per-platform override anywhere.
    return true;
}

void SetAllowLayeredRendering(const bool allow)
{
    (void)allow;
}

bool IsStereoscopic()
{
    // The desktop answer is false; the only override is the Metro path.
    return false;
}

bool UpdateResolutionAfterPresent()
{
    // Nullus applies mode changes synchronously and keeps no pending-change flag, so there is nothing to
    // validate. Returning false here would make every resolution request fail.
    return true;
}
} // namespace ScreenState
} // namespace NLS::Platform
