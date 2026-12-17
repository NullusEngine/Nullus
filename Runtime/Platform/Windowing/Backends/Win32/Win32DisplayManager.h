#pragma once

#include "PlatformDef.h"

#include "Windowing/DisplayManager.h"

namespace NLS::Platform
{
/**
 * The Win32 implementation of the display enumeration surface.
 *
 * Everything here is a thin wrapper over GDI: EnumDisplayMonitors for the list, GetMonitorInfoW for
 * the rectangles, EnumDisplaySettingsW for the mode list. The selection helpers live on
 * NLS::Windowing::DisplayManager as static pure functions, so this backend only has to answer "what
 * does Win32 say" and can be tested against a machine with an unusual monitor layout.
 */
class NLS_PLATFORM_API Win32DisplayManager final : public NLS::Windowing::DisplayManager
{
public:
	[[nodiscard]] std::vector<NLS::Windowing::DisplayInfo> EnumerateDisplays() const override;

	[[nodiscard]] NLS::Windowing::DisplayModes QueryDisplayModes(void* nativeDisplayHandle) const override;

	[[nodiscard]] NLS::Windowing::MonitorRect GetVirtualDesktopBounds() const override;

	[[nodiscard]] NLS::Windowing::DisplayInfo GetDisplayAtPoint(int32_t x, int32_t y) const override;

	[[nodiscard]] NLS::Windowing::DisplayInfo GetDisplayForWindow(void* nativeWindowHandle) const override;
};

} // namespace NLS::Platform
