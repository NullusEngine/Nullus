#include "Win32DisplayManager.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <windowsx.h>     // GET_X_LPARAM etc., needed by GetDisplayAtPoint's callers' conventions

#include <unordered_map>
#include <vector>

namespace NLS::Platform
{
namespace
{
using NLS::Windowing::DisplayInfo;
using NLS::Windowing::DisplayModes;
using NLS::Windowing::MonitorRect;
using NLS::Windowing::Resolution;

MonitorRect ToMonitorRect(const RECT& rect)
{
	MonitorRect out;
	out.left = rect.left;
	out.top = rect.top;
	out.right = rect.right;
	out.bottom = rect.bottom;
	return out;
}

// The device name is a wide string; DisplayInfo carries UTF-8 so the consumer does not have to know
// the platform's character type. MONITORINFOEXW's szDevice is a fixed-size buffer of ASCII-ish
// device paths (\\.\DISPLAY1), so a straight narrowing copy is sufficient and avoids pulling in the
// full conversion helper for a value that is never localised.
std::string NarrowDeviceName(const wchar_t* wide, const size_t capacity)
{
	std::string result;
	result.reserve(capacity);
	for (size_t index = 0; index < capacity && wide[index] != L'\0'; ++index)
	{
		const wchar_t character = wide[index];
		// Device names are printable ASCII. Anything outside that range would be a sign of an
		// unexpected platform name, which is better represented as '?' than as UB on a cast.
		result.push_back(character >= 0x20 && character < 0x7f
			? static_cast<char>(character)
			: '?');
	}
	return result;
}

// The DPI of a monitor, independent of the process's awareness mode.
//
// GetDpiForMonitor lives in shcore and needs Windows 8.1; GetDpiForWindow only works once a window
// exists on that monitor. Neither is usable before a window is created, which is when the mode list
// is needed. Falling back to 96 (the baseline) reports "unknown" as "unscaled" rather than failing,
// and the window's own QueryState reads the real value once it exists.
float QueryMonitorDpi(const HMONITOR monitor)
{
	// The DPI_AWARENESS_CONTEXT approach: ask the monitor directly. Loaded lazily so the DLL is not
	// required on systems where shcore is absent.
	using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

	static GetDpiForMonitorFn getDpiForMonitor = []() -> GetDpiForMonitorFn
	{
		HMODULE shcore = LoadLibraryW(L"shcore.dll");
		if (shcore == nullptr)
			return nullptr;
		return reinterpret_cast<GetDpiForMonitorFn>(
			GetProcAddress(shcore, "GetDpiForMonitor"));
	}();

	if (getDpiForMonitor != nullptr)
	{
		UINT dpiX = 96;
		UINT dpiY = 96;
		// MDT_EFFECTIVE_DPI (0): the value the OS uses for scaling decisions, which is what a
		// window has to match. MDT_RAW_DPI would report the panel's physical density instead.
		if (SUCCEEDED(getDpiForMonitor(monitor, 0, &dpiX, &dpiY)))
			return static_cast<float>(dpiX);
	}
	return 96.0f;
}

struct EnumContext
{
	std::vector<DisplayInfo>* out = nullptr;
	HMONITOR primary = nullptr;
};

BOOL CALLBACK EnumerateOneMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data)
{
	auto* context = reinterpret_cast<EnumContext*>(data);

	MONITORINFOEXW info{};
	info.cbSize = sizeof(info);
	if (GetMonitorInfoW(monitor, &info) == FALSE)
		return TRUE;                    // skip it, keep enumerating: one bad monitor must not hide others

	DisplayInfo display;
	display.bounds = ToMonitorRect(info.rcMonitor);
	display.workArea = ToMonitorRect(info.rcWork);
	display.dpi = QueryMonitorDpi(monitor);
	display.nativeHandle = monitor;
	// MONITORINFOF_PRIMARY is the OS's own answer. Comparing against a remembered handle would be
	// wrong when the primary is unplugged and another monitor promoted mid-session.
	display.isPrimary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;

	// Keep the device name: it is what EnumDisplaySettings needs to enumerate that monitor's modes,
	// and it is the only human-readable identifier Win32 offers.
	display.name = NarrowDeviceName(info.szDevice, _countof(info.szDevice));

	context->out->push_back(std::move(display));
	return TRUE;
}

// Converts a Win32 DEVMODEW frequency into the rational form Resolution carries.
//
// GDI only reports an integer Hz. There is no exact numerator/denominator available through
// EnumDisplaySettings, so the rational is filled as hz/1 and RefreshRateHz() rounds back to the same
// integer. DXGI can report the true ratio, but that needs a DXGI factory and a display handle, which
// is a heavier dependency than a mode list warrants; the integer is what a settings UI shows anyway.
void FillRefresh(const DEVMODEW& mode, Resolution& out)
{
	const DWORD hz = mode.dmDisplayFrequency;
	// dmDisplayFrequency is 0 when the mode does not specify one, and 1 for "hardware default";
	// both mean "no usable value" rather than a real 0 or 1 Hz mode.
	if (hz <= 1 || hz == 0xFFFFFFFF)
	{
		out.refreshNumerator = 0;
		out.refreshDenominator = 0;
		return;
	}
	out.refreshNumerator = static_cast<uint32_t>(hz);
	out.refreshDenominator = 1;
}
} // namespace

