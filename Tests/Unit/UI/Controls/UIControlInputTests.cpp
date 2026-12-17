#include "UI/Controls/InputFields/FieldBuilder.h"
#include "UI/Controls/Sliders/SliderRange.h"

#include <gtest/gtest.h>

// The field frame and the slider arithmetic, tested where they can be tested without a host.
//
// Both are places where the code can be self-consistent and still wrong: a field frame that lights up on
// focus while read-only promises an edit it will not accept, and a slider whose track ends do not match its
// range shows a handle at the wrong place -- which looks exactly like a value that is genuinely there.

namespace NLS::UI
{
TEST(FieldFrameTests, ANormalFieldUsesItsNormalFrame)
{
    const auto colors = ResolveFieldFrame(EFieldFrame::Normal, false);
    const FieldAppearanceOptions defaults{};

    EXPECT_FLOAT_EQ(colors.background.a, defaults.background.a);
    EXPECT_EQ(colors.background.r, defaults.background.r);
    EXPECT_EQ(colors.text.r, defaults.text.r);
}

TEST(FieldFrameTests, AFocusedFieldRaisesItsBorder)
{
    const auto normal = ResolveFieldFrame(EFieldFrame::Normal, false);
    const auto focused = ResolveFieldFrame(EFieldFrame::Focused, false);

    EXPECT_LT(normal.border.b, focused.border.b);
    EXPECT_NE(normal.border.r, focused.border.r);
}

TEST(FieldFrameTests, AReadOnlyFieldNeverLooksFocused)
{
    // Read-only outranks focus: a field the user cannot type into must not light up and promise an edit.
    const auto colors = ResolveFieldFrame(EFieldFrame::Focused, true);
    const FieldAppearanceOptions defaults{};

    EXPECT_EQ(colors.background.r, defaults.backgroundDisabled.r);
    EXPECT_EQ(colors.text.r, defaults.textDisabled.r);
    EXPECT_NE(colors.border.r, defaults.borderFocused.r);
}

TEST(FieldFrameTests, APlaceholderShowsOnlyWhenThereIsNoText)
{
    FieldSpec spec;
    spec.placeholder = "Enter a name";
    EXPECT_TRUE(FieldShowsPlaceholder(spec));
    EXPECT_EQ(ResolveFieldDisplayText(spec), "Enter a name");

    spec.text = "player";
    EXPECT_FALSE(FieldShowsPlaceholder(spec));
    EXPECT_EQ(ResolveFieldDisplayText(spec), "player");
}

TEST(FieldFrameTests, AFieldWithNeitherTextNorPlaceholderShowsNothing)
{
    // Still a valid field; it just has nothing to say. The frame is what the user sees.
    const FieldSpec spec;
    EXPECT_FALSE(FieldShowsPlaceholder(spec));
    EXPECT_TRUE(ResolveFieldDisplayText(spec).empty());
}

TEST(FieldFrameTests, ABuiltFieldCarriesTheFrameAndItsSize)
{
    FieldSpec spec;
    spec.identity = "name";
    spec.text = "player";
    spec.width = 200.0f;
    spec.height = 24.0f;

    auto element = BuildFieldFrame(spec);
    ASSERT_NE(element, nullptr);
    EXPECT_EQ(element->GetElementType(), UIElementType::TextField);
    EXPECT_EQ(element->GetText(), "player");
    EXPECT_FLOAT_EQ(element->GetLayout().size.x, 200.0f);
    EXPECT_FLOAT_EQ(element->GetLayout().size.y, 24.0f);
    EXPECT_TRUE(element->GetStyle().interactive);
}

TEST(FieldFrameTests, AReadOnlyFieldIsNotOfferedAHit)
{
    // `interactive` decides whether the router offers the element a hit. A read-only field must stay
    // visible, which is why `enabled` is not the flag to use -- that would skip its subtree entirely.
    FieldSpec spec;
    spec.readOnly = true;

    auto element = BuildFieldFrame(spec);
    ASSERT_NE(element, nullptr);
    EXPECT_FALSE(element->GetStyle().interactive);
    EXPECT_TRUE(element->GetStyle().visible);
}

TEST(SliderRangeTests, AValueMapsToItsFractionOfTheRange)
{
    SliderRange range;
    range.minimum = 0.0;
    range.maximum = 100.0;

    EXPECT_DOUBLE_EQ(ValueToTrackPosition(50.0, range), 0.5);
    EXPECT_DOUBLE_EQ(ValueToTrackPosition(0.0, range), 0.0);
    EXPECT_DOUBLE_EQ(ValueToTrackPosition(100.0, range), 1.0);
}

TEST(SliderRangeTests, AValueOutsideItsRangeSitsAtTheEndRatherThanOffTheTrack)
{
    SliderRange range;
    range.minimum = 0.0;
    range.maximum = 10.0;

    EXPECT_DOUBLE_EQ(ValueToTrackPosition(-5.0, range), 0.0);
    EXPECT_DOUBLE_EQ(ValueToTrackPosition(15.0, range), 1.0);
}

TEST(SliderRangeTests, ARangeWhoseEndsAreEqualHasNoTrack)
{
    // Not a range: the only honest position is one end, and 0 reads as "at the minimum", which is what a
    // single-value slider is.
    SliderRange range;
    range.minimum = 4.0;
    range.maximum = 4.0;

    EXPECT_FALSE(range.IsValid());
    EXPECT_DOUBLE_EQ(ValueToTrackPosition(4.0, range), 0.0);
    EXPECT_DOUBLE_EQ(TrackPositionToValue(0.7, range), 4.0);
}

TEST(SliderRangeTests, APositionOutsideTheTrackIsClampedRatherThanExtrapolated)
{
    SliderRange range;
    range.minimum = 0.0;
    range.maximum = 8.0;

    EXPECT_DOUBLE_EQ(TrackPositionToValue(-0.2, range), 0.0);
    EXPECT_DOUBLE_EQ(TrackPositionToValue(1.4, range), 8.0);
}

TEST(SliderRangeTests, AStepSnapsRelativeToTheMinimumNotToZero)
{
    // A range from 1 to 10 stepping by 2 has steps at 1, 3, 5... Rounding absolute values would put them
    // at 2, 4, 6 and the handle would sit one step off the value it shows.
    SliderRange range;
    range.minimum = 1.0;
    range.maximum = 10.0;
    range.step = 2.0;

    EXPECT_DOUBLE_EQ(SnapToStep(3.0, range), 3.0);
    EXPECT_DOUBLE_EQ(SnapToStep(4.1, range), 5.0);
    EXPECT_DOUBLE_EQ(SnapToStep(1.9, range), 1.0);
}

TEST(SliderRangeTests, AStepThatDoesNotDivideTheRangeStillStopsAtTheEnd)
{
    SliderRange range;
    range.minimum = 0.0;
    range.maximum = 10.0;
    range.step = 3.0;

    EXPECT_DOUBLE_EQ(SnapToStep(9.5, range), 9.0);
    EXPECT_DOUBLE_EQ(TrackPositionToValue(1.0, range), 9.0);
}

TEST(SliderRangeTests, TheHandleStaysWholeAtBothEnds)
{
    // The handle travels between ends inset by half its width, so at either extreme the whole handle is on
    // the track. Travelling the full track would put half of it outside, which reads as a handle slid off.
    SliderRange range;
    range.minimum = 0.0;
    range.maximum = 1.0;
    constexpr float trackLength = 100.0f;
    constexpr float handleWidth = 10.0f;

    auto geometry = BuildSliderGeometry(0.0, range, trackLength, handleWidth);
    EXPECT_FLOAT_EQ(geometry.handleCentre, handleWidth * 0.5f);
    EXPECT_TRUE(geometry.atMinimum);

    geometry = BuildSliderGeometry(1.0, range, trackLength, handleWidth);
    EXPECT_FLOAT_EQ(geometry.handleCentre, trackLength - handleWidth * 0.5f);
    EXPECT_TRUE(geometry.atMaximum);

    geometry = BuildSliderGeometry(0.5, range, trackLength, handleWidth);
    EXPECT_FLOAT_EQ(geometry.handleCentre, trackLength * 0.5f);
    EXPECT_FALSE(geometry.atMinimum);
    EXPECT_FALSE(geometry.atMaximum);
}

TEST(SliderRangeTests, ADragOfHalfTheTrackMovesHalfTheRange)
{
    // Proportional to the track, not to the step: a drag that moved one step per pixel would feel stepped.
    SliderRange range;
    range.minimum = 0.0;
    range.maximum = 100.0;

    EXPECT_DOUBLE_EQ(DragSliderValue(0.0, 50.0, 100.0f, range), 50.0);
}

TEST(SliderRangeTests, AFineDragMovesLessForTheSameDistance)
{
    SliderRange range;
    range.minimum = 0.0;
    range.maximum = 100.0;

    const double coarse = DragSliderValue(0.0, 50.0, 100.0f, range, false);
    const double fine = DragSliderValue(0.0, 50.0, 100.0f, range, true);
    EXPECT_LT(fine, coarse);
    EXPECT_DOUBLE_EQ(fine, coarse * kSliderFineDragFactor);
}

TEST(SliderRangeTests, ADragPastTheEndSaturates)
{
    SliderRange range;
    range.minimum = 0.0;
    range.maximum = 10.0;

    EXPECT_DOUBLE_EQ(DragSliderValue(9.0, 500.0, 100.0f, range), 10.0);
    EXPECT_DOUBLE_EQ(DragSliderValue(1.0, -500.0, 100.0f, range), 0.0);
}

TEST(SliderRangeTests, ARangeNeedsBothLimitsToComeFromAField)
{
    NumericFieldOptions options;
    EXPECT_FALSE(SliderRangeFromFieldOptions(options).has_value());

    options.minimum = NumericValue{0.0};
    EXPECT_FALSE(SliderRangeFromFieldOptions(options).has_value());

    options.maximum = NumericValue{1.0};
    auto range = SliderRangeFromFieldOptions(options);
    ASSERT_TRUE(range.has_value());
    EXPECT_DOUBLE_EQ(range->minimum, 0.0);
    EXPECT_DOUBLE_EQ(range->maximum, 1.0);
}

TEST(SliderRangeTests, AFieldRangeThatIsNotARangeIsRejected)
{
    NumericFieldOptions options;
    options.minimum = NumericValue{5.0};
    options.maximum = NumericValue{5.0};
    EXPECT_FALSE(SliderRangeFromFieldOptions(options).has_value());
}
} // namespace NLS::UI
