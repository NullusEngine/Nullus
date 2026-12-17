#pragma once
#include "Windowing/DisplayManager.h"
#include "PlatformDef.h"

namespace NLS::Platform
{
/**
 * DisplayManager for macOS, driven by CoreGraphics.
 *
 * The macOS counterpart of Win32DisplayManager and X11DisplayManager.
 * implements in PlatformDependent/OSX/ScreenManagerOSX.cpp.
 *
 * Read-only like the interface: DisplayManager.h:70-71 makes mode changes a window operation, so
 * CocoaWindow owns that half.
 *
 * IMPORTANT -- verification status: this implementation has NOT been compiled or run. It was written on a
 * Windows machine with no macOS toolchain and no Cocoa SDK, so it is unverified code. Treat it as a
 * reviewed draft, not as tested behaviour; the macOS CI job (build.yml, Build MacOS) or a real Mac is what would
 * turn it into verified code.
 *
 * Coordinate spaces, which differ from the other backends and are worth knowing before reading a value:
 *   * bounds / workArea are in POINTS, because that is the unit macOS positions windows in and what
 *     CocoaWindow's GetPrimaryMonitorBounds already reports.
 *   * resolutions are in PIXELS, because that is what a swapchain configures.
 *   * dpi carries the points-to-pixels scale, so the two spaces stay convertible.
 *
 * Every query re-reads the display server rather than caching, matching the other backends: cached
 * per-display state going stale is a problem this codebase has already had to solve once.
 */
class NLS_PLATFORM_API CocoaDisplayManager final : public NLS::Windowing::DisplayManager
{
public:
    CocoaDisplayManager() = default;
    ~CocoaDisplayManager() override = default;

    [[nodiscard]] std::vector<NLS::Windowing::DisplayInfo> EnumerateDisplays() const override;
    [[nodiscard]] NLS::Windowing::DisplayModes QueryDisplayModes(void* nativeDisplayHandle) const override;
    [[nodiscard]] NLS::Windowing::MonitorRect GetVirtualDesktopBounds() const override;
    [[nodiscard]] NLS::Windowing::DisplayInfo GetDisplayAtPoint(int32_t x, int32_t y) const override;
    [[nodiscard]] NLS::Windowing::DisplayInfo GetDisplayForWindow(void* nativeWindowHandle) const override;
};
} // namespace NLS::Platform
