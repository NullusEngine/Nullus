#pragma once
#include "Windowing/DisplayManager.h"
#include "PlatformDef.h"

namespace NLS::Platform
{
/**
 * DisplayManager for X11, driven by XRandR.
 *
 * The Linux counterpart of Win32DisplayManager, and the Nullus form of what The reference implements in

 *
 * Read-only like the interface it implements: DisplayManager.h:70-71 makes mode changes a window
 * operation because they have to move and resize the window, so X11Window owns that half.
 *
 * Every query re-reads the X server rather than caching, matching Win32DisplayManager and avoiding the
 * staleness problem the display-change work already had to solve.
 *
 * On a machine with no display connection (headless CI) every method returns empty data. HasDisplay()
 * (X11Window.h:213) reports that condition; this class never fabricates a monitor.
 */
class NLS_PLATFORM_API X11DisplayManager final : public NLS::Windowing::DisplayManager
{
public:
    X11DisplayManager() = default;
    ~X11DisplayManager() override = default;

    [[nodiscard]] std::vector<NLS::Windowing::DisplayInfo> EnumerateDisplays() const override;
    [[nodiscard]] NLS::Windowing::DisplayModes QueryDisplayModes(void* nativeDisplayHandle) const override;
    [[nodiscard]] NLS::Windowing::MonitorRect GetVirtualDesktopBounds() const override;
    [[nodiscard]] NLS::Windowing::DisplayInfo GetDisplayAtPoint(int32_t x, int32_t y) const override;
    [[nodiscard]] NLS::Windowing::DisplayInfo GetDisplayForWindow(void* nativeWindowHandle) const override;
};
} // namespace NLS::Platform
