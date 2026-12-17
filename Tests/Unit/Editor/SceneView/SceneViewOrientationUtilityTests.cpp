#include <gtest/gtest.h>
#include "Core/SceneViewOrientationUtility.h"
#include "Core/SceneViewOrientation.h"

using namespace NLS;

TEST(SceneViewOrientationUtilityTests, AxisScreenPositionUsesInverseCameraRotationAndRadius)
{
    const Maths::Vector2 center{42.5f, 48.5f};
    const auto right = Editor::OrientationGizmoAxisScreenPosition(Maths::Vector3::Right, Maths::Quaternion::Identity, center, 29.0f);
    EXPECT_FLOAT_EQ(right.x, center.x + 29.0f);
    EXPECT_FLOAT_EQ(right.y, center.y);
    const auto up = Editor::OrientationGizmoAxisScreenPosition(Maths::Vector3::Up, Maths::Quaternion::Identity, center, 29.0f);
    EXPECT_FLOAT_EQ(up.x, center.x);
    EXPECT_FLOAT_EQ(up.y, center.y - 29.0f);
}

TEST(SceneViewOrientationUtilityTests, AxisDepthAndBehindFadeMatchReference)
{
    EXPECT_FLOAT_EQ(Editor::OrientationGizmoAxisDepth(Maths::Vector3::Forward, Maths::Quaternion::Identity), 1.0f);
    EXPECT_FLOAT_EQ(Editor::OrientationGizmoBehindCenterFadeAlpha(0.3f), 1.0f);
    EXPECT_FLOAT_EQ(Editor::OrientationGizmoBehindCenterFadeAlpha(1.0f), 0.0f);
    EXPECT_NEAR(Editor::OrientationGizmoBehindCenterFadeAlpha(0.65f), 0.5f, 0.0001f);
}

TEST(SceneViewOrientationUtilityTests, SwipeSelectsAnOrientationAxis)
{
    EXPECT_EQ(Editor::OrientationGizmoAxisForSwipe({1.0f, 0.0f}, Maths::Quaternion::Identity), 0);
    EXPECT_EQ(Editor::OrientationGizmoAxisForSwipe({0.0f, -1.0f}, Maths::Quaternion::Identity), 1);
}

TEST(SceneViewOrientationUtilityTests, OverlayMatchesOrientationElementMetrics)
{
    const Maths::Rect viewport{10.0f, 20.0f, 400.0f, 300.0f};
    const auto rect = Editor::GetSceneViewOrientationRect(viewport);
    EXPECT_FLOAT_EQ(rect.width, 85.0f);
    EXPECT_FLOAT_EQ(rect.height, 109.0f);
    EXPECT_FLOAT_EQ(rect.x + rect.width, viewport.x + viewport.width);
    EXPECT_FLOAT_EQ(rect.y, viewport.y);
    EXPECT_FLOAT_EQ(Editor::SceneViewOrientationLockRect.x, 66.0f);
    EXPECT_FLOAT_EQ(Editor::SceneViewOrientationLockRect.x + Editor::SceneViewOrientationLockIconSize, 82.0f);
    const auto geometry = Editor::BuildSceneViewOrientation(Maths::Quaternion::Identity, 0.0f);
    EXPECT_FLOAT_EQ(geometry.center.x, 42.5f);
    EXPECT_FLOAT_EQ(geometry.center.y, 48.5f);
}

TEST(SceneViewOrientationUtilityTests, PickNearestAxisUsesNinePixelRadiusAndStableTie)
{
    std::array<Maths::Vector2, 6> positions{{{0, 0}, {9, 0}, {100, 100}, {200, 200}, {300, 300}, {400, 400}}};
    EXPECT_EQ(Editor::OrientationGizmoPickNearestAxis({9, 0}, positions, 9.0f), 1);
    EXPECT_EQ(Editor::OrientationGizmoPickNearestAxis({0, 9}, positions, 9.0f), 0);
    EXPECT_EQ(Editor::OrientationGizmoPickNearestAxis({20, 0}, positions, 9.0f), -1);
}
