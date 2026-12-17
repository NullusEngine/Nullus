#include "UI/Controls/Sliders/SliderRange.h"

#include <algorithm>
#include <cmath>
#include <variant>

namespace NLS::UI
{
namespace
{
    // NumericValue is a variant spanning every integer width and float/double, so a range built from a
    // field's own limits has to read it as a number before it means anything.
    double AsNumber(const NumericValue& value)
    {
        return std::visit([](const auto& typed) { return static_cast<double>(typed); }, value);
    }
} // namespace

double ValueToTrackPosition(const double value, const SliderRange& range)
{
    if (!range.IsValid())
        return 0.0;

    const double fraction = (value - range.minimum) / (range.maximum - range.minimum);
    // A value outside its own range still has a position, but not one on the track. Clamping keeps the
    // handle inside the track instead of drawing it past the end.
    return std::clamp(fraction, 0.0, 1.0);
}

double TrackPositionToValue(const double position, const SliderRange& range)
{
    if (!range.IsValid())
        return range.minimum;

    const double clamped = std::clamp(position, 0.0, 1.0);
    double value = range.minimum + clamped * (range.maximum - range.minimum);
    return SnapToStep(value, range);
}

double SnapToStep(const double value, const SliderRange& range)
{
    if (!range.IsDiscrete())
        return value;

    // Round relative to the minimum, not relative to zero. A range from 1 to 10 stepping by 2 has steps at
    // 1, 3, 5..., and rounding absolute values would put them at 2, 4, 6 instead.
    const double steps = std::round((value - range.minimum) / range.step);
    double snapped = range.minimum + steps * range.step;

    // A step that does not divide the range evenly can land past the end; the end is still the limit.
    return std::clamp(snapped, range.minimum, range.maximum);
}

bool IsWithinRange(const double value, const SliderRange& range)
{
    if (!range.IsValid())
        return value == range.minimum;
    return value >= range.minimum && value <= range.maximum;
}

SliderGeometry BuildSliderGeometry(
    const double value,
    const SliderRange& range,
    const float trackLength,
    const float handleWidth)
{
    SliderGeometry geometry;
    geometry.trackStart = 0.0f;
    geometry.trackEnd = trackLength;

    const double position = ValueToTrackPosition(value, range);

    // The handle travels between the track's ends inset by half its width, so at either extreme the whole
    // handle is still on the track. Travelling the full track would put half of it outside, which reads as
    // a handle that has slid off rather than one that is at its limit.
    const float usable = std::max(0.0f, trackLength - handleWidth);
    geometry.handleCentre = static_cast<float>(position) * usable + handleWidth * 0.5f;

    geometry.atMinimum = position <= 0.0;
    geometry.atMaximum = position >= 1.0;
    return geometry;
}

double DragSliderValue(
    const double value,
    const double pixels,
    const float trackLength,
    const SliderRange& range,
    const bool fine)
{
    if (!range.IsValid() || trackLength <= 0.0f)
        return value;

    const double effectivePixels = fine ? pixels * kSliderFineDragFactor : pixels;
    const double fraction = effectivePixels / static_cast<double>(trackLength);
    const double candidate = value + fraction * (range.maximum - range.minimum);
    return SnapToStep(std::clamp(candidate, range.minimum, range.maximum), range);
}

std::optional<SliderRange> SliderRangeFromFieldOptions(const NumericFieldOptions& options)
{
    // Both limits are needed. A field with only a minimum has no track to be a fraction of, and inventing
    // an upper end would let the slider show a value the field does not allow.
    if (!options.minimum.has_value() || !options.maximum.has_value())
        return std::nullopt;

    SliderRange range;
    range.minimum = AsNumber(*options.minimum);
    range.maximum = AsNumber(*options.maximum);
    if (!range.IsValid())
        return std::nullopt;
    return range;
}
} // namespace NLS::UI
