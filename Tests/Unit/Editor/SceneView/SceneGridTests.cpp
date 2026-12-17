#include "Core/SceneGrid.h"
#include "Rendering/EditorGridRenderer.h"
#include "Settings/EditorSettings.h"
#include "Settings/EditorSettingsPersistence.h"
#include "Settings/EditorSettingsRegistry.h"

#include <Math/Vector4.h>
#include <gtest/gtest.h>

#include <filesystem>

using namespace NLS;

TEST(SceneGridTests, AxisAlignmentUsesTheMovedOriginAndLeavesUnselectedAxesAlone)
{
    Editor::SceneGrid grid{1, {0.25f, -1, 3}, {2, 4, 0.5f}};
    const Maths::Vector3 point{3.7f, -3.4f, 3.8f};
    EXPECT_EQ(grid.Align(point, 1), Maths::Vector3(4.25f, -3.4f, 3.8f));
    EXPECT_EQ(grid.Align(point, 2), Maths::Vector3(3.7f, -5, 3.8f));
    EXPECT_EQ(grid.Align(point, 4), Maths::Vector3(3.7f, -3.4f, 4));
    EXPECT_EQ(grid.Align(point), Maths::Vector3(4.25f, -5, 4));
    EXPECT_EQ(grid.Align(grid.Align(point)), grid.Align(point));
}

TEST(SceneGridTests, AbsoluteAndRelativeMotionUseIndependentStepSizes)
{
    Editor::SceneGrid grid{1, {0.25f, 0, 0}, {2, 4, 8}};
    const Maths::Vector3 pivot{0.75f, 0, 0};
    EXPECT_FLOAT_EQ(grid.SnapMotion(pivot, Maths::Vector3::Right, 0.67f, 0.25f, true), 1.5f);
    EXPECT_FLOAT_EQ(grid.SnapMotion(pivot, Maths::Vector3::Right, 0.67f, 0.25f, false), 0.75f);
    EXPECT_FLOAT_EQ(grid.SnapMotion(pivot, Maths::Vector3::Up, -0.7f, 0.5f, false), -0.5f);
    EXPECT_FLOAT_EQ(grid.SnapMotion(pivot, {0.6f, 0.8f, 0}, 0.67f, 0.25f, true), 0.75f);
}

TEST(SceneGridTests, GridPlaneFollowsOnlyTheNormalCoordinateAndTwoDForcesXY)
{
    Editor::EditorSceneToolSettingsObject settings{};
    settings.gridOrigin = {11, 12, 13};
    settings.gridOpacity = 0.35f;
    for (int axis = 0; axis < 3; ++axis)
    {
        settings.gridNormal = axis;
        const auto grid = Editor::SceneGrid::FromSettings(settings, false);
        const auto model = Editor::BuildEditorGridModelMatrix({3, 4, 5}, grid, 10);
        for (const auto& vertex : {Maths::Vector4{1, 0, -1, 1}, Maths::Vector4{-1, 0, 1, 1}})
        {
            const auto world = model * vertex;
            EXPECT_NEAR(world[axis], settings.gridOrigin[axis], 0.0001f);
        }
        EXPECT_FLOAT_EQ(grid.opacity, 0.35f);
        EXPECT_EQ(Editor::SceneGrid::FromSettings(settings, true).normal, 2);
    }
}

TEST(SceneGridTests, AxisLinesIntersectAtTheMovedGridOrigin)
{
    const auto axes = Editor::BuildEditorOriginAxes({3, 5, 7}, 10, {1, 2, 4});
    EXPECT_EQ(axes[0].points[0], Maths::Vector3(-7, 2, 4));
    EXPECT_EQ(axes[1].points[1], Maths::Vector3(1, 15, 4));
    EXPECT_EQ(axes[2].points[0], Maths::Vector3(1, 2, -3));
}

TEST(SceneGridTests, LinkedAndIndependentStepsRoundTripThroughEditorPreferences)
{
    using namespace Editor;
    auto& settings = EditorSettings::GetSceneToolSettingsObject();
    const auto original = settings;
    EditorSettingsRegistry registry;
    EditorSettings::RegisterSettingObjects(registry);
    const auto path = std::filesystem::temp_directory_path() / "scene-grid-preferences.json";
    settings.gridSpacing = {1, 2, 4};
    settings.linkGridAxes = false;
    settings.gridOrigin = {3, 2, 1};
    settings.gridSnapping = true;
    settings.translationSnapUnit = 0.25f;
    settings.linkMoveAxes = false;
    settings.moveStepY = 0.5f;
    settings.moveStepZ = 0.75f;
    EXPECT_TRUE(EditorSettingsPersistence::Save(path, registry));
    settings = {};
    EXPECT_TRUE(EditorSettingsPersistence::Load(path, registry));
    EXPECT_TRUE(settings.gridSnapping);
    EXPECT_EQ(settings.GridSteps(), Maths::Vector3(1, 2, 4));
    EXPECT_EQ(settings.gridOrigin, Maths::Vector3(3, 2, 1));
    EXPECT_EQ(settings.MoveSteps(), Maths::Vector3(0.25f, 0.5f, 0.75f));
    settings.linkGridAxes = true;
    settings.linkMoveAxes = true;
    EXPECT_EQ(settings.GridSteps(), Maths::Vector3(1, 1, 1));
    EXPECT_EQ(settings.MoveSteps(), Maths::Vector3(0.25f, 0.25f, 0.25f));
    settings = original;
    std::error_code error;
    std::filesystem::remove(path, error);
}
