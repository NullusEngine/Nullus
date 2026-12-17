#include "UI/Controls/Slider.h"
#include "UI/Controls/Sliders/SliderRange.h"

#include <gtest/gtest.h>

// A slider's gesture state machine, over the arithmetic SliderRange already owns.
//
// The division of labour is the point: value-to-position, snapping and drag deltas were already implemented and
// tested in SliderRange. What was missing was the object that holds a slider's state across a gesture -- which
// frame the press began, whether the pointer is still captured, what value the drag has produced. Those are the
// cases below, plus the two rules that a host cannot enforce from outside: a press jumps the handle, and a drag
// accumulates rather than applying each frame's rounding.

namespace NLS::UI
{
namespace
{
    SliderOptions MakeOptions(const double minimum, const double maximum, const double value,
        const double step = 0.0)
    {
        SliderOptions options;
        options.range.minimum = minimum;
        options.range.maximum = maximum;
        options.range.step = step;
        options.value = value;
        return options;
    }
}

TEST(SliderTests, SynchronisingTakesTheHostsValue)
{
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 42.0));
    EXPECT_DOUBLE_EQ(slider.GetValue(), 42.0);
}

TEST(SliderTests, SynchronisingClampsAValueOutsideItsOwnRange)
{
    // A model can hold a value the range no longer allows -- the limits were narrowed after the value was set.
    // Showing it outside the track would put the handle somewhere no drag could reach.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 10.0, 99.0));
    EXPECT_DOUBLE_EQ(slider.GetValue(), 10.0);
}

TEST(SliderTests, SynchronisingSnapsToTheStep)
{
    // A value off-step would make the first keyboard step jump a suspicious distance.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 10.0, 3.7, 1.0));
    EXPECT_DOUBLE_EQ(slider.GetValue(), 4.0);
}

TEST(SliderTests, APressJumpsTheHandleToThePointer)
{
    // Every slider does this. Without it a track longer than a handle is unusable at the far ends.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 0.0));

    const auto result = slider.OnPointerDown(0.5);
    EXPECT_TRUE(result.started);
    EXPECT_TRUE(result.changed);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 50.0);
}

TEST(SliderTests, ADragMovesTheValueByThePixelsItTravels)
{
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 0.0));
    slider.OnPointerDown(0.0);

    // Half the track over a range of 100 is 50.
    const auto result = slider.OnPointerMove(50.0, 100.0f);
    EXPECT_TRUE(result.changed);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 50.0);
}

TEST(SliderTests, ADragAccumulatesRatherThanReplacingEachFrame)
{
    // The reason the controller keeps a running total: applying each frame's delta on its own is right, but
    // treating each frame's delta as an absolute position would put the handle under the pointer regardless of
    // where the gesture started -- and the handle is wider than a pixel.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 0.0));
    slider.OnPointerDown(0.0);

    slider.OnPointerMove(10.0, 100.0f);
    slider.OnPointerMove(10.0, 100.0f);
    slider.OnPointerMove(10.0, 100.0f);

    EXPECT_DOUBLE_EQ(slider.GetValue(), 30.0);
}

TEST(SliderTests, ADragSaturatesAtTheEnds)
{
    // A drag that leaves the track must saturate rather than produce a value the caller never offered.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 10.0, 0.0));
    slider.OnPointerDown(0.0);

    slider.OnPointerMove(500.0, 100.0f);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 10.0);
}

TEST(SliderTests, AReleaseEndsTheGesture)
{
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 0.0));
    slider.OnPointerDown(0.0);
    slider.OnPointerMove(10.0, 100.0f);

    const auto result = slider.OnPointerUp();
    EXPECT_TRUE(result.completed);
    EXPECT_FALSE(slider.IsDragging());
}

TEST(SliderTests, MovingWithoutAPressDoesNothing)
{
    // A pointer that is merely passing over the slider must not move it. The router will deliver moves whenever
    // the pointer is over the element, and the element cannot tell a hover from a drag on its own.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 25.0));

    const auto result = slider.OnPointerMove(30.0, 100.0f);
    EXPECT_FALSE(result.changed);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 25.0);
}

TEST(SliderTests, ACancelledDragLeavesTheValueWhereItReached)
{
    // Focus loss or a window closing mid-drag. The value the drag produced is what the slider shows and what the
    // host has been told; snapping back would undo a gesture the user made on purpose.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 0.0));
    slider.OnPointerDown(0.0);
    slider.OnPointerMove(40.0, 100.0f);

    const auto result = slider.OnPointerCancel();
    EXPECT_TRUE(result.canceled);
    EXPECT_FALSE(slider.IsDragging());
    EXPECT_DOUBLE_EQ(slider.GetValue(), 40.0);
}

TEST(SliderTests, ADisabledSliderAcceptsNoGesture)
{
    // A disabled control that started a gesture would swallow the press the router is trying to route elsewhere.
    Slider slider;
    auto options = MakeOptions(0.0, 100.0, 50.0);
    options.control.disabled = true;
    slider.Synchronize(options);

    const auto result = slider.OnPointerDown(0.9);
    EXPECT_FALSE(result.started);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 50.0);
}

TEST(SliderTests, AKeyboardStepMovesByTheStep)
{
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 10.0, 5.0, 1.0));

    ASSERT_TRUE(slider.Step(1).changed);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 6.0);

    ASSERT_TRUE(slider.Step(-2).changed);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 4.0);
}

TEST(SliderTests, AKeyboardStepWithoutAStepMovesAFractionOfTheRange)
{
    // A continuous slider that moved by its whole range per arrow press would be unusable from the keyboard.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 50.0));

    ASSERT_TRUE(slider.Step(1).changed);
    EXPECT_GT(slider.GetValue(), 50.0);
    EXPECT_LT(slider.GetValue(), 100.0);
}

TEST(SliderTests, AKeyboardStepAtTheEndReportsNothing)
{
    // The caller needs to tell a step that moved from one that hit the edge, or a held arrow key would keep
    // asking the host to publish an unchanged value.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 10.0, 10.0, 1.0));
    EXPECT_FALSE(slider.Step(1).changed);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 10.0);
}

TEST(SliderTests, TheGeometryMatchesTheValue)
{
    // Delegated to SliderRange, but worth one check that the delegation is wired: a slider that reported its
    // value correctly and drew its handle somewhere else is exactly the failure the split was meant to avoid.
    Slider slider;
    slider.Synchronize(MakeOptions(0.0, 100.0, 50.0));

    const auto geometry = slider.GetGeometry(200.0f, 20.0f);
    EXPECT_NEAR(geometry.handleCentre, 100.0f, 1e-3f);
    EXPECT_FALSE(geometry.atMinimum);
    EXPECT_FALSE(geometry.atMaximum);
}

TEST(SliderTests, AReversedRangeStillClamps)
{
    // A range whose ends are backwards is not a range, and the controller has to answer with something rather
    // than producing a NaN through a division. SliderRange already decided the answer is the minimum, so a press
    // resolves to the minimum rather than to nonsense -- and reports it, because the value did change.
    Slider slider;
    SliderOptions options;
    options.range.minimum = 10.0;
    options.range.maximum = 0.0;
    options.value = 5.0;
    slider.Synchronize(options);

    EXPECT_DOUBLE_EQ(slider.GetValue(), 10.0);
    EXPECT_TRUE(slider.OnPointerDown(0.5).changed);
    EXPECT_DOUBLE_EQ(slider.GetValue(), 10.0);
}
} // namespace NLS::UI
