#include <gtest/gtest.h>

#include <cmath>

#include "Core/CameraMovement.h"
#include "Core/SceneCameraFocus.h"
#include "Math/Quaternion.h"

using namespace NLS;

namespace
{
constexpr float kTolerance = 0.0001f;
}

TEST(SceneCameraFocusTests, InitializesFocusFromCameraForward)
{
    const auto focus = Editor::EnsureSceneCameraFocus(
        {},
        {1.0f, 2.0f, 3.0f},
        Maths::Vector3::Forward,
        20.0f);

    EXPECT_TRUE(focus.hasFocus);
    EXPECT_NEAR(focus.focusDistance, 20.0f, kTolerance);
    EXPECT_NEAR(focus.focusPoint.x, 1.0f, kTolerance);
    EXPECT_NEAR(focus.focusPoint.y, 2.0f, kTolerance);
    EXPECT_NEAR(focus.focusPoint.z, 23.0f, kTolerance);
}

TEST(SceneCameraFocusTests, PreservesExistingFocus)
{
    const Editor::SceneCameraFocusState existing {
        {3.0f, 4.0f, 5.0f},
        12.0f,
        true
    };

    const auto focus = Editor::EnsureSceneCameraFocus(
        existing,
        Maths::Vector3::Zero,
        Maths::Vector3::Forward,
        20.0f);

    EXPECT_TRUE(focus.hasFocus);
    EXPECT_NEAR(focus.focusDistance, 12.0f, kTolerance);
    EXPECT_NEAR(focus.focusPoint.x, 3.0f, kTolerance);
    EXPECT_NEAR(focus.focusPoint.y, 4.0f, kTolerance);
    EXPECT_NEAR(focus.focusPoint.z, 5.0f, kTolerance);
}

TEST(SceneCameraFocusTests, ProjectsFocusAfterCameraRotation)
{
    const Editor::SceneCameraFocusState focus {
        {0.0f, 0.0f, 10.0f},
        10.0f,
        true
    };

    const auto updated = Editor::UpdateSceneCameraFocusAfterRotation(
        focus,
        Maths::Vector3::Zero,
        Maths::Vector3::Right);

    EXPECT_NEAR(updated.focusPoint.x, 10.0f, kTolerance);
    EXPECT_NEAR(updated.focusPoint.y, 0.0f, kTolerance);
    EXPECT_NEAR(updated.focusPoint.z, 0.0f, kTolerance);
    EXPECT_NEAR(updated.focusDistance, 10.0f, kTolerance);
}

TEST(SceneCameraFocusTests, PanMovesCameraFocusByWorldDelta)
{
    const Editor::SceneCameraFocusState focus {
        {0.0f, 0.0f, 10.0f},
        10.0f,
        true
    };

    const auto updated = Editor::UpdateSceneCameraFocusAfterPan(
        focus,
        {2.0f, -3.0f, 4.0f});

    EXPECT_NEAR(updated.focusPoint.x, 2.0f, kTolerance);
    EXPECT_NEAR(updated.focusPoint.y, -3.0f, kTolerance);
    EXPECT_NEAR(updated.focusPoint.z, 14.0f, kTolerance);
    EXPECT_NEAR(updated.focusDistance, 10.0f, kTolerance);
}

TEST(SceneCameraFocusTests, ZoomKeepsFocusPointAndUpdatesDistance)
{
    const Editor::SceneCameraFocusState focus {
        {0.0f, 0.0f, 10.0f},
        10.0f,
        true
    };

    const auto updated = Editor::UpdateSceneCameraFocusAfterZoom(
        focus,
        {0.0f, 0.0f, 4.0f});

    EXPECT_NEAR(updated.focusPoint.z, 10.0f, kTolerance);
    EXPECT_NEAR(updated.focusDistance, 6.0f, kTolerance);
}

TEST(SceneCameraFocusTests, PanDeltaScalesWithFocusDistance)
{
    const Maths::Quaternion rotation = Maths::Quaternion::LookAt(Maths::Vector3::Forward, Maths::Vector3::Up);
    const Maths::Vector2 mouseDelta {10.0f, -5.0f};

    const auto nearDelta = Editor::GetSceneCameraPanDelta(rotation, mouseDelta, 10.0f, 60.0f, 100.0f);
    const auto farDelta = Editor::GetSceneCameraPanDelta(rotation, mouseDelta, 20.0f, 60.0f, 100.0f);

    EXPECT_NEAR(farDelta.x, nearDelta.x * 2.0f, 0.001f);
    EXPECT_NEAR(farDelta.y, nearDelta.y * 2.0f, 0.001f);
    EXPECT_NEAR(farDelta.z, nearDelta.z * 2.0f, 0.001f);
}

