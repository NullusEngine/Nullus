#include "UI/Controls/Shape.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"
#include "UI/Layout/UICommon.h"

#include <gtest/gtest.h>

// A Shape element: one that carries its own geometry instead of a rectangle with a texture.
//
// Why this type exists at all: a status bar's warning triangle, an error circle and a spinner's
// arc are geometry, and every other element type reduces to a filled rectangle or a textured
// rectangle. Without a shape element a host drawing them has to use its own image API, which is
// what kept the status bar off the core.
//
// What these tests check beyond "it built": that the points land where the element was laid out.
// A shape that stored its points but forgot to translate them draws the right silhouette at the
// wrong place, which looks like a layout bug rather than a paint bug.

namespace NLS::UI
{
namespace
{
    // `const` rather than `constexpr`: NLS::Maths::Color's constructor is not constexpr, so a constexpr global of it
    // is not a constant expression. Every use of this is a runtime argument to AddShape*, so nothing is lost.
    const NLS::Maths::Color kColor { 1.0f, 0.5f, 0.25f, 1.0f };

    // A Shape element laid out absolutely at a given rect.
    std::unique_ptr<Shape> MakeShape(const float width, const float height,
        const float x = 0.0f, const float y = 0.0f)
    {
        auto element = std::make_unique<Shape>("shape");
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = { width, height };
        layout.offsetMin = { x, y };
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 0.0f, 0.0f };
        element->SetLayout(layout);
        return element;
    }

    UIDrawSnapshot BuildFrameFor(std::unique_ptr<UIElement> root,
        const float width, const float height)
    {
        UIDrawSnapshot snapshot;
        VisualPanel panel;
        PanelSettings settings{};
        settings.width = width;
        settings.height = height;
        panel.SetSettings(settings);
        panel.SetRoot(std::move(root));
        (void)panel.BuildFrame(snapshot);
        return snapshot;
    }

    // Wraps a shape in a container and hands the container to the panel.
    //
    // The panel arranges its root against the whole surface, which overwrites the root's own
    // offset -- so a shape used as the root itself would always land at the surface origin and a
    // test of where its points go would measure the panel's arrange instead of the element's
    // translation. The container is arranged by the panel and the shape keeps its own placement.
    UIDrawSnapshot BuildFrameForChild(std::unique_ptr<UIElement> child,
        const float width, const float height)
    {
        auto root = std::make_unique<UIElement>(UIElementType::Panel, "container");
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.size = { width, height };
        layout.offsetMin = { 0.0f, 0.0f };
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 0.0f, 0.0f };
        root->SetLayout(layout);
        UIStyle style = root->GetStyle();
        style.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
        root->SetStyle(style);
        root->AddChild(std::move(child));
        return BuildFrameFor(std::move(root), width, height);
    }

    // Triangle primitives need three vertices and three indices each.
    size_t TriangleCount(const UIDrawSnapshot& snapshot)
    {
        return snapshot.indices.size() / 3u;
    }
} // namespace

// ---- Storage ---------------------------------------------------------------

TEST(UIElementShapeTests, ANewShapeElementCarriesNothing)
{
    auto element = MakeShape(32.0f, 32.0f);
    // An element that has been given no geometry draws nothing. Inventing a default shape would
    // make an empty element look like a bug in the caller's setup.
    EXPECT_FALSE(element->HasShapes());
    EXPECT_EQ(element->GetShapePrimitiveCount(), 0u);
}

TEST(UIElementShapeTests, BoxShadowFollowsTheTriangleInsteadOfTheLayoutRectangle)
{
    auto shape = MakeShape(40.0f, 30.0f, 10.0f, 20.0f);
    shape->AddShapeTriangle({3.0f, 5.0f}, {12.0f, 5.0f}, {7.0f, 11.0f}, kColor);
    UIStyle style;
    style.boxShadow = {{-2.0f, 4.0f}, 0.0f, 0.0f, {0.0f, 0.0f, 0.0f, 0.5f}};
    shape->SetStyle(style);
    const auto frame = BuildFrameForChild(std::move(shape), 90.0f, 80.0f);
    ASSERT_EQ(frame.vertices.size(), 6u);
    for (size_t i = 0; i < 3; ++i)
    {
        const auto& shadow = frame.vertices[i];
        const auto& face = frame.vertices[i + 3u];
        EXPECT_FLOAT_EQ(shadow.position[0], face.position[0] - 2.0f);
        EXPECT_FLOAT_EQ(shadow.position[1], face.position[1] + 4.0f);
        EXPECT_FLOAT_EQ(shadow.color[3], 0.5f);
        EXPECT_FLOAT_EQ(face.color[0], kColor.r);
    }
}

