#include "Win32Monitor.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace NLS::Platform
{
namespace
{
// The engine's own fallback size; kept identical to what Device.cpp already used so the behaviour
// does not change when the monitor query fails.
constexpr int32_t kFallbackWidth = 1280;
constexpr int32_t kFallbackHeight = 720;

MonitorRect MakeFallback()
{
    MonitorRect rect;
    rect.right = kFallbackWidth;
    rect.bottom = kFallbackHeight;
    return rect;
}

void NoteFallback(const bool used, bool* outUsedFallback)
{
    if (outUsedFallback != nullptr)
        *outUsedFallback = used;
}
}

MonitorRect GetPrimaryMonitorBounds(bool* outUsedFallback)
{
    // SPI_GETWORKAREA covers the work area only; the full bounds need the monitor handle. Using
    // MonitorFromPoint(0,0) is not equivalent -- the origin is not necessarily on the primary
    // monitor in a multi-monitor arrangement -- so the primary is obtained explicitly.
    POINT origin{ 0, 0 };
    // MONITOR_DEFAULTTOPRIMARY resolves to the primary monitor regardless of where the point is,
    // which is what "primary" means here.
    HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    if (monitor == nullptr)
    {
        NoteFallback(true, outUsedFallback);
        return MakeFallback();
    }

    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info) == FALSE)
    {
        NoteFallback(true, outUsedFallback);
        return MakeFallback();
    }

    MonitorRect rect;
    rect.left = info.rcMonitor.left;
    rect.top = info.rcMonitor.top;
    rect.right = info.rcMonitor.right;
    rect.bottom = info.rcMonitor.bottom;

    // A driver reporting a zero-area monitor would be a bug worth surfacing as the fallback rather
    // than propagating a zero size into every layout calculation.
    if (!rect.IsValid())
    {
        NoteFallback(true, outUsedFallback);
        return MakeFallback();
    }

    NoteFallback(false, outUsedFallback);
    return rect;
}

MonitorRect GetPrimaryMonitorWorkArea(bool* outUsedFallback)
{
    // GetMonitorInfoW carries both rectangles in one call, so the work area comes from the same
    // source as the full bounds and they cannot disagree.
    POINT origin{ 0, 0 };
    HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    if (monitor == nullptr)
    {
        NoteFallback(true, outUsedFallback);
        return MakeFallback();
    }

    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info) == FALSE)
    {
        NoteFallback(true, outUsedFallback);
        return MakeFallback();
    }

    MonitorRect rect;
    rect.left = info.rcWork.left;
    rect.top = info.rcWork.top;
    rect.right = info.rcWork.right;
    rect.bottom = info.rcWork.bottom;

    if (!rect.IsValid())
    {
        NoteFallback(true, outUsedFallback);
        return MakeFallback();
    }

    NoteFallback(false, outUsedFallback);
    return rect;
}

int32_t GetPrimaryMonitorRefreshRate()
{
    POINT origin{ 0, 0 };
    HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    if (monitor == nullptr)
        return 0;

    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info) == FALSE)
        return 0;

    // DEVMODE for the specific display device. The device name comes from MONITORINFOEXW, which is
    // why that structure is used rather than MONITORINFO.
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) == FALSE)
        return 0;

    // dmDisplayFrequency == 0 is what Windows reports for "hardware default", and 1 for some
    // virtual/headless adapters. Both mean "not a real refresh rate", so report unknown rather than
    // a number that would mis-pace the renderer.
    if (mode.dmDisplayFrequency <= 1u)
        return 0;

    return static_cast<int32_t>(mode.dmDisplayFrequency);
}

} // namespace NLS::Platform
