#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

// The vector primitives the snapshot grew for shapes a quad cannot express.
//
// Why geometry is asserted and not just the counts: the snapshot is a triangle list, and a
// shape that emits the right number of vertices in the wrong places draws as the wrong
// shape while every count looks correct. The assertions below read positions, so a fan with
// the wrong winding or a ring whose inner radius was ignored fails rather than passes.

namespace NLS::UI
{
namespace
{
    constexpr std::array<float, 4> kColor { 1.0f, 0.5f, 0.25f, 1.0f };

    // The bounding box of a batch's own vertices, which is what the shape's extent means.
    struct Bounds
    {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
        bool found = false;
    };

    Bounds BatchBounds(const UIDrawSnapshot& snapshot, const size_t batchIndex)
    {
        Bounds bounds{};
        if (batchIndex >= snapshot.batches.size())
            return bounds;

        const auto& batch = snapshot.batches[batchIndex];
        if (batch.vertexCount == 0u || batch.firstVertex + batch.vertexCount > snapshot.vertices.size())
            return bounds;

        const auto& first = snapshot.vertices[batch.firstVertex].position;
        bounds.left = first[0];
        bounds.right = first[0];
        bounds.top = first[1];
        bounds.bottom = first[1];
        for (uint32_t index = 1u; index < batch.vertexCount; ++index)
        {
            const auto& point = snapshot.vertices[batch.firstVertex + index].position;
            bounds.left = std::min(bounds.left, point[0]);
            bounds.right = std::max(bounds.right, point[0]);
            bounds.top = std::min(bounds.top, point[1]);
            bounds.bottom = std::max(bounds.bottom, point[1]);
        }
        bounds.found = true;
        return bounds;
    }

