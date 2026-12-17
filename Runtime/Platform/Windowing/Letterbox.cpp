#include "Windowing/Letterbox.h"

#include <algorithm>
#include <cmath>

namespace NLS::Windowing
{
Letterbox Letterbox::Compute(const Resolution& resolution, const uint32_t clientWidth,
	const uint32_t clientHeight)
{
	Letterbox result;
	result.clientWidth = clientWidth;
	result.clientHeight = clientHeight;

	// A degenerate input has no meaningful mapping. Reporting an invalid imageRect lets the caller
	// notice instead of receiving a division by zero dressed up as a scale factor.
	if (!resolution.IsValid() || clientWidth == 0u || clientHeight == 0u)
		return result;

	const double requestedAspect = static_cast<double>(resolution.width) / resolution.height;
	const double clientAspect = static_cast<double>(clientWidth) / clientHeight;

	// aspectChange < 1 means the client area is relatively taller than the requested aspect, so the
	// image has to be shrunk in height and bars appear above and below. The >=1 case is the mirror.
	const double aspectChange = clientAspect / requestedAspect;

	if (std::fabs(aspectChange - 1.0) < 1e-9)
	{
		// Exact match: the picture fills the client area and no coordinate mapping is needed.
		result.imageRect.left = 0;
		result.imageRect.top = 0;
		result.imageRect.right = static_cast<int32_t>(clientWidth);
		result.imageRect.bottom = static_cast<int32_t>(clientHeight);
		result.scaleX = 1.0f;
		result.scaleY = 1.0f;
		return result;
	}

	if (aspectChange < 1.0)
	{
		// Letterbox: full width, reduced height, equal bars above and below.
		//
		// Rounded rather than truncated: 1200 * 0.9 lands on 1080 but a 16:10 against a 16:9 request
		// computes 0.9000000000000002, and truncating that gives 1079 -- a one-pixel seam of
		// background through the middle of the picture.
		const int32_t height = static_cast<int32_t>(
			std::llround(static_cast<double>(clientHeight) * aspectChange));
		const int32_t border = (static_cast<int32_t>(clientHeight) - height) / 2;

		result.imageRect.left = 0;
		result.imageRect.top = border;
		result.imageRect.right = static_cast<int32_t>(clientWidth);
		result.imageRect.bottom = border + height;

		// Only the vertical axis is compressed; the background fills the bars.
		result.scaleX = 1.0f;
		result.scaleY = static_cast<float>(static_cast<double>(resolution.height) / height);
		return result;
	}

	// Pillarbox: full height, reduced width, equal bars on the sides.
	const int32_t width = static_cast<int32_t>(
		std::llround(static_cast<double>(clientWidth) / aspectChange));
	const int32_t border = (static_cast<int32_t>(clientWidth) - width) / 2;

	result.imageRect.left = border;
	result.imageRect.top = 0;
	result.imageRect.right = border + width;
	result.imageRect.bottom = static_cast<int32_t>(clientHeight);

	result.scaleX = static_cast<float>(static_cast<double>(resolution.width) / width);
	result.scaleY = 1.0f;
	return result;
}

void Letterbox::MapClientPointToResolution(const int32_t clientX, const int32_t clientY,
	int32_t& outX, int32_t& outY) const
{
	if (!imageRect.IsValid())
	{
		// No usable mapping: pass the point through so the caller still gets numbers rather than a
		// sentinel it did not ask for.
		outX = clientX;
		outY = clientY;
		return;
	}

	// Clamp into the image before scaling. A click on a bar therefore lands on the nearest image
	// edge instead of becoming a negative coordinate, which would read as "outside the window" in
	// every caller that treats negative input as invalid.
	const int32_t clampedX = std::max(imageRect.left, std::min(clientX, imageRect.right - 1));
	const int32_t clampedY = std::max(imageRect.top, std::min(clientY, imageRect.bottom - 1));

	const int32_t localX = clampedX - imageRect.left;
	const int32_t localY = clampedY - imageRect.top;

	outX = static_cast<int32_t>(static_cast<float>(localX) * scaleX);
	outY = static_cast<int32_t>(static_cast<float>(localY) * scaleY);
}

} // namespace NLS::Windowing