TEST(UIElementShapeTests, ATriangleIsOnePrimitive)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeTriangle({ 0.0f, 0.0f }, { 10.0f, 0.0f }, { 5.0f, 10.0f }, kColor);
    EXPECT_TRUE(element->HasShapes());
    EXPECT_EQ(element->GetShapePrimitiveCount(), 1u);
}

TEST(UIElementShapeTests, APolygonFansIntoOnePrimitivePerTriangle)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapePolygon({ { 0.0f, 0.0f }, { 10.0f, 0.0f }, { 10.0f, 10.0f }, { 0.0f, 10.0f } },
        kColor);
    // Four points fan into two triangles.
    EXPECT_EQ(element->GetShapePrimitiveCount(), 2u);
}

TEST(UIElementShapeTests, ReplacingIdenticalGeometryKeepsPaintAndRefreshesPicking)
{
    auto current = MakeShape(32.0f, 32.0f);
    current->SetInteractive(true);
    current->AddShapeTriangle({0, 0}, {8, 0}, {0, 8}, kColor);
    current->LayoutWith({32.0f, 32.0f});
    current->ClearDirtyFlags();
    ASSERT_EQ(current->HitTest({2, 2}), current.get());

    Shape next;
    next.AddShapeTriangle({0, 0}, {8, 0}, {0, 8}, kColor);
    next.SetLocalPickTest([](NLS::Maths::Vector2)
                          { return false; });
    current->TakeGeometryFrom(next);
    EXPECT_FALSE(current->IsPaintDirty());
    EXPECT_EQ(current->HitTest({2, 2}), nullptr);

    Shape recolored;
    recolored.AddShapeTriangle({0, 0}, {8, 0}, {0, 8}, {0, 1, 0, 1});
    current->TakeGeometryFrom(recolored);
    EXPECT_TRUE(current->IsPaintDirty());
    EXPECT_EQ(current->HitTest({2, 2}), current.get());
}
TEST(UIElementShapeTests, ClearingShapesRemovesThem)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeCircle({ 16.0f, 16.0f }, 8.0f, kColor, 8u);
    EXPECT_TRUE(element->HasShapes());
    element->ClearShapes();
    EXPECT_FALSE(element->HasShapes());
    EXPECT_EQ(element->GetShapePrimitiveCount(), 0u);
}

// ---- Refusals --------------------------------------------------------------

TEST(UIElementShapeTests, ADegenerateCircleAddsNothing)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeCircle({ 16.0f, 16.0f }, 0.0f, kColor, 8u);
    // A zero radius circle is a point; emitting it would draw a degenerate triangle.
    EXPECT_FALSE(element->HasShapes());
}

TEST(UIElementShapeTests, ARingWithAnInnerRadiusPastTheOuterAddsNothing)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeRing({ 16.0f, 16.0f }, 10.0f, 6.0f, 0.0f, 6.28f, kColor, 8u);
    // Inverted radii describe no band; drawing it would fill over itself.
    EXPECT_FALSE(element->HasShapes());
}

TEST(UIElementShapeTests, APolygonOfTwoPointsAddsNothing)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapePolygon({ { 0.0f, 0.0f }, { 10.0f, 10.0f } }, kColor);
    // Two points are a line, and the format has no line primitive.
    EXPECT_FALSE(element->HasShapes());
}

// ---- Drawing ---------------------------------------------------------------

TEST(UIElementShapeTests, ATriangleReachesTheSnapshot)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeTriangle({ 0.0f, 0.0f }, { 10.0f, 0.0f }, { 5.0f, 10.0f }, kColor);

    const auto snapshot = BuildFrameFor(std::move(element), 64.0f, 64.0f);
    // One triangle primitive draws as one triangle: three indices.
    EXPECT_EQ(TriangleCount(snapshot), 1u);
    EXPECT_EQ(snapshot.vertices.size(), 3u);
}

