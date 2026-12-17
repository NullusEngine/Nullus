#include "UI/Controls/GradientControl.h"
#include "UI/Controls/GradientField.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

#include <cmath>

// A gradient editor: the two stop rows, the interpolation between them, and the gesture that moves a stop.
//
// The old GradientControl was an ImGui call -- `Gradient(id, data, state)` drew a track and returned what the user did
// to it. What is here is the part that call owned and could not be tested: which stop a press selects, what a drag
// does to the stop's time, and what colour the gradient has at a time nobody is pointing at.

namespace NLS::UI
{
namespace
{
    GradientColorKey MakeColorStop(const float time, const float r, const float g, const float b)
    {
        GradientColorKey key;
        key.time = time;
        key.color = NLS::Maths::Color{ r, g, b, 1.0f };
        return key;
    }

    GradientData MakeTwoStopGradient()
    {
        GradientData data;
        data.colors.push_back(MakeColorStop(0.0f, 1.0f, 0.0f, 0.0f));
        data.colors.push_back(MakeColorStop(1.0f, 0.0f, 0.0f, 1.0f));
        return data;
    }
}

TEST(GradientControlTests, AGradientWithNoStopsIsWhiteAndOpaque)
{
    // There is no colour to show. A transparent or black result would be a claim about content the gradient does not
    // have, and a caller drawing a swatch would show something the author never chose.
    GradientData empty;
    const auto colour = EvaluateGradient(empty, 0.5f);
    EXPECT_FLOAT_EQ(colour.r, 1.0f);
    EXPECT_FLOAT_EQ(colour.g, 1.0f);
    EXPECT_FLOAT_EQ(colour.b, 1.0f);
    EXPECT_FLOAT_EQ(colour.a, 1.0f);
}

TEST(GradientControlTests, TheEndpointsAreTheEndStops)
{
    auto data = MakeTwoStopGradient();

    const auto atStart = EvaluateGradient(data, 0.0f);
    EXPECT_FLOAT_EQ(atStart.r, 1.0f);
    EXPECT_FLOAT_EQ(atStart.b, 0.0f);

    const auto atEnd = EvaluateGradient(data, 1.0f);
    EXPECT_FLOAT_EQ(atEnd.r, 0.0f);
    EXPECT_FLOAT_EQ(atEnd.b, 1.0f);
}

TEST(GradientControlTests, TheMiddleIsHalfwayBetweenTheStops)
{
    auto data = MakeTwoStopGradient();
    const auto middle = EvaluateGradient(data, 0.5f);
    EXPECT_NEAR(middle.r, 0.5f, 1e-4f);
    EXPECT_NEAR(middle.b, 0.5f, 1e-4f);
}

TEST(GradientControlTests, ATimesOutsideTheRangeHoldTheEndColour)
{
    // A gradient is defined between its stops; extrapolating would invent colours outside the range the author
    // specified.
    auto data = MakeTwoStopGradient();

    const auto before = EvaluateGradient(data, -0.5f);
    EXPECT_FLOAT_EQ(before.r, 1.0f);
    EXPECT_FLOAT_EQ(before.b, 0.0f);

    const auto after = EvaluateGradient(data, 1.5f);
    EXPECT_FLOAT_EQ(after.r, 0.0f);
    EXPECT_FLOAT_EQ(after.b, 1.0f);
}

TEST(GradientControlTests, AlphaStopsOverrideTheColourStops)
{
    // The two rows are separate on purpose: the colour stops carry their own alpha for the preview, and the alpha
    // stops decide the actual transparency. A control that ignored the second row would make the alpha track
    // decorative.
    auto data = MakeTwoStopGradient();
    data.alphas.push_back(GradientAlphaKey{ 0.0f, 0.25f });
    data.alphas.push_back(GradientAlphaKey{ 1.0f, 0.75f });

    const auto atStart = EvaluateGradient(data, 0.0f);
    EXPECT_FLOAT_EQ(atStart.a, 0.25f);

    const auto atMiddle = EvaluateGradient(data, 0.5f);
    EXPECT_NEAR(atMiddle.a, 0.5f, 1e-4f);
}

TEST(GradientControlTests, TwoStopsAtTheSameTimeMakeAHardEdge)
{
    // What an author who placed two stops on one frame asked for. Dividing by the zero span would produce a
    // discontinuity of a different shape, or a NaN.
    GradientData data;
    data.colors.push_back(MakeColorStop(0.0f, 1.0f, 0.0f, 0.0f));
    data.colors.push_back(MakeColorStop(0.5f, 1.0f, 0.0f, 0.0f));
    data.colors.push_back(MakeColorStop(0.5f, 0.0f, 1.0f, 0.0f));
    data.colors.push_back(MakeColorStop(1.0f, 0.0f, 1.0f, 0.0f));

    const auto atTheEdge = EvaluateGradient(data, 0.5f);
    EXPECT_FALSE(std::isnan(atTheEdge.r));
    EXPECT_FALSE(std::isnan(atTheEdge.g));
}

TEST(GradientControlTests, TrackPositionsRoundTrip)
{
    // A caller drawing the stop handles itself has to place them where the editor would, or the handle the user
    // grabs is not the handle that was drawn.
    const float trackLength = 200.0f;
    for (const float time : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
    {
        const float position = GradientTimeToTrack(time, trackLength);
        const float back = GradientTrackToTime(position, trackLength);
        EXPECT_NEAR(back, time, 1e-4f);
    }
}

TEST(GradientControlTests, ATrackPositionOutsideTheTrackIsClampedIntoIt)
{
    // A stop at time 1.2 is drawn at the right edge, which is what lets the user grab it and drag it back in.
    EXPECT_FLOAT_EQ(GradientTimeToTrack(1.2f, 100.0f), 100.0f);
    EXPECT_FLOAT_EQ(GradientTimeToTrack(-0.2f, 100.0f), 0.0f);
}

TEST(GradientControlTests, AZeroLengthTrackReportsNoPosition)
{
    // Dividing by it would be undefined. Zero is the honest answer and a caller treats it as "nothing to draw".
    EXPECT_FLOAT_EQ(GradientTimeToTrack(0.5f, 0.0f), 0.0f);
    EXPECT_FLOAT_EQ(GradientTrackToTime(50.0f, 0.0f), 0.0f);
}

TEST(GradientControlTests, ASynchroniseSortsUnorderedStops)
{
    // EvaluateGradient walks the array in order, so a gradient whose stops are not sorted interpolates across the
    // wrong pair. A caller can construct the data directly, so the control cannot assume otherwise.
    GradientData data;
    data.colors.push_back(MakeColorStop(1.0f, 0.0f, 0.0f, 1.0f));
    data.colors.push_back(MakeColorStop(0.0f, 1.0f, 0.0f, 0.0f));

    GradientControl control;
    control.Synchronize(data);

    const auto& sorted = control.GetData().colors;
    ASSERT_EQ(sorted.size(), 2u);
    EXPECT_LE(sorted[0].time, sorted[1].time);
}

TEST(GradientControlTests, APressOnTheTrackAddsAStop)
{
    // How a gradient grows past its first colour. A control that only allowed dragging existing stops could never
    // gain a second.
    GradientControl control;
    control.Synchronize(MakeTwoStopGradient());

    const auto result = control.OnPointerDownOnColor(-1, 0.5f);
    EXPECT_TRUE(result.changed);
    EXPECT_EQ(control.GetData().colors.size(), 3u);
}

TEST(GradientControlTests, APressOnAStopSelectsIt)
{
    GradientControl control;
    control.Synchronize(MakeTwoStopGradient());

    const auto result = control.OnPointerDownOnColor(1, 0.5f);
    EXPECT_TRUE(result.started);
    EXPECT_EQ(control.GetSelectedColor(), 1);
}

TEST(GradientControlTests, ADragMovesTheSelectedStop)
{
    GradientControl control;
    control.Synchronize(MakeTwoStopGradient());
    control.OnPointerDownOnColor(1, 1.0f);
    control.OnPointerMove(0.25f);

    // The dragged stop is at 0.25 and the array is sorted, so it is now the first.
    const auto& colours = control.GetData().colors;
    bool found = false;
    for (const auto& key : colours)
    {
        if (std::abs(key.time - 0.25f) < 1e-4f)
            found = true;
    }
    EXPECT_TRUE(found);
}

TEST(GradientControlTests, TheSelectionFollowsTheStopThroughASort)
{
    // Sorting can move the dragged stop, so the selection has to follow it -- otherwise the next move would edit a
    // different stop than the one the pointer is holding.
    GradientControl control;
    control.Synchronize(MakeTwoStopGradient());
    control.OnPointerDownOnColor(1, 1.0f);
    control.OnPointerMove(0.1f);

    EXPECT_GE(control.GetSelectedColor(), 0);
    EXPECT_EQ(control.GetData().colors[static_cast<size_t>(control.GetSelectedColor())].time, 0.1f);
}

TEST(GradientControlTests, RemovingAStopIsRefusedWhenItIsTheLastColour)
{
    // A gradient with no colour stops has no colour, and EvaluateGradient would answer with white -- a value the
    // author did not choose.
    GradientData data;
    data.colors.push_back(MakeColorStop(0.5f, 1.0f, 1.0f, 1.0f));

    GradientControl control;
    control.Synchronize(data);

    EXPECT_FALSE(control.RemoveColor(0).changed);
    EXPECT_EQ(control.GetData().colors.size(), 1u);
}

TEST(GradientControlTests, TheAlphaRowMayBecomeEmpty)
{
    // No alpha stops means the colour stops' own alpha applies, which is a meaningful gradient rather than a broken
    // one -- so unlike the colour row, the last alpha stop can go.
    auto data = MakeTwoStopGradient();
    data.alphas.push_back(GradientAlphaKey{ 0.5f, 0.5f });

    GradientControl control;
    control.Synchronize(data);

    EXPECT_TRUE(control.RemoveAlpha(0).changed);
    EXPECT_TRUE(control.GetData().alphas.empty());
}

TEST(GradientControlTests, ACancelledDragReportsNoCommit)
{
    // The edits the drag already made stay -- undoing them would discard a gesture the user made on purpose -- but
    // the caller must not treat it as a commit.
    GradientControl control;
    control.Synchronize(MakeTwoStopGradient());
    control.OnPointerDownOnColor(1, 1.0f);
    control.OnPointerMove(0.5f);

    const auto cancelled = control.OnPointerCancel();
    EXPECT_TRUE(cancelled.canceled);
    EXPECT_FALSE(cancelled.completed);
}

TEST(GradientControlTests, OpeningAndClosingReportsOnlyRealChanges)
{
    GradientControl control;

    EXPECT_TRUE(control.SetOpen(true).changed);
    EXPECT_TRUE(control.IsOpen());
    EXPECT_FALSE(control.SetOpen(true).changed);
    EXPECT_TRUE(control.SetOpen(false).changed);
}

TEST(GradientControlTests, ASelectionPastTheEndIsDropped)
{
    // The stop it named was removed. Selecting a different one on the caller's behalf would be an edit it did not
    // make.
    GradientControl control;
    control.Synchronize(MakeTwoStopGradient());
    control.OnPointerDownOnColor(1, 1.0f);

    GradientData shorter;
    shorter.colors.push_back(MakeColorStop(0.0f, 1.0f, 0.0f, 0.0f));
    control.Synchronize(shorter);

    EXPECT_EQ(control.GetSelectedColor(), -1);
}

TEST(GradientFieldTests, ActivationReportsTheClickAnchor)
{
    GradientField field("gradient");
    GradientFieldOptions options;
    options.gradient = MakeTwoStopGradient();
    field.Synchronize(options);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { 200.0f, 24.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 200.0f, 24.0f });

    Maths::Vector2 anchor{};
    int opens = 0;
    field.OnOpenEditor = [&anchor, &opens](const Maths::Vector2 point)
    {
        anchor = point;
        ++opens;
    };

    UIEvent event;
    event.type = UIEventType::Click;
    event.position = { 42.0f, 9.0f };
    event.target = event.currentTarget = &field;
    field.PerformDefaultAction(event);

    EXPECT_EQ(opens, 1);
    EXPECT_FLOAT_EQ(anchor.x, 42.0f);
    EXPECT_FLOAT_EQ(anchor.y, 9.0f);
}

TEST(GradientFieldTests, PaintsADenseContinuousBar)
{
    GradientField field("gradient");
    GradientFieldOptions options;
    options.gradient = MakeTwoStopGradient();
    field.Synchronize(options);
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = { 200.0f, 24.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 200.0f, 24.0f });

    UIDrawSnapshot snapshot;
    field.BuildDrawSnapshot(snapshot);
    // One quad per sample segment across the bar.
    EXPECT_GE(snapshot.batches.size(), 64u);
}
} // namespace NLS::UI
