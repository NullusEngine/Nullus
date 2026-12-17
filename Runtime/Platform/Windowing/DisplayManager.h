#pragma once

#include <string>
#include <vector>

#include "PlatformDef.h"
#include "Windowing/Settings/Resolution.h"

namespace NLS::Windowing
{
/**
 * One monitor as the platform reports it.
 *
 * `bounds` is the full monitor rectangle, `workArea` is the part a decorated window may occupy
 * (taskbar and other appbars excluded). The two differ on almost every real desktop, and a maximized
 * window that used `bounds` would sit under the taskbar -- which is why the work area is queried
 * separately rather than derived.
 *
 * `nativeHandle` is an opaque platform identifier (HMONITOR on Windows, XID on X11, CGDirectDisplayID
 * on macOS) kept for callers that need to hand it back to the platform layer. It is not stable across
 * monitor unplug/replug on every platform, so it must only be used short-lived.
 */
struct DisplayInfo
{
	MonitorRect bounds;
	MonitorRect workArea;

	// Physical DPI of the monitor. 96 is the baseline; 144 is 150%. This is per-monitor, not per
	// system, which is why a window dragged between displays reports a different value.
	float dpi = 96.0f;

	// Platform name, for logging and for a settings UI that has to tell two identical monitors
	// apart. May be empty on platforms that do not expose one.
	std::string name;

	void* nativeHandle = nullptr;

	// True for the monitor the platform considers primary. Exactly one display in a healthy list
	// reports true; a headless system reports none.
	bool isPrimary = false;

	[[nodiscard]] bool IsValid() const { return bounds.IsValid(); }
	[[nodiscard]] float DpiScale() const { return dpi / 96.0f; }
};

/**
 * A display and the modes it accepts.
 *
 * `resolutions` is ordered as the platform reports it, not sorted: callers that need "the best mode
 * for X" run the same selection logic the platform layer uses (FindClosestResolution) rather than
 * re-sorting, so the two cannot disagree.
 */
struct DisplayModes
{
	DisplayInfo display;
	std::vector<Resolution> resolutions;

	// The mode currently programmed on the display, which may differ from the desktop's idea of it
	// after a third-party app changed it.
	Resolution currentMode;
};

/**
 * Platform-agnostic query surface for displays and modes.
 *
 * This is one interface with a per-backend implementation, rather than a cross-platform abstract
 * class plus a platform subclass: the split is an implementation detail and the indirection buys
 * nothing here.
 *
 * The interface is deliberately read-only. Changing a mode is a window operation (it has to move
 * and resize the window, and on exclusive fullscreen it has to recreate the swapchain), so it lives
 * on the window, not here.
 */
class NLS_PLATFORM_API DisplayManager
{
public:
	virtual ~DisplayManager() = default;

	// Every monitor the platform currently reports. Never empty on a working desktop; an empty list
	// means "this backend cannot enumerate" rather than "no monitors".
	virtual std::vector<DisplayInfo> EnumerateDisplays() const = 0;

	// The modes a display accepts, plus its current mode. Empty `resolutions` means the platform
	// would not enumerate them (some remote-desktop and headless configurations refuse).
	virtual DisplayModes QueryDisplayModes(void* nativeDisplayHandle) const = 0;

	// The area enclosing every monitor. Used to clamp a windowed window so it cannot be positioned
	// entirely off-screen.
	virtual MonitorRect GetVirtualDesktopBounds() const = 0;

	// The display a point falls on, for "which monitor is this window on" questions.
	virtual DisplayInfo GetDisplayAtPoint(int32_t x, int32_t y) const = 0;

	// The display a window currently sits on. Takes the window's native handle, not its rect,
	// because the platform's own answer (MonitorFromWindow) accounts for the window's visibility
	// and z-order in ways a rect lookup cannot.
	virtual DisplayInfo GetDisplayForWindow(void* nativeWindowHandle) const = 0;

	// --- selection helpers ---------------------------------------------------------------------
	//
	// These are pure functions of the inputs, defined here rather than per backend, so every
	// platform picks the same mode for the same request. Keeping them here is what stops each
	// backend from growing its own subtly different copy.

	// The mode closest to `width`x`height` that the list contains, by area. When nothing is usable
	// returns the first valid entry, or an invalid Resolution for an empty list.
	static Resolution FindClosestResolution(const std::vector<Resolution>& modes,
		uint32_t width, uint32_t height);

	// The mode with the highest refresh rate not above `preferredHz`, so a 144 Hz request on a
	// 60 Hz-only list picks 60 rather than failing. `preferredHz` of 0 means "no preference", which
	// takes the highest available.
	static Resolution FindBestRefresh(const std::vector<Resolution>& modes,
		uint32_t preferredHz);
};

} // namespace NLS::Windowing