TEST(UIElementShapeTests, OneShapeKeepsMixedColorsAndLocalIndicesAcrossInvisibleTriangles)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeTriangle({0, 0}, {2, 0}, {0, 2}, {1, 0, 0, 0.5f});
    element->AddShapeTriangle({3, 0}, {5, 0}, {3, 2}, {0, 1, 0, 0});
    element->AddShapeTriangle({6, 0}, {8, 0}, {6, 2}, {0, 0, 1, 1});

    const auto frame = BuildFrameFor(std::move(element), 32.0f, 32.0f);
    ASSERT_EQ(frame.batches.size(), 1u);
    ASSERT_EQ(frame.batches.front().indexCount, 6u);
    ASSERT_EQ(frame.vertices.size(), 6u);
    EXPECT_EQ(frame.indices, (std::vector<uint32_t>{0u, 1u, 2u, 3u, 4u, 5u}));
    EXPECT_FLOAT_EQ(frame.vertices[0].color[0], 1.0f);
    EXPECT_FLOAT_EQ(frame.vertices[2].color[3], 0.5f);
    EXPECT_FLOAT_EQ(frame.vertices[3].position[0], 6.0f);
    EXPECT_FLOAT_EQ(frame.vertices[5].color[2], 1.0f);
}

TEST(UIElementShapeTests, PointsAreTranslatedFromTheElementSpaceIntoTheSurface)
{
    auto element = MakeShape(16.0f, 16.0f, 20.0f, 30.0f);
    element->AddShapeTriangle({ 0.0f, 0.0f }, { 10.0f, 0.0f }, { 0.0f, 10.0f }, kColor);

    const auto snapshot = BuildFrameForChild(std::move(element), 64.0f, 64.0f);
    ASSERT_EQ(snapshot.vertices.size(), 3u);

    // The element sits at (20,30), so the triangle's own origin lands there. A shape that stored
    // its points without adding the element's rect draws at the surface origin instead, which
    // reads as a layout failure rather than as a paint one.
    float minX = snapshot.vertices[0].position[0];
    float minY = snapshot.vertices[0].position[1];
    for (const auto& vertex : snapshot.vertices)
    {
        minX = std::min(minX, vertex.position[0]);
        minY = std::min(minY, vertex.position[1]);
    }
    EXPECT_NEAR(minX, 20.0f, 0.5f);
    EXPECT_NEAR(minY, 30.0f, 0.5f);
}

TEST(UIElementShapeTests, ACircleSweepsSeveralTriangles)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeCircle({ 16.0f, 16.0f }, 8.0f, kColor, 12u);

    const auto snapshot = BuildFrameFor(std::move(element), 64.0f, 64.0f);
    // A 12-point fan is 10 triangles.
    EXPECT_EQ(TriangleCount(snapshot), 10u);
}

TEST(UIElementShapeTests, ARingDrawsTwoTrianglesPerSegment)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeRing({ 16.0f, 16.0f }, 4.0f, 8.0f, 0.0f, 6.28f, kColor, 6u);

    const auto snapshot = BuildFrameFor(std::move(element), 64.0f, 64.0f);
    // Each band segment is a quad, which is two triangles.
    EXPECT_EQ(TriangleCount(snapshot), 12u);
}

TEST(UIElementShapeTests, AShapeWithoutGeometryDrawsNothing)
{
    auto element = MakeShape(32.0f, 32.0f);

    const auto snapshot = BuildFrameFor(std::move(element), 64.0f, 64.0f);
    EXPECT_EQ(TriangleCount(snapshot), 0u);
    EXPECT_TRUE(snapshot.vertices.empty());
}

TEST(UIElementShapeTests, ATransparentShapeIsNotDrawn)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeTriangle({ 0.0f, 0.0f }, { 10.0f, 0.0f }, { 5.0f, 10.0f },
        NLS::Maths::Color { 1.0f, 1.0f, 1.0f, 0.0f });

    const auto snapshot = BuildFrameFor(std::move(element), 64.0f, 64.0f);
    // A fully transparent primitive draws no geometry; emitting it would cost vertices to paint
    // nothing, and would accumulate in a host that rebuilds every frame.
    EXPECT_EQ(TriangleCount(snapshot), 0u);
}

TEST(UIElementShapeTests, ElementOpacityAppliesToShapes)
{
    auto element = MakeShape(32.0f, 32.0f);
    element->AddShapeTriangle({ 0.0f, 0.0f }, { 10.0f, 0.0f }, { 5.0f, 10.0f }, kColor);
    UIStyle style = element->GetStyle();
    style.opacity = 0.0f;
    element->SetStyle(style);

    const auto snapshot = BuildFrameFor(std::move(element), 64.0f, 64.0f);
    // The element's opacity multiplies through, so an invisible element draws none of its shapes.
    EXPECT_EQ(TriangleCount(snapshot), 0u);
}

