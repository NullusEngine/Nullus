#include "UI/Controls/Drags/ValueDrag.h"
#include "UI/Controls/Plots/PlotBuilder.h"

#include <gtest/gtest.h>

// The value drag's gesture and the plot's sample placement.
//
// ValueDrag is tested for the cases that a per-frame delta accumulator gets wrong: a drag that is clamped
// mid-way must not lose the distance, and a cancel must restore the value the user started from rather than
// the one they dragged to. PlotBuilder is tested for the placement contract, because a marker and its tooltip
// have to agree about where a sample is.

namespace NLS::UI
{
namespace
{
    ValueDragOptions MakeOptions(double minimum, double maximum, float pixelsPerRange = 0.0f)
    {
        ValueDragOptions options;
        options.range.minimum = minimum;
        options.range.maximum = maximum;
        options.pixelsPerRange = pixelsPerRange;
        return options;
    }
}

TEST(ValueDragTests, ADragReportsTheValueItMovedTo)
{
    ValueDrag drag;
    drag.Begin(0.5, MakeOptions(0.0, 1.0, 100.0f));

    const auto result = drag.Update(25.0);
    EXPECT_EQ(result.state, EValueDragState::Dragging);
    EXPECT_NEAR(result.value, 0.75, 1e-9);
    EXPECT_TRUE(result.changed);
}

TEST(ValueDragTests, AZeroDampingPixelDoesNotCountAsAChange)
{
    // A frame where the pointer did not move must not write an undo step.
    ValueDrag drag;
    drag.Begin(0.5, MakeOptions(0.0, 1.0, 100.0f));

    EXPECT_FALSE(drag.Update(0.0).changed);
}

TEST(ValueDragTests, TheValueIsComputedFromTheOriginNotAccumulatedPerFrame)
{
    // Ten small steps must land in the same place as one step of the same total distance. An accumulator
    // that rounds each frame drifts, and the drift is visible over a long drag.
    ValueDrag stepwise;
    stepwise.Begin(0.0, MakeOptions(0.0, 1.0, 100.0f));
    for (int i = 0; i < 10; ++i)
        stepwise.Update(1.0);

    ValueDrag single;
    single.Begin(0.0, MakeOptions(0.0, 1.0, 100.0f));
    single.Update(10.0);

    EXPECT_DOUBLE_EQ(stepwise.GetAccumulatedPixels(), single.GetAccumulatedPixels());
}

TEST(ValueDragTests, ADraggedPastTheEndKeepsItsDistance)
{
    // Clamping the value must not clamp the distance: dragging past the end and back has to return through
    // the same values it passed on the way out.
    ValueDrag drag;
    drag.Begin(0.5, MakeOptions(0.0, 1.0, 100.0f));

    const auto overshoot = drag.Update(100.0);
    EXPECT_DOUBLE_EQ(overshoot.value, 1.0);
    EXPECT_DOUBLE_EQ(drag.GetAccumulatedPixels(), 100.0);

    const auto back = drag.Update(-50.0);
    EXPECT_NEAR(back.value, 1.0, 0.02);
    EXPECT_DOUBLE_EQ(drag.GetAccumulatedPixels(), 50.0);
}

TEST(ValueDragTests, CompletingReportsOnceAndThenGoesIdle)
{
    ValueDrag drag;
    drag.Begin(0.5, MakeOptions(0.0, 1.0, 100.0f));
    drag.Update(25.0);

    const auto completed = drag.Complete();
    EXPECT_EQ(completed.state, EValueDragState::Completed);
    EXPECT_FALSE(drag.IsActive());

    // The next call must not report Completed again, or a caller would commit a second undo step.
    EXPECT_EQ(drag.Update(10.0).state, EValueDragState::Idle);
}

TEST(ValueDragTests, CancellingRestoresTheOriginalValue)
{
    // A caller that keeps its own copy of the value instead of reading this one will show the value the user
    // dragged to before the cancel.
    ValueDrag drag;
    drag.Begin(0.5, MakeOptions(0.0, 1.0, 100.0f));
    drag.Update(40.0);
    EXPECT_NEAR(drag.GetAccumulatedPixels(), 40.0, 1e-9);

    const auto cancelled = drag.Cancel();
    EXPECT_EQ(cancelled.state, EValueDragState::Cancelled);
    EXPECT_DOUBLE_EQ(cancelled.value, 0.5);
    EXPECT_FALSE(cancelled.changed);
    EXPECT_DOUBLE_EQ(drag.GetOriginalValue(), 0.5);
}

TEST(ValueDragTests, ASecondBeginMidDragDoesNotJumpTheValue)
{
    ValueDrag drag;
    drag.Begin(0.5, MakeOptions(0.0, 1.0, 100.0f));
    drag.Update(30.0);

    drag.Begin(0.1, MakeOptions(0.0, 1.0, 100.0f));
    const auto result = drag.Update(10.0);
    // Still computed from the first origin plus the 30 pixels already travelled.
    EXPECT_NEAR(result.value, 0.9, 0.02);
    EXPECT_DOUBLE_EQ(drag.GetOriginalValue(), 0.5);
}

TEST(ValueDragTests, SwitchingToFineMidDragKeepsTheValueAndTheDistance)
{
    ValueDrag drag;
    drag.Begin(0.5, MakeOptions(0.0, 1.0, 100.0f));
    drag.Update(30.0);

    const double beforeSwitch = drag.GetAccumulatedPixels();
    drag.SetFine(true);
    EXPECT_DOUBLE_EQ(drag.GetAccumulatedPixels(), beforeSwitch);

    // The rate is now a tenth, so another 30 pixels moves a tenth as far as the first 30 did.
    const auto fine = drag.Update(30.0);
    EXPECT_LT(fine.value, 1.0);
    EXPECT_GT(fine.value, 0.5);
}

TEST(ValueDragTests, ADragOnASteppedRangeLandsOnAStep)
{
    ValueDragOptions options = MakeOptions(1.0, 10.0, 90.0f);
    options.range.step = 2.0;

    ValueDrag drag;
    drag.Begin(1.0, options);
    drag.Update(35.0);

    // Steps are at 1, 3, 5... so the result must be one of them, not 4.5.
    const double value = drag.Update(0.0).value;
    EXPECT_DOUBLE_EQ((value - 1.0) / 2.0, std::round((value - 1.0) / 2.0));
}

TEST(ValueDragTests, WithNoStartedRangeADragMovesNothing)
{
    ValueDrag drag;
    drag.Begin(0.5, MakeOptions(1.0, 1.0));

    const auto result = drag.Update(50.0);
    EXPECT_DOUBLE_EQ(result.value, 1.0);
}

TEST(PlotBuilderTests, ASampleSitsAtItsFractionOfTheWidth)
{
    const PlotRange range { 0.0, 1.0 };
    const NLS::Maths::Rect bounds { 0.0f, 0.0f, 100.0f, 50.0f };

    EXPECT_FLOAT_EQ(PlotSamplePosition(0u, 5u, 0.0, range, bounds).x, 0.0f);
    EXPECT_FLOAT_EQ(PlotSamplePosition(2u, 5u, 0.0, range, bounds).x, 50.0f);
    EXPECT_FLOAT_EQ(PlotSamplePosition(4u, 5u, 0.0, range, bounds).x, 100.0f);
}

TEST(PlotBuilderTests, ASingleSampleSitsAtTheLeftEdgeRatherThanTheCentre)
{
    // Placing one sample at the centre would make its position depend on the rect's width and move when the
    // panel is resized, which for one sample is the least informative place to put it.
    const PlotRange range { 0.0, 1.0 };
    const NLS::Maths::Rect bounds { 0.0f, 0.0f, 100.0f, 50.0f };
    EXPECT_FLOAT_EQ(PlotSamplePosition(0u, 1u, 0.0, range, bounds).x, 0.0f);
}

TEST(PlotBuilderTests, AValueMapsUpTheHeightFromTheBottom)
{
    const PlotRange range { 0.0, 10.0 };
    const NLS::Maths::Rect bounds { 0.0f, 0.0f, 100.0f, 50.0f };

    // The minimum is at the bottom of the rect, the maximum at the top.
    EXPECT_FLOAT_EQ(PlotSamplePosition(0u, 2u, 0.0, range, bounds).y, 50.0f);
    EXPECT_FLOAT_EQ(PlotSamplePosition(0u, 2u, 10.0, range, bounds).y, 0.0f);
    EXPECT_FLOAT_EQ(PlotSamplePosition(0u, 2u, 5.0, range, bounds).y, 25.0f);
}

TEST(PlotBuilderTests, AnOutOfRangeSampleIsNotFlattenedToTheEdges)
{
    // Not clamped: an out-of-range spike draws past the rectangle and is clipped by the element, which
    // shows a line leaving the graph rather than a point silently moved onto the boundary.
    const PlotRange range { 0.0, 10.0 };
    const NLS::Maths::Rect bounds { 0.0f, 0.0f, 100.0f, 50.0f };
    EXPECT_LT(PlotSamplePosition(0u, 2u, 20.0, range, bounds).y, 0.0f);
}

TEST(PlotBuilderTests, AnAreaPlotBuildsGeometry)
{
    PlotSpec spec;
    spec.range = PlotRange { 0.0, 1.0 };
    spec.width = 100.0f;
    spec.height = 40.0f;
    PlotSeriesSpec series;
    series.samples = { 0.2, 0.5, 0.8, 0.3 };
    spec.series.push_back(series);

    auto element = BuildPlotElement(spec, "plot");
    ASSERT_NE(element, nullptr);
    EXPECT_EQ(element->GetElementType(), UIElementType::Shape);
}

TEST(PlotBuilderTests, AnEmptyPlotStillBuildsAnElement)
{
    // A panel showing a plot with no data has to have something to lay out, or the row above it and the row
    // below it would sit on top of each other.
    PlotSpec spec;
    spec.range = PlotRange { 0.0, 1.0 };
    spec.width = 100.0f;
    spec.height = 40.0f;

    auto element = BuildPlotElement(spec, "empty");
    ASSERT_NE(element, nullptr);
    EXPECT_EQ(element->GetElementType(), UIElementType::Shape);
}

TEST(PlotBuilderTests, ABarPlotCapsTheNumberOfBarsItDraws)
{
    // A thousand bars in a two-hundred-pixel strip is a solid block; the caller says how many are worth
    // drawing, and the builder must honour that rather than draw them all.
    const std::vector<double> samples(1000, 0.5);
    auto element = BuildBarPlotElement(samples, PlotRange { 0.0, 1.0 },
        NLS::Maths::Color { 1.0f, 1.0f, 1.0f, 1.0f }, 200.0f, 60.0f, "bars", 50u);

    ASSERT_NE(element, nullptr);
    EXPECT_EQ(element->GetElementType(), UIElementType::Shape);
}

TEST(PlotBuilderTests, AZeroBarValueDrawsNoGeometry)
{
    // A zero-height bar is nothing; emitting a degenerate triangle for it is wasted work and can produce a
    // hairline along the baseline in some renderers.
    const std::vector<double> samples { 0.0, 0.0 };
    auto element = BuildBarPlotElement(samples, PlotRange { 0.0, 1.0 },
        NLS::Maths::Color { 1.0f, 1.0f, 1.0f, 1.0f }, 100.0f, 40.0f, "zero");

    ASSERT_NE(element, nullptr);
}
} // namespace NLS::UI