std::vector<DisplayInfo> Win32DisplayManager::EnumerateDisplays() const
{
	std::vector<DisplayInfo> displays;

	EnumContext context;
	context.out = &displays;

	// Passing a null HDC enumerates every monitor. MONITORINFOF_PRIMARY inside the callback decides
	// which one is primary, so no handle is needed up front.
	EnumDisplayMonitors(nullptr, nullptr, &EnumerateOneMonitor,
		reinterpret_cast<LPARAM>(&context));

	return displays;
}

DisplayModes Win32DisplayManager::QueryDisplayModes(void* nativeDisplayHandle) const
{
	DisplayModes result;
	if (nativeDisplayHandle == nullptr)
		return result;

	const HMONITOR monitor = static_cast<HMONITOR>(nativeDisplayHandle);

	MONITORINFOEXW info{};
	info.cbSize = sizeof(info);
	if (GetMonitorInfoW(monitor, &info) == FALSE)
		return result;

	result.display.bounds = ToMonitorRect(info.rcMonitor);
	result.display.workArea = ToMonitorRect(info.rcWork);
	result.display.dpi = QueryMonitorDpi(monitor);
	result.display.nativeHandle = monitor;
	result.display.isPrimary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
	result.display.name = NarrowDeviceName(info.szDevice, _countof(info.szDevice));

	// The current mode first, so a caller that wants "what is programmed now" does not have to
	// search the list.
	DEVMODEW current{};
	current.dmSize = sizeof(current);
	if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &current) != 0)
	{
		result.currentMode.width = current.dmPelsWidth;
		result.currentMode.height = current.dmPelsHeight;
		FillRefresh(current, result.currentMode);
	}

	// Then every mode the display advertises. ENUM_REGISTRY_SETTINGS would report what is stored in
	// the registry as the preferred mode, which is not what is currently programmed -- the two differ
	// after another application changed the mode -- so only the enumerated list is walked here.
	for (uint32_t index = 0;; ++index)
	{
		DEVMODEW mode{};
		mode.dmSize = sizeof(mode);
		if (EnumDisplaySettingsW(info.szDevice, index, &mode) == 0)
			break;

		// 32-bit and 8-bit modes are the same resolution; a settings UI wants one entry per
		// resolution/refresh pair, so only the 32bpp pass is kept. Everything the engine can create a
		// swapchain in is 32bpp anyway.
		if (mode.dmBitsPerPel != 32)
			continue;

		Resolution resolution;
		resolution.width = mode.dmPelsWidth;
		resolution.height = mode.dmPelsHeight;
		FillRefresh(mode, resolution);

		// GDI enumerates duplicates (one per bpp, and sometimes per orientation). Only the first
		// occurrence of a size/refresh pair is kept, so the list matches what a settings UI shows.
		bool alreadyPresent = false;
		for (const Resolution& existing : result.resolutions)
		{
			if (existing.SameSize(resolution) && existing.SameRefresh(resolution))
			{
				alreadyPresent = true;
				break;
			}
		}
		if (!alreadyPresent)
			result.resolutions.push_back(resolution);
	}

	return result;
}

MonitorRect Win32DisplayManager::GetVirtualDesktopBounds() const
{
	// The four SM_ queries rather than an EnumDisplayMonitors union: they are what Windows uses for
	// its own window clamping, and they report the same values without walking the monitor list.
	MonitorRect bounds;
	bounds.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
	bounds.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
	bounds.right = bounds.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
	bounds.bottom = bounds.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
	return bounds;
}

DisplayInfo Win32DisplayManager::GetDisplayAtPoint(const int32_t x, const int32_t y) const
{
	POINT point{ static_cast<LONG>(x), static_cast<LONG>(y) };
	// MONITOR_DEFAULTTONEAREST returns the closest monitor even when the point is outside every
	// one, which is what "which monitor would a window here land on" needs.
	HMONITOR monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);

	DisplayInfo display;
	if (monitor == nullptr)
		return display;

	MONITORINFOEXW info{};
	info.cbSize = sizeof(info);
	if (GetMonitorInfoW(monitor, &info) == FALSE)
		return display;

	display.bounds = ToMonitorRect(info.rcMonitor);
	display.workArea = ToMonitorRect(info.rcWork);
	display.dpi = QueryMonitorDpi(monitor);
	display.nativeHandle = monitor;
	display.isPrimary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
	display.name = NarrowDeviceName(info.szDevice, _countof(info.szDevice));
	return display;
}

DisplayInfo Win32DisplayManager::GetDisplayForWindow(void* nativeWindowHandle) const
{
	DisplayInfo display;
	if (nativeWindowHandle == nullptr)
		return display;

	// MonitorFromWindow rather than MonitorFromRect of the window rect: the OS associates a window
	// with a monitor already, and that association accounts for z-order and which monitor actually
	// owns the pixels. A rect lookup would pick the monitor with the largest overlap, which differs
	// for a window straddling two screens.
	HMONITOR monitor = MonitorFromWindow(static_cast<HWND>(nativeWindowHandle),
		MONITOR_DEFAULTTONEAREST);
	if (monitor == nullptr)
		return display;

	MONITORINFOEXW info{};
	info.cbSize = sizeof(info);
	if (GetMonitorInfoW(monitor, &info) == FALSE)
		return display;

	display.bounds = ToMonitorRect(info.rcMonitor);
	display.workArea = ToMonitorRect(info.rcWork);
	display.dpi = QueryMonitorDpi(monitor);
	display.nativeHandle = monitor;
	display.isPrimary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
	display.name = NarrowDeviceName(info.szDevice, _countof(info.szDevice));
	return display;
}

} // namespace NLS::Platform
