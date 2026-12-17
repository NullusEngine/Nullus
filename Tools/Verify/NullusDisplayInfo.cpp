// Stage 1 acceptance: print every display and its resolutions so
// the numbers can be compared against Windows' display settings.
//
// Read-only by design: it enumerates and prints, and changes no display state. The acceptance item is
// about the values being right, not about applying them, and a tool that switched modes could not be
// run casually on a developer machine.
//
// Exit code 0 when at least one display was found, 1 when none -- so a headless run fails rather than
// reporting success vacuously.

#include <Platform/Windowing/Backends/Win32/Win32DisplayManager.h>
#include <Platform/Windowing/DisplayManager.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
std::string FormatRefresh(const NLS::Windowing::Resolution& mode)
{
    const uint32_t hz = mode.RefreshRateHz();
    return hz == 0u ? std::string("<unknown Hz>") : std::to_string(hz) + " Hz";
}

const char* kSeparator = "---------------------------------------------------------------";
}

int main()
{
    NLS::Platform::Win32DisplayManager manager;

    const std::vector<NLS::Windowing::DisplayInfo> displays = manager.EnumerateDisplays();
    if (displays.empty())
    {
        std::printf("no displays reported by the platform\n");
        return 1;
    }

    const NLS::Windowing::MonitorRect desktop = manager.GetVirtualDesktopBounds();

    std::printf("%s\n", kSeparator);
    std::printf("virtual desktop: %d,%d %dx%d\n", desktop.left, desktop.top,
        desktop.Width(), desktop.Height());
    std::printf("displays: %zu\n", displays.size());
    std::printf("%s\n", kSeparator);

    int index = 0;
    for (const NLS::Windowing::DisplayInfo& display : displays)
    {
        // DpiScale is the ratio a UI multiplies logical sizes by; printing both keeps the raw value
        // visible so a disagreement with Windows' "scale %" can be diagnosed.
        const float scale = display.DpiScale();
        std::printf("\n[%d] %s%s\n", index,
            display.name.empty() ? "<unnamed>" : display.name.c_str(),
            display.isPrimary ? "  (primary)" : "");
        std::printf("    dpi        : %.0f (scale %.2f / %d%%)\n", display.dpi, scale,
            static_cast<int>(std::lround(scale * 100.0f)));
        std::printf("    bounds     : %d,%d  %dx%d\n",
            display.bounds.left, display.bounds.top, display.bounds.Width(), display.bounds.Height());
        std::printf("    work area  : %d,%d  %dx%d\n",
            display.workArea.left, display.workArea.top,
            display.workArea.Width(), display.workArea.Height());
        std::printf("    native     : %p\n", display.nativeHandle);

        const NLS::Windowing::DisplayModes modes = manager.QueryDisplayModes(display.nativeHandle);
        std::printf("    current mode: %ux%u @ %s\n", modes.currentMode.width,
            modes.currentMode.height, FormatRefresh(modes.currentMode).c_str());
        std::printf("    modes      : %zu\n", modes.resolutions.size());

        for (const NLS::Windowing::Resolution& mode : modes.resolutions)
        {
            const bool isCurrent = mode.width == modes.currentMode.width &&
                mode.height == modes.currentMode.height &&
                mode.SameRefresh(modes.currentMode);
            std::printf("        %ux%u @ %-9s%s\n", mode.width, mode.height,
                FormatRefresh(mode).c_str(), isCurrent ? "  <- current" : "");
        }
        ++index;
    }

    std::printf("\n%s\n", kSeparator);
    std::printf("Compare the bounds/work area/scale above against Windows' display settings.\n");
    return 0;
}