TEST(SceneCameraFocusTests, PanDeltaUsesCameraRightAndUp)
{
    const Maths::Quaternion rotation = Maths::Quaternion::LookAt(Maths::Vector3::Forward, Maths::Vector3::Up);

    const auto delta = Editor::GetSceneCameraPanDelta(rotation, {10.0f, 5.0f}, 10.0f, 60.0f, 100.0f);

    EXPECT_GT(delta.x, 0.0f);
    EXPECT_LT(delta.y, 0.0f);
    EXPECT_NEAR(delta.z, 0.0f, kTolerance);
}

TEST(SceneCameraFocusTests, ZoomDeltaScalesWithFocusDistance)
{
    const auto nearDelta = Editor::GetSceneCameraZoomDelta(Maths::Vector3::Forward, 1.0f, 10.0f);
    const auto farDelta = Editor::GetSceneCameraZoomDelta(Maths::Vector3::Forward, 1.0f, 20.0f);

    EXPECT_NEAR(farDelta.z, nearDelta.z * 2.0f, 0.001f);
}

TEST(SceneCameraFocusTests, ZoomDeltaDoesNotCrossFocus)
{
    const auto delta = Editor::GetSceneCameraZoomDelta(Maths::Vector3::Forward, 100.0f, 10.0f);

    EXPECT_LT(delta.z, 10.0f);
}

TEST(SceneCameraFocusTests, SceneViewSizeUsesReferenceDistanceAndAspectRules)
{
    constexpr float size = 10.0f;
    const auto square = Editor::EvaluateSceneCameraProjection(size, 60.0f, 1.0f, 0.0f);
    EXPECT_NEAR(square.distance, 20.0f, kTolerance);
    EXPECT_NEAR(square.verticalFov, 60.0f, kTolerance);
    EXPECT_NEAR(square.orthographicSize, 10.0f, kTolerance);

    const auto portrait = Editor::EvaluateSceneCameraProjection(size, 60.0f, 0.5f, 1.0f);
    EXPECT_TRUE(portrait.orthographic);
    EXPECT_NEAR(portrait.distance, 20.0f, kTolerance);
    EXPECT_NEAR(portrait.orthographicSize, 20.0f, kTolerance);
    EXPECT_NEAR(Editor::GetSceneCameraSizeFromVerticalSize(20.0f, 0.5f, true, 60.0f), size, kTolerance);
}

TEST(SceneCameraFocusTests, PointerPanAndOrbitPreserveAuthoritativeSceneViewSize)
{
    const Editor::SceneCameraFocusState focus{{1.0f, 2.0f, 3.0f}, 20.0f, true, 10.0f, true};
    const auto moved = Editor::UpdateSceneCameraFocusAfterPan(focus, {2.0f, 0.0f, -1.0f});
    const auto rotated = Editor::UpdateSceneCameraFocusAfterRotation(moved, {0.0f, 0.0f, 0.0f}, Maths::Vector3::Forward);
    EXPECT_TRUE(rotated.hasSceneViewSize);
    EXPECT_FLOAT_EQ(rotated.sceneViewSize, 10.0f);

    const auto zoomed = Editor::UpdateSceneCameraFocusAfterZoom(rotated, {0.0f, 0.0f, 0.0f});
    EXPECT_FALSE(zoomed.hasSceneViewSize);
}

TEST(SceneCameraFocusTests, FlySpeedStartsAtNineAndAcceleratesAtTheConfiguredRate)
{
    const float start = Editor::UpdateSceneViewFlySpeed(0.0f, 1.0f / 60.0f, true, true, 0.8f);
    EXPECT_FLOAT_EQ(start, 9.0f);
    EXPECT_NEAR(Editor::UpdateSceneViewFlySpeed(start, 1.0f / 60.0f, true, true, 0.8f),
        start * std::pow(1.8f, 1.0f / 60.0f), kTolerance);
    EXPECT_FLOAT_EQ(Editor::UpdateSceneViewFlySpeed(start, 1.0f / 60.0f, false, true, 0.8f), 0.0f);
    EXPECT_FLOAT_EQ(Editor::UpdateSceneViewFlySpeed(100.0f, 1.0f / 60.0f, true, false, 0.8f), 9.0f);
}

TEST(SceneCameraFocusTests, FlySpeedEasingUsesTheConfiguredDuration)
{
    Maths::Vector3 velocity = Maths::Vector3::Zero;
    Editor::SceneViewCameraMovementLerp easing;
    const Maths::Vector3 fullSpeed{0.0f, 0.0f, 9.0f};
    const auto firstHalf = Editor::IntegrateSceneViewCameraMovement(velocity, easing, fullSpeed, 0.2f, true, 0.4f);
    EXPECT_NEAR(velocity.z, 8.4375f, kTolerance);
    EXPECT_NEAR(firstHalf.z, 1.6875f, kTolerance);
    const auto secondHalf = Editor::IntegrateSceneViewCameraMovement(velocity, easing, fullSpeed, 0.2f, true, 0.4f);
    EXPECT_FLOAT_EQ(velocity.z, 9.0f);
    EXPECT_NEAR(secondHalf.z, 1.8f, kTolerance);
}
