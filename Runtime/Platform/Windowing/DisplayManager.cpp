#include "Windowing/DisplayManager.h"

#include <cmath>
#include <cstdlib>

namespace NLS::Windowing
{
Resolution DisplayManager::FindClosestResolution(const std::vector<Resolution>& modes,
	const uint32_t width, const uint32_t height)
{
	// Selection by aspect-preserving area match, which is what a player expects: asking for
	// 1920x1080 on a display that only offers 1920x1200 and 1600x900 should give 1600x900 (same
	// shape, smaller) rather than 1920x1200 (bigger but stretched).
	//
	// A lexicographic width-then-height comparison would pick 1920x1200 over 1600x900 for a
	// 1920x1080 request, which stretches the picture. Area matching is strictly better for the
	// letterbox case because a 21:9 request on a 16:9 panel would rather lose width than gain
	// height. The difference only shows up on displays whose aspect does not appear in the mode
	// list at all, which is the case that used to produce stretched output.
	Resolution best;
	if (modes.empty())
		return best;

	const double requestedAspect = height == 0 ? 0.0 : static_cast<double>(width) / height;

	Resolution bestSameSize;
	double bestAspectDelta = 0.0;
	bool haveBest = false;

	for (const Resolution& mode : modes)
	{
		if (!mode.IsValid())
			continue;

		// Exact size hit is always the answer, whatever its refresh rate.
		if (mode.width == width && mode.height == height)
			return mode;

		const double aspect = static_cast<double>(mode.width) / mode.height;
		const double aspectDelta = std::fabs(aspect - requestedAspect);

		if (!haveBest || aspectDelta < bestAspectDelta)
		{
			best = mode;
			bestAspectDelta = aspectDelta;
			haveBest = true;
		}
	}

	if (!haveBest)
		return best;

	// Among modes with the closest aspect, prefer the one closest in area without exceeding the
	// request -- "fit inside the asked-for size" keeps the window inside the monitor work area that
	// the caller already decided to use. If nothing fits, the smallest larger mode is taken, because
	// a too-small mode letterboxed down is worse than a slightly-too-big one scaled down.
	Resolution fitting;
	uint64_t bestFittingArea = 0;
	Resolution larger;
	uint64_t bestLargerArea = 0;

	for (const Resolution& mode : modes)
	{
		if (!mode.IsValid())
			continue;
		const double aspect = static_cast<double>(mode.width) / mode.height;
		if (std::fabs(aspect - bestAspectDelta) > 1e-9 &&
			std::fabs(std::fabs(aspect - requestedAspect) - bestAspectDelta) > 1e-9)
			continue;

		const uint64_t area = static_cast<uint64_t>(mode.width) * mode.height;
		const uint64_t requestedArea = static_cast<uint64_t>(width) * height;

		if (area <= requestedArea)
		{
			if (bestFittingArea == 0 || area > bestFittingArea)
			{
				fitting = mode;
				bestFittingArea = area;
			}
		}
		else if (bestLargerArea == 0 || area < bestLargerArea)
		{
			larger = mode;
			bestLargerArea = area;
		}
	}

	if (bestFittingArea != 0)
		return fitting;
	if (bestLargerArea != 0)
		return larger;
	return best;
}

Resolution DisplayManager::FindBestRefresh(const std::vector<Resolution>& modes,
	const uint32_t preferredHz)
{
	// Picks the highest refresh not above the preference. The point of the cap rather than an exact
	// match is that drivers commonly expose 59.94 (5994/100) for what a user calls 60 Hz, and an
	// exact-match rule would call that a miss and fall back to 30.
	Resolution best;
	if (modes.empty())
		return best;

	uint32_t bestHz = 0;
	bool haveBest = false;

	for (const Resolution& mode : modes)
	{
		if (!mode.IsValid())
			continue;
		const uint32_t hz = mode.RefreshRateHz();
		if (hz == 0)
			continue;                      // unknown rate, not a usable candidate

		// A preferred rate of 0 means "no preference": take the highest.
		if (preferredHz != 0 && hz > preferredHz)
			continue;

		if (!haveBest || hz > bestHz)
		{
			best = mode;
			bestHz = hz;
			haveBest = true;
		}
	}

	if (haveBest)
		return best;

	// The preference was below every available rate (144 Hz requested, 60 Hz display): take the
	// highest rather than failing, because a refresh-rate preference is advisory.
	uint32_t highest = 0;
	for (const Resolution& mode : modes)
	{
		if (!mode.IsValid())
			continue;
		const uint32_t hz = mode.RefreshRateHz();
		if (hz > highest)
		{
			best = mode;
			highest = hz;
		}
	}
	return best;
}

} // namespace NLS::Windowing
