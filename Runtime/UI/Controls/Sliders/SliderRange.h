#pragma once

#include "UI/Controls/NumericField.h"
#include "UI/UIDef.h"

#include <optional>

namespace NLS::UI
{
// The arithmetic that turns a value into a position on a track and back.
//
// This is separate from the slider's element because it is the part that can be wrong in a way that is
// hard to see: a track whose ends do not match the range shows a handle at 60% for a value that is not
// 60%, and the user cannot tell that from a value that genuinely is. Having it as a function over
// numbers lets it be tested against the cases that matter -- a reversed range, a single-value range, a
// value outside its own range -- instead of only being observed on screen.
struct SliderRange
{
    double minimum = 0.0;
    double maximum = 1.0;
    // Stepping, for a slider that should land on whole numbers. Zero means continuous.
    double step = 0.0;

    [[nodiscard]] bool IsValid() const { return maximum > minimum; }
    [[nodiscard]] bool IsDiscrete() const { return step > 0.0; }
};

// A value's position on the track, as a fraction in [0, 1].
//
// A range whose ends are equal is not a range: the only honest position is one end, and 0.0 is the
// choice because a fully-left handle reads as "at the minimum", which is what a single-value slider is.
[[nodiscard]] NLS_UI_API double ValueToTrackPosition(double value, const SliderRange& range);

// The value at a track position, as a fraction in [0, 1].
//
// Positions outside [0, 1] are clamped rather than extrapolated: a drag that leaves the track must
// saturate, not produce a value the caller never offered.
[[nodiscard]] NLS_UI_API double TrackPositionToValue(double position, const SliderRange& range);

// A value moved to the nearest step. Exposed because a caller that snaps has to snap the same way the
// slider does, and two rounding rules in one control is how a handle ends up one step off from the
// value it is showing.
[[nodiscard]] NLS_UI_API double SnapToStep(double value, const SliderRange& range);

// Whether a value can be shown on this track at all. A value outside its own range still draws -- the
// handle sits at the end -- but a caller may want to know before deciding to warn.
[[nodiscard]] NLS_UI_API bool IsWithinRange(double value, const SliderRange& range);

// The track a slider draws, and where the filled part ends.
struct SliderGeometry
{
    float trackStart = 0.0f;
    float trackEnd = 0.0f;
    float handleCentre = 0.0f;
    // True when the value is at an end, so a caller can draw the end caps differently. A handle exactly
    // at the end is half off the track unless someone accounts for it, and that is this flag's job.
    bool atMinimum = false;
    bool atMaximum = false;
};

[[nodiscard]] NLS_UI_API SliderGeometry BuildSliderGeometry(
    double value, const SliderRange& range, float trackLength, float handleWidth);

// Which way a drag moves the value. A horizontal slider and a vertical one differ only in this, and
// naming it keeps two copies of the drag arithmetic from drifting apart.
enum class ESliderOrientation : uint8_t
{
    Horizontal,
    Vertical
};

// The value after dragging `pixels` along an axis of `trackLength`.
//
// The delta is converted through the track rather than through the step, so a drag of half the track moves
// half the range regardless of how many steps that is -- that is what makes a drag feel proportional
// instead of stepped.
[[nodiscard]] NLS_UI_API double DragSliderValue(
    double value,
    double pixels,
    float trackLength,
    const SliderRange& range,
    bool fine = false);

// How much a drag is slowed when `fine` is set. Ten is the usual factor: precise enough to reach a value
// the eye can see change, coarse enough not to need a second gesture.
inline constexpr double kSliderFineDragFactor = 0.1;

// The range a numeric field's own limits imply, so a slider over that field does not have to declare its
// range twice and disagree with the field about it.
[[nodiscard]] NLS_UI_API std::optional<SliderRange> SliderRangeFromFieldOptions(
    const NumericFieldOptions& options);
} // namespace NLS::UI
