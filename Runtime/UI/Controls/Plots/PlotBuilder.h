#pragma once

#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <string>
#include <vector>

namespace NLS::UI
{
// Where a plot's data sits on its rectangle.
//
// The range is explicit rather than derived from the data on purpose. A plot that rescales every frame to
// fit its samples makes a value that doubled look identical to a value that did not move -- the shape stays
// the same and only the axis changes. A caller that wants autoscaling passes the data's own bounds and
// decides when to recompute them.
struct PlotRange
{
    double minimum = 0.0;
    double maximum = 1.0;

    [[nodiscard]] bool IsValid() const { return maximum > minimum; }
};

// How a series is drawn.
enum class EPlotStyle : uint8_t
{
    // A filled band from the series down to the baseline. What a timeline or a load graph wants.
    Area,
    // A one-pixel line. Correct when several series share a plot, because a filled band would hide the
    // series behind it.
    Line,
    // Markers with the line between them. For sampled data where the samples are the facts.
    LineWithPoints
};

struct PlotSeriesSpec
{
    std::vector<double> samples;
    NLS::Maths::Color colour{0.36f, 0.62f, 0.90f, 1.0f};
    EPlotStyle style = EPlotStyle::Area;
    // Marks the baseline. Ignored by Line and LineWithPoints, which do not fill, so a series that sets it
    // for an area plot does not have to clear it if the style changes.
    NLS::Maths::Color baselineColour{0.0f, 0.0f, 0.0f, 0.0f};
};

struct PlotSpec
{
    std::vector<PlotSeriesSpec> series;
    PlotRange range;
    // Space kept clear inside the rectangle so the outermost sample's marker is not cut in half.
    float innerPadding = 2.0f;
    // Drawn behind the series. Transparent by default: a plot is usually inside a panel that already has a
    // background, and a second one would show as a rectangle.
    NLS::Maths::Color background{0.0f, 0.0f, 0.0f, 0.0f};
    float width = 0.0f;
    float height = 0.0f;
};

// A sample's position inside the plot rectangle.
//
// Exposed because a caller draws a cursor, a tooltip anchor or a selection band at a sample's position, and
// recomputing that mapping outside the builder is how the marker and the tooltip end up a few pixels apart.
[[nodiscard]] NLS_UI_API NLS::Maths::Vector2 PlotSamplePosition(
    size_t index,
    size_t sampleCount,
    double value,
    const PlotRange& range,
    const NLS::Maths::Rect& bounds);

// Builds a plot as a Core Shape element.
//
// Returns a Shape rather than a tree of elements because a plot is geometry: one element carrying every
// triangle the series produce. A tree of per-sample quads would be thousands of elements for one graph and
// would make the layout pass walk them on every frame.
[[nodiscard]] NLS_UI_API std::unique_ptr<UIElement> BuildPlotElement(
    const PlotSpec& spec,
    std::string identity = {});

// Builds a vertical bar plot, the other shape a sampled series takes. Separate from BuildPlotElement
// because bars are not a style of line: a bar plot's samples are categories, and a category does not have a
// position between two others to interpolate.
[[nodiscard]] NLS_UI_API std::unique_ptr<UIElement> BuildBarPlotElement(
    const std::vector<double>& samples,
    const PlotRange& range,
    NLS::Maths::Color colour,
    float width,
    float height,
    std::string identity = {},
    std::size_t maximumBars = 0u);
} // namespace NLS::UI
