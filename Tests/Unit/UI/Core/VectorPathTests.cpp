#include "UI/Controls/VectorImage.h"
#include "UI/Rendering/UIVectorPath.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>

namespace
{
using namespace NLS::UI;
using namespace NLS::Maths;

TEST(Painter2DTests, FillsARectangleWithTriangles)
{
    UIVectorPath path;
    path.AddRectangle({ 0.0f, 0.0f, 10.0f, 10.0f });

    UIVectorPaintOptions options;
    options.fill = { 1.0f, 0.0f, 0.0f, 1.0f };
    options.offset = { 20.0f, 30.0f };
    options.clipIndex = 3u;
    options.sortKey = 7u;

    UIDrawSnapshot snapshot;
    const auto triangles = Painter2D::Render(snapshot, path, options);
    EXPECT_EQ(triangles, 2u);
    ASSERT_EQ(snapshot.vertices.size(), 6u);
    ASSERT_EQ(snapshot.batches.size(), 2u);
    for (const auto& vertex : snapshot.vertices)
    {
        EXPECT_GE(vertex.position[0], 20.0f);
        EXPECT_LE(vertex.position[0], 30.0f);
        EXPECT_GE(vertex.position[1], 30.0f);
        EXPECT_LE(vertex.position[1], 40.0f);
        EXPECT_FLOAT_EQ(vertex.color[0], 1.0f);
    }
    for (const auto& batch : snapshot.batches)
    {
        EXPECT_EQ(batch.clipIndex, 3u);
        EXPECT_EQ(batch.sortKey, 7u);
    }
}

TEST(Painter2DTests, StrokesALineWithRoundCapsAndJoins)
{
    UIVectorPath path;
    path.MoveTo({ 0.0f, 0.0f });
    path.LineTo({ 10.0f, 0.0f });

    UIVectorPaintOptions options;
    options.stroke = { 0.0f, 0.0f, 1.0f, 1.0f };
    options.strokeWidth = 2.0f;

    UIDrawSnapshot snapshot;
    EXPECT_GT(Painter2D::Render(snapshot, path, options), 0u);
    ASSERT_FALSE(snapshot.vertices.empty());
    for (const auto& vertex : snapshot.vertices)
    {
        EXPECT_GE(vertex.position[0], -1.01f);
        EXPECT_LE(vertex.position[0], 11.01f);
        EXPECT_GE(vertex.position[1], -1.01f);
        EXPECT_LE(vertex.position[1], 1.01f);
        EXPECT_FLOAT_EQ(vertex.color[2], 1.0f);
    }
}

TEST(Painter2DTests, FlattensACubicCurveWithinItsBounds)
{
    UIVectorPath path;
    path.MoveTo({ 0.0f, 0.0f });
    path.CubicTo({ 0.0f, 10.0f }, { 10.0f, 10.0f }, { 10.0f, 0.0f });

    UIVectorPaintOptions options;
    options.fill = { 1.0f, 1.0f, 1.0f, 1.0f };
    options.tolerance = 0.1f;

    UIDrawSnapshot snapshot;
    EXPECT_GT(Painter2D::Render(snapshot, path, options), 0u);
    ASSERT_FALSE(snapshot.vertices.empty());
    for (const auto& vertex : snapshot.vertices)
    {
        EXPECT_GE(vertex.position[0], -0.01f);
        EXPECT_LE(vertex.position[0], 10.01f);
        EXPECT_GE(vertex.position[1], -0.01f);
        EXPECT_LE(vertex.position[1], 7.51f);
    }
}

TEST(Painter2DTests, AnEmptyPathEmitsNothing)
{
    UIVectorPath path;
    UIVectorPaintOptions options;
    options.fill = { 1.0f, 0.0f, 0.0f, 1.0f };
    UIDrawSnapshot snapshot;
    EXPECT_EQ(Painter2D::Render(snapshot, path, options), 0u);
    EXPECT_TRUE(snapshot.vertices.empty());
    EXPECT_TRUE(snapshot.batches.empty());
}

TEST(VectorImageTests, MapsTheViewBoxOntoTheLayoutRect)
{
    VectorImage image("icon");
    image.SetViewBox({ 10.0f, 10.0f });
    UIVectorPath path;
    path.AddRectangle({ 0.0f, 0.0f, 10.0f, 10.0f });
    image.SetPath(path);
    image.SetFillColor({ 1.0f, 0.0f, 0.0f, 1.0f });

    UILayoutParams layout;
    layout.size = { 40.0f, 40.0f };
    image.SetLayout(layout);
    image.LayoutWith({ 40.0f, 40.0f });

    UIDrawSnapshot snapshot;
    image.BuildDrawSnapshot(snapshot);
    ASSERT_FALSE(snapshot.vertices.empty());
    for (const auto& vertex : snapshot.vertices)
    {
        EXPECT_GE(vertex.position[0], -0.01f);
        EXPECT_LE(vertex.position[0], 40.01f);
        EXPECT_GE(vertex.position[1], -0.01f);
        EXPECT_LE(vertex.position[1], 40.01f);
        EXPECT_FLOAT_EQ(vertex.color[0], 1.0f);
    }
}

TEST(VectorPathDataTests, EveryCommandRoundTripsThroughText)
{
    UIVectorPath path;
    path.MoveTo({ 1.0f, 2.0f });
    path.LineTo({ 3.0f, 4.0f });
    path.QuadraticTo({ 5.0f, 6.0f }, { 7.0f, 8.0f });
    path.CubicTo({ 9.0f, 10.0f }, { 11.0f, 12.0f }, { 13.0f, 14.0f });
    path.Close();

    const std::string text = WriteVectorPathData(path);
    EXPECT_EQ(text, "M 1 2 L 3 4 Q 5 6 7 8 C 9 10 11 12 13 14 Z");

    UIVectorPath parsed;
    ASSERT_TRUE(ParseVectorPathData(text, parsed));
    const auto& expected = path.GetSegments();
    const auto& actual = parsed.GetSegments();
    ASSERT_EQ(actual.size(), expected.size());
    for (size_t index = 0u; index < expected.size(); ++index)
    {
        EXPECT_EQ(actual[index].command, expected[index].command);
        EXPECT_FLOAT_EQ(actual[index].p0.x, expected[index].p0.x);
        EXPECT_FLOAT_EQ(actual[index].p0.y, expected[index].p0.y);
        EXPECT_FLOAT_EQ(actual[index].p1.x, expected[index].p1.x);
        EXPECT_FLOAT_EQ(actual[index].p1.y, expected[index].p1.y);
        EXPECT_FLOAT_EQ(actual[index].p2.x, expected[index].p2.x);
        EXPECT_FLOAT_EQ(actual[index].p2.y, expected[index].p2.y);
    }
}

TEST(VectorPathDataTests, ImplicitRepeatedCoordinatesContinueAsLines)
{
    UIVectorPath path;
    ASSERT_TRUE(ParseVectorPathData("M 0 0 10 0 10 10 Z", path));
    const auto& segments = path.GetSegments();
    ASSERT_EQ(segments.size(), 4u);
    EXPECT_EQ(segments[0].command, UIVectorPathCommand::MoveTo);
    EXPECT_EQ(segments[1].command, UIVectorPathCommand::LineTo);
    EXPECT_FLOAT_EQ(segments[1].p0.x, 10.0f);
    EXPECT_EQ(segments[2].command, UIVectorPathCommand::LineTo);
    EXPECT_FLOAT_EQ(segments[2].p0.y, 10.0f);
    EXPECT_EQ(segments[3].command, UIVectorPathCommand::Close);
}

TEST(VectorPathDataTests, RelativeAndAxisCommandsResolveAgainstThePen)
{
    UIVectorPath path;
    ASSERT_TRUE(ParseVectorPathData("m 10 10 l 5 0 v 5 h -5 z", path));
    const auto& segments = path.GetSegments();
    ASSERT_EQ(segments.size(), 5u);
    EXPECT_EQ(segments[0].command, UIVectorPathCommand::MoveTo);
    EXPECT_FLOAT_EQ(segments[0].p0.x, 10.0f);
    EXPECT_FLOAT_EQ(segments[0].p0.y, 10.0f);
    EXPECT_EQ(segments[1].command, UIVectorPathCommand::LineTo);
    EXPECT_FLOAT_EQ(segments[1].p0.x, 15.0f);
    EXPECT_FLOAT_EQ(segments[1].p0.y, 10.0f);
    EXPECT_FLOAT_EQ(segments[2].p0.x, 15.0f);
    EXPECT_FLOAT_EQ(segments[2].p0.y, 15.0f);
    EXPECT_FLOAT_EQ(segments[3].p0.x, 10.0f);
    EXPECT_FLOAT_EQ(segments[3].p0.y, 15.0f);
    EXPECT_EQ(segments[4].command, UIVectorPathCommand::Close);
}

TEST(VectorPathDataTests, SmoothCurvesReflectThePreviousControlPoint)
{
    UIVectorPath cubic;
    ASSERT_TRUE(ParseVectorPathData("M 0 0 C 0 10 10 10 10 0 S 20 -10 20 0", cubic));
    const auto& cubicSegments = cubic.GetSegments();
    ASSERT_EQ(cubicSegments.size(), 3u);
    EXPECT_EQ(cubicSegments[2].command, UIVectorPathCommand::CubicTo);
    EXPECT_FLOAT_EQ(cubicSegments[2].p0.x, 10.0f);
    EXPECT_FLOAT_EQ(cubicSegments[2].p0.y, -10.0f);
    EXPECT_FLOAT_EQ(cubicSegments[2].p1.x, 20.0f);
    EXPECT_FLOAT_EQ(cubicSegments[2].p1.y, -10.0f);

    UIVectorPath quadratic;
    ASSERT_TRUE(ParseVectorPathData("M 0 0 Q 5 10 10 0 T 20 0", quadratic));
    const auto& quadSegments = quadratic.GetSegments();
    ASSERT_EQ(quadSegments.size(), 3u);
    EXPECT_EQ(quadSegments[2].command, UIVectorPathCommand::QuadraticTo);
    EXPECT_FLOAT_EQ(quadSegments[2].p0.x, 15.0f);
    EXPECT_FLOAT_EQ(quadSegments[2].p0.y, -10.0f);
    EXPECT_FLOAT_EQ(quadSegments[2].p1.x, 20.0f);
    EXPECT_FLOAT_EQ(quadSegments[2].p1.y, 0.0f);
}

TEST(VectorPathDataTests, ArcsBecomeBoundedCubicSegments)
{
    UIVectorPath path;
    ASSERT_TRUE(ParseVectorPathData("M 10 0 A 10 10 0 0 1 0 10", path));
    const auto& segments = path.GetSegments();
    ASSERT_GE(segments.size(), 2u);
    EXPECT_EQ(segments[0].command, UIVectorPathCommand::MoveTo);
    for (size_t index = 1u; index < segments.size(); ++index)
    {
        EXPECT_EQ(segments[index].command, UIVectorPathCommand::CubicTo);
        const auto& end = segments[index].p2;
        EXPECT_GE(end.x, -0.01f);
        EXPECT_LE(end.x, 10.01f);
        EXPECT_GE(end.y, -0.01f);
        EXPECT_LE(end.y, 10.01f);
    }
    EXPECT_FLOAT_EQ(segments.back().p2.x, 0.0f);
    EXPECT_FLOAT_EQ(segments.back().p2.y, 10.0f);
}

TEST(VectorPathDataTests, MalformedPathsAreRejected)
{
    UIVectorPath path;
    EXPECT_FALSE(ParseVectorPathData("M 0", path));
    EXPECT_FALSE(ParseVectorPathData("M 0 0 X 1 1", path));
    EXPECT_FALSE(ParseVectorPathData("0 0", path));
    EXPECT_FALSE(ParseVectorPathData("M 0 0 A 10 10 0 2 1 5 5", path));
    EXPECT_TRUE(path.IsEmpty());
}

TEST(VectorPathDataTests, ProgrammaticPathSerializesIntoTheDocumentForm)
{
    VectorImage image("icon");
    UIVectorPath path;
    path.AddRectangle({ 0.0f, 0.0f, 4.0f, 4.0f });
    image.SetPath(path);
    EXPECT_EQ(image.GetPathData(), "M 0 0 L 4 0 L 4 4 L 0 4 Z");
    image.SetFillColor({ 0.5f, 0.25f, 0.125f, 1.0f });
    EXPECT_EQ(image.GetFillColorText(), "#804020FF");
}

TEST(VectorImageTests, ScaleModeDefaultsToFitAndStretchDistorts)
{
    // Image defaults to ScaleToFit, and a vector image follows the same scale mode:
    // a square view box in a 40x20 rect fits centred at 20x20 by default, stretches only when
    // the mode says so, and overflows (clipped) under Cover.
    const auto paintBounds = [](VectorImage& image)
    {
        UILayoutParams layout;
        layout.size = { 40.0f, 20.0f };
        image.SetLayout(layout);
        image.LayoutWith({ 40.0f, 20.0f });
        UIDrawSnapshot snapshot;
        image.BuildDrawSnapshot(snapshot);
        float minX = 0.0f;
        float maxX = 0.0f;
        float minY = 0.0f;
        float maxY = 0.0f;
        bool clipped = false;
        for (const auto& batch : snapshot.batches)
            clipped |= batch.clipIndex != UIClipIndexNone;
        bool first = true;
        for (const auto& vertex : snapshot.vertices)
        {
            if (first)
            {
                minX = maxX = vertex.position[0];
                minY = maxY = vertex.position[1];
                first = false;
                continue;
            }
            minX = (std::min)(minX, vertex.position[0]);
            maxX = (std::max)(maxX, vertex.position[0]);
            minY = (std::min)(minY, vertex.position[1]);
            maxY = (std::max)(maxY, vertex.position[1]);
        }
        return std::array<float, 5>{minX, minY, maxX, maxY, clipped ? 1.0f : 0.0f};
    };

    VectorImage image("icon");
    image.SetViewBox({ 10.0f, 10.0f });
    UIVectorPath path;
    path.AddRectangle({ 0.0f, 0.0f, 10.0f, 10.0f });
    image.SetPath(path);

    EXPECT_EQ(image.GetScaleMode(), EImageFit::Contain);
    const auto fitted = paintBounds(image);
    EXPECT_NEAR(fitted[0], 10.0f, 0.1f);
    EXPECT_NEAR(fitted[2], 30.0f, 0.1f);
    EXPECT_NEAR(fitted[1], 0.0f, 0.1f);
    EXPECT_NEAR(fitted[3], 20.0f, 0.1f);

    image.SetScaleMode(EImageFit::Stretch);
    const auto stretched = paintBounds(image);
    EXPECT_NEAR(stretched[0], 0.0f, 0.1f);
    EXPECT_NEAR(stretched[2], 40.0f, 0.1f);

    image.SetScaleMode(EImageFit::Cover);
    const auto covered = paintBounds(image);
    // Cover takes the larger axis scale (40/10=4 over 20/10=2): the square overflows
    // vertically by 10px on each side and is clipped to the rect.
    EXPECT_NEAR(covered[0], 0.0f, 0.1f);
    EXPECT_NEAR(covered[2], 40.0f, 0.1f);
    EXPECT_NEAR(covered[1], -10.0f, 0.1f);
    EXPECT_NEAR(covered[3], 30.0f, 0.1f);
    EXPECT_FLOAT_EQ(covered[4], 1.0f);
}
}
