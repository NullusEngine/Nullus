#include "UI/Layout/CanvasView.h"

#include <gtest/gtest.h>

#include <cmath>

// The canvas view a node graph sits in: where graph space lands on the surface, and back again.
//
// The four node-graph panels each carried a copy of this arithmetic while imgui_node_editor owned it. These tests
// are about the invariants those copies had to hold and none of them could state: that the two mappings are exact
// inverses, that a pan moves content by the distance the pointer moved, and that a zoom keeps the point under the
// cursor where it is.

namespace NLS::UI
{
namespace
{
    NLS::Maths::Vector2 Point(const float x, const float y)
    {
        return { x, y };
    }

    NLS::Maths::Rect Rect(const float x, const float y, const float width, const float height)
    {
        NLS::Maths::Rect rect;
        rect.x = x;
        rect.y = y;
        rect.width = width;
        rect.height = height;
        return rect;
    }
}

TEST(CanvasViewTests, ANewCanvasMapsCanvasUnitsToPixelsOneForOne)
{
    CanvasView view;
    EXPECT_EQ(view.CanvasToScreen(Point(10.0f, 20.0f)), Point(10.0f, 20.0f));
    EXPECT_EQ(view.ScreenToCanvas(Point(10.0f, 20.0f)), Point(10.0f, 20.0f));
}

TEST(CanvasViewTests, TheTwoMappingsAreExactInverses)
{
    // The property that stops a node from being drawn in one place and clickable in another. Checked across a range
    // of zooms and origins rather than at one setting, because the failure is a rounding step that only appears at
    // some scale factors.
    CanvasView view;
    view.origin = Point(-13.5f, 7.25f);

    for (const float zoom : { 0.1f, 0.37f, 1.0f, 1.7f, 4.3f })
    {
        view.zoom = zoom;
        for (const float x : { -100.0f, -3.0f, 0.0f, 12.5f, 300.0f })
        {
            const NLS::Maths::Vector2 canvas = Point(x, x * 0.5f);
            const NLS::Maths::Vector2 screen = view.CanvasToScreen(canvas);
            const NLS::Maths::Vector2 back = view.ScreenToCanvas(screen);

            EXPECT_NEAR(back.x, canvas.x, 1e-3f) << "zoom=" << zoom << " x=" << x;
            EXPECT_NEAR(back.y, canvas.y, 1e-3f) << "zoom=" << zoom << " x=" << x;
        }
    }
}

TEST(CanvasViewTests, ZoomingScalesTheMapping)
{
    CanvasView view;
    view.zoom = 2.0f;

    EXPECT_EQ(view.CanvasToScreen(Point(10.0f, 0.0f)), Point(20.0f, 0.0f));
    EXPECT_EQ(view.ScreenToCanvas(Point(20.0f, 0.0f)), Point(10.0f, 0.0f));
}

TEST(CanvasViewTests, AZoomKeepsThePointUnderTheCursorWhereItIs)
{
    // The invariant ZoomAt exists for. Without it a zoom moves everything towards the surface origin, and the content
    // the user was looking at slides away from the cursor that asked to look closer at it.
    CanvasView view;
    view.origin = Point(-40.0f, -10.0f);
    view.zoom = 1.0f;

    const NLS::Maths::Vector2 anchor = Point(300.0f, 200.0f);
    const NLS::Maths::Vector2 underAnchorBefore = view.ScreenToCanvas(anchor);

    view.ZoomAt(anchor, 2.5f);

    const NLS::Maths::Vector2 underAnchorAfter = view.ScreenToCanvas(anchor);
    EXPECT_NEAR(underAnchorAfter.x, underAnchorBefore.x, 1e-3f);
    EXPECT_NEAR(underAnchorAfter.y, underAnchorBefore.y, 1e-3f);
}

TEST(CanvasViewTests, AZoomOutAlsoKeepsItsAnchor)
{
    // The same property on the other direction, which is where an implementation that only handled zooming in shows
    // its bug.
    CanvasView view;
    view.zoom = 3.0f;

    const NLS::Maths::Vector2 anchor = Point(120.0f, 340.0f);
    const NLS::Maths::Vector2 before = view.ScreenToCanvas(anchor);

    view.ZoomAt(anchor, 0.25f);

    const NLS::Maths::Vector2 after = view.ScreenToCanvas(anchor);
    EXPECT_NEAR(after.x, before.x, 1e-3f);
    EXPECT_NEAR(after.y, before.y, 1e-3f);
}

TEST(CanvasViewTests, TheZoomIsClamped)
{
    // A zoom of zero collapses the canvas and no hit test can recover the node under a click; a zoom of a thousand
    // makes a one-pixel scroll jump a thousand canvas units.
    CanvasView view;

    view.ZoomAt(Point(10.0f, 10.0f), 1e-6f);
    EXPECT_GE(view.zoom, CanvasView::kMinZoom);

    view.ZoomAt(Point(10.0f, 10.0f), 1e6f);
    EXPECT_LE(view.zoom, CanvasView::kMaxZoom);
}

TEST(CanvasViewTests, ANegativeZoomFactorChangesNothing)
{
    // A factor of zero or below is a caller error, and reflecting the sign would be worse than ignoring it.
    CanvasView view;
    const float before = view.zoom;

    view.ZoomAt(Point(0.0f, 0.0f), 0.0f);
    EXPECT_FLOAT_EQ(view.zoom, before);

    view.ZoomAt(Point(0.0f, 0.0f), -2.0f);
    EXPECT_FLOAT_EQ(view.zoom, before);
}

TEST(CanvasViewTests, APanMovesTheContentByThePixelsThePointerTravelled)
{
    // The delta is in surface pixels and divided by the zoom, so a drag moves the content by the distance the pointer
    // moved whatever the zoom is. Losing that makes a zoomed-in canvas fly across the screen at a drag that looks
    // ordinary.
    CanvasView view;
    view.zoom = 2.0f;

    view.Pan(Point(100.0f, 40.0f));

    // In canvas units the content moved by half the screen delta, which is the same distance on screen.
    EXPECT_NEAR(view.origin.x, -50.0f, 1e-3f);
    EXPECT_NEAR(view.origin.y, -20.0f, 1e-3f);

    // Stated as the property rather than the numbers: a canvas point that was at the surface origin before the pan is
    // one screen delta to the right of it afterwards.
    const NLS::Maths::Vector2 canvas = Point(0.0f, 0.0f);
    EXPECT_NEAR(view.CanvasToScreen(canvas).x, 100.0f, 1e-3f);
    EXPECT_NEAR(view.CanvasToScreen(canvas).y, 40.0f, 1e-3f);
}

TEST(CanvasViewTests, TheVisibleRectIsWhatTheSurfaceShows)
{
    CanvasView view;
    view.origin = Point(10.0f, 20.0f);
    view.zoom = 0.5f;

    // At half zoom a 400x300 surface shows 800x600 canvas units, starting at the origin.
    const NLS::Maths::Rect visible = view.VisibleCanvasRect(Point(400.0f, 300.0f));
    EXPECT_FLOAT_EQ(visible.x, 10.0f);
    EXPECT_FLOAT_EQ(visible.y, 20.0f);
    EXPECT_FLOAT_EQ(visible.width, 800.0f);
    EXPECT_FLOAT_EQ(visible.height, 600.0f);
}

TEST(CanvasViewTests, AVisibilityTestSkipsWhatTheSurfaceDoesNotShow)
{
    // A graph can hold thousands of nodes while the surface shows dozens; laying out and painting the rest is work
    // nothing would see.
    CanvasView view;
    view.zoom = 1.0f;

    const NLS::Maths::Vector2 surface = Point(400.0f, 300.0f);

    EXPECT_TRUE(view.IsVisible(Rect(10.0f, 10.0f, 50.0f, 20.0f), surface));
    EXPECT_FALSE(view.IsVisible(Rect(410.0f, 10.0f, 50.0f, 20.0f), surface));
    EXPECT_FALSE(view.IsVisible(Rect(-100.0f, 10.0f, 50.0f, 20.0f), surface));
}

TEST(CanvasViewTests, ARectangleAtTheEdgeCountsAsNotVisible)
{
    // A node exactly at the boundary contributes no visible pixel, and counting it would defeat the point of the test.
    CanvasView view;

    const NLS::Maths::Vector2 surface = Point(400.0f, 300.0f);
    EXPECT_FALSE(view.IsVisible(Rect(400.0f, 0.0f, 50.0f, 20.0f), surface));
}

TEST(CanvasViewTests, ResetReturnsToTheDefaultView)
{
    CanvasView view;
    view.origin = Point(123.0f, -45.0f);
    view.zoom = 3.0f;

    view.Reset();
    EXPECT_EQ(view.origin, Point(0.0f, 0.0f));
    EXPECT_FLOAT_EQ(view.zoom, 1.0f);
}
} // namespace NLS::UI
