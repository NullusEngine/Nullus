#pragma once
#include "PlatformDef.h"

#include <cstdint>

namespace NLS::Platform
{
// S1: the native monitor backend.
//
// What the engine actually asks for
// ---------------------------------
// `Device::GetMonitorSize` and `Device::GetMonitorWorkarea` are the only consumers, and both ask
// only about the PRIMARY display: its pixel size, and the work area that excludes the taskbar. They
// do not enumerate, do not track hot-plug, and do not need per-monitor DPI.
//
// That narrowness is what makes this replaceable without a full display-management backend: two Win32
// queries cover it. Inventing multi-monitor enumeration now would be unused code.

struct MonitorRect
{
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;

    [[nodiscard]] int32_t Width() const { return right - left; }
    [[nodiscard]] int32_t Height() const { return bottom - top; }
    [[nodiscard]] bool IsValid() const { return right > left && bottom > top; }
};

// The primary monitor's full bounds in virtual-screen pixels, including any taskbar area.
//
// Falls back to a 1280x720 rect when the query fails, matching the engine's existing behaviour of
// returning a usable default rather than zero (a zero-sized display would make every layout
// calculation divide by zero). `outUsedFallback` reports when that happened so a caller can log it
// instead of silently rendering at the wrong size.
NLS_PLATFORM_API MonitorRect GetPrimaryMonitorBounds(bool* outUsedFallback = nullptr);

// The primary monitor's work area: its bounds minus the taskbar and any docked app bars.
//
// This is what a maximised window may cover, and it is usually SHORTER than the full bounds --
// reporting the full bounds here would let maximised windows hide behind the taskbar. Same fallback
// behaviour as above.
NLS_PLATFORM_API MonitorRect GetPrimaryMonitorWorkArea(bool* outUsedFallback = nullptr);

// The monitor's refresh rate in Hz, or 0 when it cannot be determined.
//
// 0 rather than a made-up default, because a caller that treats 0 as "unknown" can fall back to
// vsync; a fake 60 would silently pace an uncapped renderer.
NLS_PLATFORM_API int32_t GetPrimaryMonitorRefreshRate();

} // namespace NLS::Platform
