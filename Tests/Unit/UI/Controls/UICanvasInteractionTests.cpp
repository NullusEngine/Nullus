#include "UI/Layout/CanvasInteraction.h"

#include <gtest/gtest.h>

// The gestures a graph canvas reads: which press pans, which drags, and what a wheel does.
//
// CanvasView already knows where canvas coordinates land on the surface. What these tests cover is the layer above it
// -- resolving a press and a move and a release into a gesture, which is the part imgui_node_editor carried and the
// four graph panels each reached for. The canvas deliberately never asks what is under the pointer, so the tests
// pass the answer in, exactly as a caller does.

namespace NLS::UI
{
namespace
{
    NLS::Maths::Vector2 Point(const float x, const float y)
    {
        return { x, y };
    }

    using EDragTarget = CanvasInteraction::EDragTarget;
}

TEST(CanvasInteractionTests, APressWithNothingBehindItStartsAGesture)
{
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    const auto result = interaction.OnPointerDown(Point(10.0f, 10.0f), 0u, false, EDragTarget::EmptyCanvas);
    EXPECT_TRUE(result.consumed);
    EXPECT_EQ(interaction.GetGesture(), ECanvasGesture::Marquee);
}

TEST(CanvasInteractionTests, ACallerThatDoesNotHandlePressesGetsNoGesture)
{
    // How a read-only view, or a canvas in a state where presses are not meaningful, opts out. Zero is what the
    // caller checks, and it must be zero rather than a gesture that silently does nothing.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    const auto result = interaction.OnPointerDown(Point(0.0f, 0.0f), 0u, false, EDragTarget::NotHandled);
    EXPECT_FALSE(result.consumed);
    EXPECT_EQ(interaction.GetGesture(), ECanvasGesture::None);
}

TEST(CanvasInteractionTests, APanGestureMovesTheViewByTheDeltaItTravelled)
{
    // Applied last-sample-to-this-sample rather than total-since-press. The latter doubles the movement on every
    // sample, which reads as a pan that accelerates away from the pointer.
    CanvasView view;
    view.zoom = 1.0f;

    CanvasInteraction interaction;
    interaction.SetView(view);

    interaction.OnPointerDown(Point(0.0f, 0.0f), 256u, false, EDragTarget::Content);
    EXPECT_EQ(interaction.GetGesture(), ECanvasGesture::Pan);

    auto moved = interaction.OnPointerMove(Point(50.0f, 0.0f));
    EXPECT_TRUE(moved.viewChanged);
    EXPECT_NEAR(view.origin.x, -50.0f, 1e-3f);

    moved = interaction.OnPointerMove(Point(100.0f, 0.0f));
    EXPECT_NEAR(view.origin.x, -100.0f, 1e-3f);
}

TEST(CanvasInteractionTests, ASpaceDragPansOverAContentTarget)
{
    // The reason the pan convention is checked before the target: a space-drag has to work over a node the user does
    // not want to move.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    interaction.OnPointerDown(Point(5.0f, 5.0f), 0u, true, EDragTarget::Content);
    EXPECT_EQ(interaction.GetGesture(), ECanvasGesture::Pan);
}

TEST(CanvasInteractionTests, AContentDragWaitsForTheThreshold)
{
    // Beginning a drag on the first pixel moves a node every time one is clicked, which is the difference between a
    // click and a drag that users notice immediately.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);
    interaction.SetDragThreshold(4.0f);

    interaction.OnPointerDown(Point(10.0f, 10.0f), 0u, false, EDragTarget::Content);
    EXPECT_EQ(interaction.GetGesture(), ECanvasGesture::DragContent);

    // Two pixels is a click that shook.
    const auto small = interaction.OnPointerMove(Point(11.0f, 11.0f));
    EXPECT_FALSE(small.gestureChanged);

    const auto past = interaction.OnPointerMove(Point(20.0f, 20.0f));
    EXPECT_TRUE(past.gestureChanged);
}

TEST(CanvasInteractionTests, AClickThatNeverDraggedReportsNoEnd)
{
    // The caller commits a drag on `gestureEnded`, so a click must not report one -- otherwise selecting a node
    // would also count as having moved it.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    interaction.OnPointerDown(Point(0.0f, 0.0f), 0u, false, EDragTarget::Content);
    interaction.OnPointerMove(Point(1.0f, 0.0f));

    const auto up = interaction.OnPointerUp();
    EXPECT_TRUE(up.consumed);
    EXPECT_FALSE(up.gestureEnded);
}

TEST(CanvasInteractionTests, ARealDragReportsEndOnRelease)
{
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    interaction.OnPointerDown(Point(0.0f, 0.0f), 0u, false, EDragTarget::Content);
    interaction.OnPointerMove(Point(30.0f, 0.0f));

    const auto up = interaction.OnPointerUp();
    EXPECT_TRUE(up.gestureEnded);
    EXPECT_FALSE(up.canceled);
}

TEST(CanvasInteractionTests, ACancelledDragReportsNoChange)
{
    // An interrupted marquee must not be committed. A caller that treats `gestureChanged` as "commit" would select
    // whatever the pointer happened to be over when the window closed.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    interaction.OnPointerDown(Point(0.0f, 0.0f), 0u, false, EDragTarget::EmptyCanvas);
    interaction.OnPointerMove(Point(40.0f, 0.0f));

    const auto cancelled = interaction.OnPointerCancel();
    EXPECT_TRUE(cancelled.gestureEnded);
    EXPECT_TRUE(cancelled.canceled);
    EXPECT_FALSE(cancelled.gestureChanged);
}

TEST(CanvasInteractionTests, TheMarqueeRectIsNormalised)
{
    // A marquee dragged up and to the left has a press position below and right of the current one, and a rectangle
    // built from them without ordering has a negative size.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    interaction.OnPointerDown(Point(100.0f, 100.0f), 0u, false, EDragTarget::EmptyCanvas);
    interaction.OnPointerMove(Point(20.0f, 40.0f));

    const auto rect = interaction.GetMarqueeRect();
    EXPECT_GE(rect.width, 0.0f);
    EXPECT_GE(rect.height, 0.0f);
    EXPECT_FLOAT_EQ(rect.x, 20.0f);
    EXPECT_FLOAT_EQ(rect.y, 40.0f);
    EXPECT_FLOAT_EQ(rect.width, 80.0f);
    EXPECT_FLOAT_EQ(rect.height, 60.0f);
}

TEST(CanvasInteractionTests, AWheelZoomsAboutThePointer)
{
    // The anchoring rule, which CanvasView already holds; what this layer adds is turning a notch count into a
    // factor. The property checked here is that the point under the pointer does not move.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    const NLS::Maths::Vector2 anchor = Point(200.0f, 100.0f);
    const NLS::Maths::Vector2 before = view.ScreenToCanvas(anchor);

    const auto result = interaction.OnWheel(anchor, 1.0f);
    EXPECT_TRUE(result.viewChanged);

    const NLS::Maths::Vector2 after = view.ScreenToCanvas(anchor);
    EXPECT_NEAR(after.x, before.x, 1e-2f);
    EXPECT_NEAR(after.y, before.y, 1e-2f);
}

TEST(CanvasInteractionTests, AZeroWheelNotchDoesNothing)
{
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    const float before = view.zoom;
    const auto result = interaction.OnWheel(Point(0.0f, 0.0f), 0.0f);
    EXPECT_FALSE(result.viewChanged);
    EXPECT_FLOAT_EQ(view.zoom, before);
}

TEST(CanvasInteractionTests, CtrlAndShiftMakeTheSameNotchZoomFurther)
{
    // Both directions, because multiplying the exponent rather than the factor is what keeps a zoom-out and a
    // zoom-in symmetric.
    CanvasView plain;
    CanvasInteraction a;
    a.SetView(plain);
    a.OnWheel(Point(0.0f, 0.0f), 1.0f);

    CanvasView boosted;
    CanvasInteraction b;
    b.SetView(boosted);
    b.OnWheel(Point(0.0f, 0.0f), 1.0f, true);

    EXPECT_GT(boosted.zoom, plain.zoom);
}

TEST(CanvasInteractionTests, ZoomAndPanCanBeDrivenWithoutAPointer)
{
    // What a menu item, an arrow key or a scrollbar calls. The anchoring rule stays in one place instead of being
    // reimplemented by whatever needed the zoom.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    const auto zoomed = interaction.ZoomBy(Point(50.0f, 50.0f), 2.0f);
    EXPECT_TRUE(zoomed.viewChanged);
    EXPECT_FLOAT_EQ(view.zoom, 2.0f);

    const auto panned = interaction.PanBy(Point(10.0f, 0.0f));
    EXPECT_TRUE(panned.viewChanged);
}

TEST(CanvasInteractionTests, ASecondPressDuringAGestureIsIgnored)
{
    // How a middle-drag begins on top of a node drag in other frameworks, and here it is deliberately not a new
    // gesture: taking it as one would drop the press position a marquee is derived from.
    CanvasView view;
    CanvasInteraction interaction;
    interaction.SetView(view);

    interaction.OnPointerDown(Point(0.0f, 0.0f), 0u, false, EDragTarget::EmptyCanvas);
    const auto second = interaction.OnPointerDown(Point(5.0f, 5.0f), 256u, false, EDragTarget::Content);

    EXPECT_FALSE(second.consumed);
    EXPECT_EQ(interaction.GetGesture(), ECanvasGesture::Marquee);
}
} // namespace NLS::UI
