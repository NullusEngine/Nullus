#pragma once

#include <cstdint>

namespace NLS::Windowing
{
/**
 * A display mode: pixel dimensions plus the refresh rate the display reports for them.
 *
 * The refresh rate is carried as a rational, because `DEVMODEW dmDisplayFrequency` only gives a
 * rounded integer while GDI and DXGI both expose the exact ratio. Collapsing to the integer makes a
 * 59.94 Hz panel unable to select its own native mode, so the exact form is kept.
 */
struct Resolution
{
	uint32_t width = 0;
	uint32_t height = 0;

	// Exact refresh as numerator/denominator. Denominator must not be zero; RefreshRateHz() guards
	// against it so a default-constructed Resolution is safe to read.
	uint32_t refreshNumerator = 0;
	uint32_t refreshDenominator = 0;

	[[nodiscard]] bool IsValid() const { return width > 0 && height > 0; }

	// Rounded integer refresh, for comparisons against a request expressed in whole Hz. A rational
	// with no refresh information (denominator 0) reports 0, which callers treat as "unknown"
	// rather than as a real 0 Hz mode.
	[[nodiscard]] uint32_t RefreshRateHz() const
	{
		return refreshDenominator == 0 ? 0u : refreshNumerator / refreshDenominator;
	}

	// True when both dimensions match, ignoring the refresh rate -- the comparison a caller wants
	// when it only asked for a size.
	[[nodiscard]] bool SameSize(const Resolution& other) const
	{
		return width == other.width && height == other.height;
	}

	// Exact rational comparison, so two modes at the same nominal Hz but different rationals are
	// distinguishable. Cross-multiplies, which avoids the float-equality trap.
	[[nodiscard]] bool SameRefresh(const Resolution& other) const
	{
		if (refreshDenominator == 0 || other.refreshDenominator == 0)
			return refreshDenominator == other.refreshDenominator;
		return refreshNumerator * other.refreshDenominator == other.refreshNumerator * refreshDenominator;
	}
};

/**
 * The rectangle a monitor occupies in virtual-desktop coordinates.
 *
 * LEFt/TOP can be negative: a monitor to the left of the primary reports negative x, and treating
 * those as invalid would make every multi-monitor layout fail its bounds check. Valid is therefore
 * "has area", not "starts at the origin".
 */
struct MonitorRect
{
	int32_t left = 0;
	int32_t top = 0;
	int32_t right = 0;
	int32_t bottom = 0;

	[[nodiscard]] int32_t Width() const { return right - left; }
	[[nodiscard]] int32_t Height() const { return bottom - top; }
	[[nodiscard]] bool IsValid() const { return right > left && bottom > top; }

	[[nodiscard]] bool Contains(const int32_t x, const int32_t y) const
	{
		return x >= left && x < right && y >= top && y < bottom;
	}
};

} // namespace NLS::Windowing