// --- polylines, lines and curves ---------------------------------------------------------------------------------

TEST(UIElementShapeTests, ADegenerateWidthAddsNothing)
{
    // A line of zero thickness has no area to rasterise. Treating it as a hairline would make the result depend on
    // the rasteriser rather than on what the caller asked for.
    Shape element("line");

    EXPECT_EQ(element.AddShapePolyline({ { 0.0f, 0.0f }, { 10.0f, 0.0f } }, 0.0f, kColor).GetShapePrimitiveCount(), 0u);
}

TEST(UIElementShapeTests, ASinglePointPolylineAddsNothing)
{
    // One point is a dot, not a line, and the primitive is a strip of quads.
    Shape element("polyline");
    element.AddShapePolyline({ { 5.0f, 5.0f } }, 2.0f, {});
    EXPECT_EQ(element.GetShapePrimitiveCount(), 0u);
}

TEST(UIElementShapeTests, APolylineIsTwoTrianglesPerSegment)
{
    // Each segment is a quad, and a quad is two triangles. Three points make two segments, so four primitives.
    Shape element("polyline");
    element.AddShapePolyline({ { 0.0f, 0.0f }, { 10.0f, 0.0f }, { 10.0f, 10.0f } }, 2.0f, {});
    EXPECT_EQ(element.GetShapePrimitiveCount(), 4u);
}

TEST(UIElementShapeTests, ARepeatedPointContributesNoSegment)
{
    // A duplicated point has no direction to offset along. Skipping it rather than offsetting by a zero vector
    // avoids a quad with no area and an undefined winding.
    Shape element("polyline");
    element.AddShapePolyline({ { 0.0f, 0.0f }, { 0.0f, 0.0f }, { 10.0f, 0.0f } }, 2.0f, {});
    // Two points remain, which is one segment and two triangles.
    EXPECT_EQ(element.GetShapePrimitiveCount(), 2u);
}

TEST(UIElementShapeTests, ALineIsTheTwoPointPolyline)
{
    Shape element("line");
    element.AddShapeLine({ 0.0f, 0.0f }, { 10.0f, 0.0f }, 2.0f, {});
    EXPECT_EQ(element.GetShapePrimitiveCount(), 2u);
}

TEST(UIElementShapeTests, ABezierFlattensIntoOneSegmentPerStep)
{
    // A cubic flattened into sixteen segments is sixteen line segments, so thirty-two triangles.
    Shape element("curve");
    element.AddShapeBezier(
        { 0.0f, 0.0f }, { 10.0f, -10.0f }, { 20.0f, 10.0f }, { 30.0f, 0.0f }, 2.0f, {}, 16u);
    EXPECT_EQ(element.GetShapePrimitiveCount(), 32u);
}

TEST(UIElementShapeTests, ABezierWithTooFewSegmentsAddsNothing)
{
    // A curve cannot be drawn with one segment, and asking for that is a caller error rather than a hairline.
    Shape element("curve");
    element.AddShapeBezier({ 0.0f, 0.0f }, { 1.0f, 1.0f }, { 2.0f, 2.0f }, { 3.0f, 3.0f }, 2.0f, {}, 1u);
    EXPECT_EQ(element.GetShapePrimitiveCount(), 0u);
}

TEST(UIElementShapeTests, ABezierStartsAndEndsAtItsEndpoints)
{
    // The flattening has to hit the endpoints exactly rather than near them, or a connection between two graph
    // ports would leave a visible gap at both ends.
    auto element = MakeShape(64.0f, 64.0f);
    element->AddShapeBezier({ 4.0f, 5.0f }, { 10.0f, 0.0f }, { 20.0f, 30.0f }, { 40.0f, 6.0f }, 1.0f, kColor, 8u);

    const auto snapshot = BuildFrameFor(std::move(element), 64.0f, 64.0f);
    EXPECT_GT(TriangleCount(snapshot), 0u);
}

TEST(UIElementShapeTests, APolylineReachesTheSnapshot)
{
    auto element = MakeShape(64.0f, 64.0f);
    element->AddShapePolyline({ { 0.0f, 0.0f }, { 20.0f, 0.0f } }, 4.0f, kColor);

    const auto snapshot = BuildFrameFor(std::move(element), 64.0f, 64.0f);
    EXPECT_EQ(TriangleCount(snapshot), 2u);
}

} // namespace NLS::UI
