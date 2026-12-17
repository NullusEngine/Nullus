#include <gtest/gtest.h>
#include "Core/CameraMovement.h"

TEST(CameraMovementTests, EasingCoversTheSameDistanceAtDifferentFrameRates)
{
    const auto simulate = [](int frames)
    {
        NLS::Maths::Vector3 velocity{}, position{};
        for (int frame = 0; frame < frames; ++frame)
            position += NLS::Editor::IntegrateCameraMovement(velocity, {0, 0, 15}, 1.0f / frames, true);
        return position.z;
    };
    EXPECT_NEAR(simulate(20), simulate(120), 0.0002f);
    EXPECT_NEAR(simulate(60), simulate(120), 0.0002f);
}

TEST(CameraMovementTests, ReleasingStrafePreservesForwardMotion)
{
    NLS::Maths::Vector3 velocity{10, 0, 10};
    const auto displacement = NLS::Editor::IntegrateCameraMovement(velocity, {0, 0, 10}, .02f, true);
    EXPECT_NEAR(displacement.z, .2f, .00001f);
    EXPECT_FLOAT_EQ(velocity.z, 10);
    EXPECT_LT(velocity.x, 10);
    EXPECT_GT(velocity.x, 0);
}

TEST(CameraMovementTests, UnsmoothedMovementUsesTimeAndZeroTimeDoesNotMove)
{
    NLS::Maths::Vector3 velocity{};
    EXPECT_FLOAT_EQ(NLS::Editor::IntegrateCameraMovement(velocity, {0, 0, 15}, .02f, false).z, .3f);
    EXPECT_FLOAT_EQ(NLS::Editor::IntegrateCameraMovement(velocity, {0, 0, 15}, 0, true).z, 0);
}
