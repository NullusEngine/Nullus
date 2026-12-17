#pragma once

#include <cstdint>

#include "PlatformDef.h"
#include "Windowing/Settings/Resolution.h"

namespace NLS::Windowing
{
/**
 * Where the rendered image sits inside a fullscreen window, and how to map input coordinates back
 * to it.
 *
 * Why this exists
 * ---------------
 * A borderless fullscreen window covers the whole monitor, but the renderer is asked for the
 * game's resolution, which rarely matches the desktop's aspect. The two ways to reconcile them are
 * to stretch (wrong: circles become ellipses) or to keep the aspect and fill the remainder with
 * bars. This type describes the latter.
 *
 * `imageRect` is in the window's client coordinates: the area the picture occupies. The bars are
 * everything outside it.
 *
 * `scaleX/scaleY` convert CLIENT coordinates into the resolution's coordinates. They are not both
 * 1.0 unless the resolution fills the client area exactly: a 1920x1080 request drawn on a 1920x1200
 * monitor has scaleY > 1 with a horizontal bar above and below, and a click at client y must be
 * reported at a correspondingly smaller y in resolution space.
 *
 * Geometry: for a 16:9 request on a 16:10 monitor the aspect change is < 1, so the image is
 * letterboxed (bars top and bottom) and only y is scaled with a non-1 factor. For a 4:3 request on
 * that same monitor the change is > 1, giving pillarbox (bars left and right) and x scaling.
 */
struct NLS_PLATFORM_API Letterbox
{
	// Client-space rectangle the image occupies. left/top can be non-zero and the others are
	// exclusive, matching the convention MonitorRect uses.
	MonitorRect imageRect;

	// Multipliers from client coordinates to resolution coordinates. Positive and finite; 1.0 when
	// no scaling is needed.
	float scaleX = 1.0f;
	float scaleY = 1.0f;

	// The client area the letterbox was computed for. Stored rather than passed around, so
	// IsIdentity can answer "does the image fill the area" from the struct alone.
	uint32_t clientWidth = 0u;
	uint32_t clientHeight = 0u;

	// True when the image fills the client area exactly: no bars and no scaling.
	//
	// Both conditions are required. A letterboxed window whose image happens to be drawn 1:1 still
	// needs its bar offset applied to input, so reporting identity there would make every click
	// land rows off.
	[[nodiscard]] bool IsIdentity() const
	{
		if (scaleX != 1.0f || scaleY != 1.0f)
			return false;
		return imageRect.left == 0 && imageRect.top == 0
			&& imageRect.Width() == static_cast<int32_t>(clientWidth)
			&& imageRect.Height() == static_cast<int32_t>(clientHeight);
	}

	/**
	 * Compute the letterbox for a resolution drawn into a client area.
	 *
	 * Both sizes must be non-zero; a degenerate client rect returns an empty (invalid) imageRect
	 * rather than dividing by zero, which a caller can detect through imageRect.IsValid().
	 */
	static Letterbox Compute(const Resolution& resolution, uint32_t clientWidth, uint32_t clientHeight);

	/**
	 * Map a client-space point into resolution space.
	 *
	 * Points inside the bars are clamped to the image edge rather than reported as negative: a click
	 * on the letterbox bar is not a click "off the game", so it lands on the nearest game pixel. This
	 * matches what a player expects from a 4:3 game shown on a wide screen.
	 */
	[[nodiscard]] void MapClientPointToResolution(int32_t clientX, int32_t clientY,
		int32_t& outX, int32_t& outY) const;
};

} // namespace NLS::Windowing
