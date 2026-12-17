#pragma once

#include <cstdint>

namespace NLS::Windowing
{
/**
 * How a window occupies the screen.
 *
 * The four real modes are not interchangeable, and the differences matter:
 *
 *   ExclusiveFullscreen  The display mode itself changes: resolution and refresh rate are handed to
 *                        the driver, which owns the display while the window is up. Everything else
 *                        on screen is unavailable, and an alt-tab can be refused or delayed.
 *                        Requires renderer support (DXGI SetFullscreenState / VK full-screen
 *                        exclusive) that this engine does not have yet, so this mode is declared
 *                        but not yet honoured.
 *
 *   FullscreenWindow     A borderless window covering one monitor, at the desktop's current mode.
 *                        The content is scaled to fit, with black bars when the aspect differs
 *                        (letterbox). No display mode change, so alt-tab is instant.
 *
 *   MaximizedWindow      A decorated window maximized into its monitor's work area. Not
 *                        fullscreen in the display-mode sense; IsModeFullscreen() reports true
 *                        because the window fills the work area.
 *
 *   Windowed             An ordinary decorated window, resizable.
 */
enum class FullscreenMode : int32_t
{
	Invalid = -1,
	ExclusiveFullscreen = 0,
	FullscreenWindow = 1,
	MaximizedWindow = 2,
	Windowed = 3,
};

inline constexpr int32_t kFullscreenModeCount = 4;

/**
 * True for every mode that fills the screen or the work area, false only for Windowed. Invalid
 * counts as fullscreen because most platforms default to it, and treating an unset mode as windowed
 * would silently shrink the window.
 */
inline bool IsModeFullscreen(const FullscreenMode mode)
{
	switch (mode)
	{
	case FullscreenMode::Invalid:
		return true;
	case FullscreenMode::ExclusiveFullscreen:
		return true;
	case FullscreenMode::FullscreenWindow:
		return true;
	case FullscreenMode::MaximizedWindow:
		return true;
	case FullscreenMode::Windowed:
		return false;
	default:
		return false;
	}
}

/**
 * Whether the mode hands the display to the window (as opposed to merely sizing a window over it).
 * Only ExclusiveFullscreen does; a caller that needs to know whether a mode switch can fail on
 * display-mode grounds asks this rather than enumerating the enum.
 */
inline bool IsModeExclusive(const FullscreenMode mode)
{
	return mode == FullscreenMode::ExclusiveFullscreen;
}

} // namespace NLS::Windowing
