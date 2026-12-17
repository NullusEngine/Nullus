#include <gtest/gtest.h>

#include "Core/SceneSelection.h"
#include "Core/SceneViewGizmo.h"
#include "Math/Quaternion.h"

#include <cmath>

using namespace NLS;
using namespace NLS::Editor;

TEST(SceneSelectionTests, GroupTranslationAppliesOneSharedWorldDelta)
{
    const Editor::SceneSelectionTransform before{{1, 2, 3}, Maths::Quaternion::Identity, {1, 1, 1}};
    const auto transformed = Editor::TransformSceneSelection(before, Maths::Matrix4::Identity,
        Maths::Matrix4::Translation({2, -1, 4}), EGizmoOperation::TRANSLATE,
        SceneViewGizmoPivot::Pivot, SceneViewGizmoSpace::Global);
    EXPECT_FLOAT_EQ(transformed.worldPosition.x, 3.0f);
    EXPECT_FLOAT_EQ(transformed.worldPosition.y, 1.0f);
    EXPECT_FLOAT_EQ(transformed.worldPosition.z, 7.0f);
    EXPECT_EQ(transformed.localScale, before.localScale);
}

TEST(SceneSelectionTests, CenterRotationOrbitsRootsAndKeepsTheirScale)
{
    const Editor::SceneSelectionTransform before{{1, 0, 0}, Maths::Quaternion::Identity, {1, 1, 1}};
    const Maths::Quaternion quarterTurn{0, 0, std::sin(Maths::DegreesToRadians(45.0f)),
        std::cos(Maths::DegreesToRadians(45.0f))};
    const auto transformed = Editor::TransformSceneSelection(before, Maths::Matrix4::Identity,
        Maths::Matrix4::Rotation(quarterTurn), EGizmoOperation::ROTATE,
        SceneViewGizmoPivot::Center, SceneViewGizmoSpace::Global);
    EXPECT_NEAR(transformed.worldPosition.x, 0.0f, 0.0001f);
    EXPECT_NEAR(transformed.worldPosition.y, 1.0f, 0.0001f);
    EXPECT_EQ(transformed.localScale, before.localScale);
}

TEST(SceneSelectionTests, PivotScaleChangesLocalScaleWithoutMovingThePivot)
{
    const Editor::SceneSelectionTransform before{{4, 5, 6}, Maths::Quaternion::Identity, {1, 2, 3}};
    const auto transformed = Editor::TransformSceneSelection(before, Maths::Matrix4::Identity,
        Maths::Matrix4::Scale(Maths::Matrix4::Identity, {2, 2, 2}), EGizmoOperation::SCALE,
        SceneViewGizmoPivot::Pivot, SceneViewGizmoSpace::Local);
    EXPECT_EQ(transformed.worldPosition, before.worldPosition);
    EXPECT_FLOAT_EQ(transformed.localScale.x, 2.0f);
    EXPECT_FLOAT_EQ(transformed.localScale.y, 4.0f);
    EXPECT_FLOAT_EQ(transformed.localScale.z, 6.0f);
}
