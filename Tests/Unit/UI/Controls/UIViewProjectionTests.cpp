#include "Math/Vector4.h"
#include "UI/Rendering/ViewProjection.h"

#include <gtest/gtest.h>

#include <cmath>

// The mapping from a 3D viewport onto the UI surface, which is what a gizmo needs and what NLS_UI cannot ask the
// renderer for: the framework does not link NLS_Render, so the matrices arrive from the host that owns the camera.
//
// These tests use a deliberately simple projection -- an orthographic one, where clip space coordinates are the
// world coordinates scaled -- because the property being checked is the clip-to-surface conversion and the near-plane
// refusal, not the arithmetic of a perspective matrix. A test that built a realistic projection would be checking
// NLS_Math's matrix code, which is not what is under test here.

namespace NLS::UI
{
namespace
{
    NLS::Maths::Vector3 Point3(const float x, const float y, const float z)
    {
        return { x, y, z };
    }

    // An orthographic projection with a positive w for every point: the world point is passed straight to clip space
    // with its w forced to one, which is what makes the expected screen positions readable.
    NLS::Maths::Matrix4 IdentityWithW()
    {
        NLS::Maths::Matrix4 matrix;
        return matrix;
    }

    // A projection where w equals the world z, so points with a negative z are behind the near plane. This is the
    // shape a real perspective matrix has, and it is what the near-plane test exists for.
    NLS::Maths::Matrix4 DepthAsW()
    {
        NLS::Maths::Matrix4 matrix;
        matrix.SetRow3(NLS::Maths::Vector4{ 0.0f, 0.0f, 1.0f, 0.0f });
        return matrix;
    }
}

TEST(ViewProjectionTests, AWorldPointAtTheCentreLandsInTheMiddleOfTheSurface)
{
    ViewProjection projection;
    projection.matrix = IdentityWithW();
    projection.surfaceSize = { 800.0f, 600.0f };

    const auto screen = projection.Project(Point3(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(screen.has_value());
    EXPECT_NEAR(screen->x, 400.0f, 1e-3f);
    EXPECT_NEAR(screen->y, 300.0f, 1e-3f);
}

TEST(ViewProjectionTests, ClipSpaceYIsFlippedToSurfaceY)
{
    // Clip space has y up and the surface has y down. Getting this backwards draws a gizmo that moves in the
    // opposite direction to the pointer, which is the failure this test names.
    ViewProjection projection;
    projection.matrix = IdentityWithW();
    projection.surfaceSize = { 100.0f, 100.0f };

    const auto up = projection.Project(Point3(0.0f, 1.0f, 0.0f));
    ASSERT_TRUE(up.has_value());
    // A point above the centre in clip space is above it on the surface, which is a smaller y.
    EXPECT_LT(up->y, 50.0f);
}

TEST(ViewProjectionTests, APointBehindTheNearPlaneHasNoScreenPosition)
{
    // Dividing by a negative w mirrors the point to the opposite side of the screen, which is the
    // geometry-behind-the-camera artifact this refusal exists to prevent.
    ViewProjection projection;
    projection.matrix = DepthAsW();
    projection.surfaceSize = { 400.0f, 300.0f };

    EXPECT_TRUE(projection.Project(Point3(0.0f, 0.0f, 5.0f)).has_value());
    EXPECT_FALSE(projection.Project(Point3(0.0f, 0.0f, -5.0f)).has_value());
}

TEST(ViewProjectionTests, TheDepthConventionDoesNotChangeTheNearPlaneTest)
{
    // `largerDepthIsNearer` described the depth BUFFER, not the sign of w, and this type does not read the depth
    // value -- so there is one near-plane test and no convention switch. The field was removed when that became
    // clear; this test records the reason it is not needed, because a future reader will look for it.
    //
    // Under any projection a point in front has a positive w. Presenting one at w = 1 and one at w = -1 is the
    // whole of the convention question as far as this type is concerned.
    ViewProjection projection;
    projection.matrix = DepthAsW();
    projection.surfaceSize = { 400.0f, 300.0f };

    EXPECT_TRUE(projection.Project(Point3(0.0f, 0.0f, 5.0f)).has_value());
    EXPECT_FALSE(projection.Project(Point3(0.0f, 0.0f, -5.0f)).has_value()) << "w below the near plane is behind the camera in every convention";
}

TEST(ViewProjectionTests, ADegenerateSurfaceProjectsNothing)
{
    // A surface with no extent projects every point onto the same pixel, so a caller's hit test would answer about a
    // single coordinate.
    ViewProjection projection;
    projection.matrix = IdentityWithW();
    projection.surfaceSize = { 0.0f, 0.0f };

    EXPECT_FALSE(projection.IsValid());
    EXPECT_FALSE(projection.Project(Point3(0.0f, 0.0f, 0.0f)).has_value());
}

TEST(ViewProjectionTests, ClampingKeepsAPointInsideTheSurface)
{
    // A gizmo handle partly outside the viewport still belongs to the viewport it is attached to. An unclamped
    // position outside the surface would accept a click the user never made.
    const NLS::Maths::Vector2 size = { 800.0f, 600.0f };

    EXPECT_FLOAT_EQ(ClampToSurface({ -50.0f, 300.0f }, size).x, 0.0f);
    EXPECT_FLOAT_EQ(ClampToSurface({ 900.0f, 300.0f }, size).x, 800.0f);
    EXPECT_FLOAT_EQ(ClampToSurface({ 400.0f, -10.0f }, size).y, 0.0f);
    EXPECT_FLOAT_EQ(ClampToSurface({ 400.0f, 700.0f }, size).y, 600.0f);
}

TEST(ViewProjectionTests, AWorldOffsetNearTheCameraIsMorePixelsThanTheSameOffsetFarAway)
{
    // The ratio a gizmo needs to keep its handles a constant size on screen: a handle drawn a fixed distance in world
    // units shrinks as the camera moves away.
    ViewProjection projection;
    projection.matrix = DepthAsW();
    projection.surfaceSize = { 800.0f, 600.0f };

    const NLS::Maths::Vector3 worldOffset{ 1.0f, 0.0f, 0.0f };

    // w is the world z here, so a point at z=10 spans more of the clip range per world unit than one at z=100.
    const float near = WorldUnitsToPixels(projection, Point3(0.0f, 0.0f, 10.0f), worldOffset);
    const float far = WorldUnitsToPixels(projection, Point3(0.0f, 0.0f, 100.0f), worldOffset);

    EXPECT_GT(near, 0.0f);
    EXPECT_GT(far, 0.0f);
    EXPECT_GT(near, far);
}

TEST(ViewProjectionTests, AWorldOffsetBehindTheNearPlaneHasNoPixelSize)
{
    // Either endpoint behind the near plane makes the ratio undefined, and a caller drawing handles would place them
    // at a scale derived from a point that has no screen position.
    ViewProjection projection;
    projection.matrix = DepthAsW();
    projection.surfaceSize = { 800.0f, 600.0f };

    EXPECT_FLOAT_EQ(WorldUnitsToPixels(projection, Point3(0.0f, 0.0f, -10.0f), Point3(1.0f, 0.0f, 0.0f)), 0.0f);
}
} // namespace NLS::UI