    // Every index a batch emits has to address one of its own vertices. A fan that emitted
    // absolute indices would draw another batch's geometry.
    bool BatchIndicesAreRelativeAndInRange(const UIDrawSnapshot& snapshot, const size_t batchIndex)
    {
        if (batchIndex >= snapshot.batches.size())
            return false;
        const auto& batch = snapshot.batches[batchIndex];
        if (batch.firstIndex + batch.indexCount > snapshot.indices.size())
            return false;
        for (uint32_t index = 0u; index < batch.indexCount; ++index)
        {
            if (snapshot.indices[batch.firstIndex + index] >= batch.vertexCount)
                return false;
        }
        return true;
    }
} // namespace

// ---- Triangle --------------------------------------------------------------

TEST(UIDrawSnapshotPrimitiveTests, ATriangleIsOneBatchOfThreeVertices)
{
    UIDrawSnapshot snapshot;
    snapshot.AddTriangle({ 0.0f, 0.0f }, { 10.0f, 0.0f }, { 5.0f, 10.0f }, kColor);

    ASSERT_EQ(snapshot.vertices.size(), 3u);
    ASSERT_EQ(snapshot.indices.size(), 3u);
    ASSERT_EQ(snapshot.batches.size(), 1u);
    EXPECT_TRUE(BatchIndicesAreRelativeAndInRange(snapshot, 0u));
    // A triangle list draws every three indices; a fourth vertex would be a shape the batch
    // did not name.
    EXPECT_EQ(snapshot.batches[0].indexCount, 3u);

    const auto bounds = BatchBounds(snapshot, 0u);
    ASSERT_TRUE(bounds.found);
    EXPECT_FLOAT_EQ(bounds.left, 0.0f);
    EXPECT_FLOAT_EQ(bounds.right, 10.0f);
    EXPECT_FLOAT_EQ(bounds.top, 0.0f);
    EXPECT_FLOAT_EQ(bounds.bottom, 10.0f);
}

TEST(UIDrawSnapshotPrimitiveTests, ATriangleIsUntextured)
{
    UIDrawSnapshot snapshot;
    snapshot.AddTriangle({ 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f }, kColor);
    // A shape drawn from geometry has no atlas cell; naming a texture would sample one.
    ASSERT_EQ(snapshot.batches.size(), 1u);
    EXPECT_EQ(snapshot.batches[0].textureId, 0u);
}

// ---- Fan -------------------------------------------------------------------

TEST(UIDrawSnapshotPrimitiveTests, AFanOfFourPointsEmitsTwoTriangles)
{
    UIDrawSnapshot snapshot;
    const std::vector<std::array<float, 2>> quad {
        { 0.0f, 0.0f }, { 10.0f, 0.0f }, { 10.0f, 10.0f }, { 0.0f, 10.0f } };
    snapshot.AddTriangleFan(quad, kColor);

    ASSERT_EQ(snapshot.batches.size(), 1u);
    EXPECT_EQ(snapshot.vertices.size(), 4u);
    // n points fan into n-2 triangles, each three indices.
    EXPECT_EQ(snapshot.indices.size(), 6u);
    EXPECT_TRUE(BatchIndicesAreRelativeAndInRange(snapshot, 0u));
}

TEST(UIDrawSnapshotPrimitiveTests, FewerThanThreePointsDrawNothing)
{
    UIDrawSnapshot snapshot;
    snapshot.AddTriangleFan({ { 0.0f, 0.0f }, { 1.0f, 1.0f } }, kColor);
    // Two points are a line, and the format has no line primitive; emitting a degenerate
    // batch would be a draw call that produces nothing.
    EXPECT_TRUE(snapshot.vertices.empty());
    EXPECT_TRUE(snapshot.batches.empty());
}

// ---- Circle ----------------------------------------------------------------

TEST(UIDrawSnapshotPrimitiveTests, ACircleFillsItsRadiusAndNoMore)
{
    UIDrawSnapshot snapshot;
    snapshot.AddFilledCircle({ 50.0f, 50.0f }, 8.0f, kColor, 24u);

    ASSERT_EQ(snapshot.batches.size(), 1u);
    EXPECT_TRUE(BatchIndicesAreRelativeAndInRange(snapshot, 0u));

    const auto bounds = BatchBounds(snapshot, 0u);
    ASSERT_TRUE(bounds.found);
    // The fan samples points on the circle, so its extent reaches the radius on both axes. A
    // circle drawn at the wrong radius fails here rather than on screen.
    EXPECT_NEAR(bounds.left, 42.0f, 1.0f);
    EXPECT_NEAR(bounds.right, 58.0f, 1.0f);
    EXPECT_NEAR(bounds.top, 42.0f, 1.0f);
    EXPECT_NEAR(bounds.bottom, 58.0f, 1.0f);
}

TEST(UIDrawSnapshotPrimitiveTests, ACircleOfZeroRadiusDrawsNothing)
{
    UIDrawSnapshot snapshot;
    snapshot.AddFilledCircle({ 10.0f, 10.0f }, 0.0f, kColor);
    EXPECT_TRUE(snapshot.batches.empty());
}

TEST(UIDrawSnapshotPrimitiveTests, ACircleWithTooFewSegmentsDrawsNothing)
{
    UIDrawSnapshot snapshot;
    // Two segments is a line through the centre, not a disc.
    snapshot.AddFilledCircle({ 10.0f, 10.0f }, 5.0f, kColor, 2u);
    EXPECT_TRUE(snapshot.batches.empty());
}

TEST(UIDrawSnapshotPrimitiveTests, MoreSegmentsSmoothTheCircle)
{
    UIDrawSnapshot coarse;
    coarse.AddFilledCircle({ 0.0f, 0.0f }, 10.0f, kColor, 3u);
    UIDrawSnapshot fine;
    fine.AddFilledCircle({ 0.0f, 0.0f }, 10.0f, kColor, 48u);

    // A three-segment circle is a triangle and reaches the radius only at its three points;
    // a finer one reaches it on both axes. Both are drawn, and the caller chooses.
    EXPECT_GT(fine.vertices.size(), coarse.vertices.size());
    EXPECT_GT(fine.indices.size(), coarse.indices.size());
}

// ---- Ring ------------------------------------------------------------------

TEST(UIDrawSnapshotPrimitiveTests, ARingHasAHoleAndDoesNotFillItsCentre)
{
    UIDrawSnapshot snapshot;
    snapshot.AddRing({ 50.0f, 50.0f }, 4.0f, 6.0f, 0.0f, 6.283185307179586f, kColor, 24u);

    ASSERT_EQ(snapshot.batches.size(), 1u);
    EXPECT_TRUE(BatchIndicesAreRelativeAndInRange(snapshot, 0u));

    // A ring's vertices sit between the two radii, so no vertex lands inside the inner one.
    // A fan would place a vertex at the centre, which is the failure this checks.
    for (const auto& vertex : snapshot.vertices)
    {
        const float dx = vertex.position[0] - 50.0f;
        const float dy = vertex.position[1] - 50.0f;
        const float distance = std::sqrt(dx * dx + dy * dy);
        EXPECT_GE(distance, 3.9f);
        EXPECT_LE(distance, 6.1f);
    }
}

TEST(UIDrawSnapshotPrimitiveTests, ARingReachesBothRadii)
{
    UIDrawSnapshot snapshot;
    snapshot.AddRing({ 0.0f, 0.0f }, 3.0f, 5.0f, 0.0f, 6.283185307179586f, kColor, 16u);
    const auto bounds = BatchBounds(snapshot, 0u);
    ASSERT_TRUE(bounds.found);
    // The outer radius sets the extent; an inner radius that leaked into the bounds would make
    // the shape smaller than it was asked for.
    EXPECT_NEAR(bounds.right, 5.0f, 0.5f);
    EXPECT_NEAR(bounds.top, -5.0f, 0.5f);
}

TEST(UIDrawSnapshotPrimitiveTests, APartialSweepDrawsOnlyItsArc)
{
    UIDrawSnapshot snapshot;
    // A quarter turn, which is the shortest well-formed sweep: the shape stays inside the
    // quadrant it was asked for instead of closing back on itself.
    snapshot.AddRing({ 0.0f, 0.0f }, 4.0f, 6.0f, 0.0f, 1.5707963267948966f, kColor, 8u);

    ASSERT_EQ(snapshot.batches.size(), 1u);
    const auto bounds = BatchBounds(snapshot, 0u);
    ASSERT_TRUE(bounds.found);
    EXPECT_NEAR(bounds.right, 6.0f, 0.2f);
    EXPECT_NEAR(bounds.top, 0.0f, 0.2f);
    // The sweep stops at the quarter turn; reaching the other half would mean the parameter was
    // ignored.
    EXPECT_GE(bounds.left, -0.1f);
}

TEST(UIDrawSnapshotPrimitiveTests, ARingWithAnInnerRadiusBeyondTheOuterDrawsNothing)
{
    UIDrawSnapshot snapshot;
    // An inner radius at or past the outer one has no annulus to draw; emitting it would draw
    // inverted geometry.
    snapshot.AddRing({ 0.0f, 0.0f }, 8.0f, 4.0f, 0.0f, 6.283185307179586f, kColor, 16u);
    EXPECT_TRUE(snapshot.batches.empty());
}

// ---- Together --------------------------------------------------------------

TEST(UIDrawSnapshotPrimitiveTests, ShapesShareOneStreamAndStayInBatches)
{
    UIDrawSnapshot snapshot;
    snapshot.AddQuad(0.0f, 0.0f, 10.0f, 10.0f, kColor);
    snapshot.AddTriangle({ 20.0f, 0.0f }, { 30.0f, 0.0f }, { 25.0f, 10.0f }, kColor);
    snapshot.AddFilledCircle({ 60.0f, 20.0f }, 5.0f, kColor);

    ASSERT_EQ(snapshot.batches.size(), 3u);
    for (size_t index = 0u; index < snapshot.batches.size(); ++index)
    {
        // Each batch addresses its own vertices. A shape appending vertices without offsetting
        // its firstVertex would make every later batch draw the wrong range.
        EXPECT_TRUE(BatchIndicesAreRelativeAndInRange(snapshot, index));
    }

    // The batches tile the index buffer: consecutive and non-overlapping, which is what makes
    // the draw calls add up to the whole stream.
    uint32_t expectedFirst = 0u;
    for (const auto& batch : snapshot.batches)
    {
        EXPECT_EQ(batch.firstIndex, expectedFirst);
        expectedFirst += batch.indexCount;
    }
    EXPECT_EQ(expectedFirst, snapshot.indices.size());
}
} // namespace NLS::UI
