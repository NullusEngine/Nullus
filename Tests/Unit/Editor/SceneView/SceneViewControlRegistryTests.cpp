#include <gtest/gtest.h>
#include "Core/SceneViewControlRegistry.h"

using namespace NLS::Editor;

TEST(SceneViewControlRegistryTests, HigherPriorityWinsAnEqualDistance)
{
    SceneViewControlRegistry controls;
    controls.Begin(42u);
    ASSERT_TRUE(controls.Register(1u, 2.0f, 1u));
    ASSERT_TRUE(controls.Register(2u, 2.0f, 2u));
    ASSERT_TRUE(controls.Register(3u, 3.0f, 9u));
    ASSERT_TRUE(controls.CommitHover().has_value());
    EXPECT_EQ(*controls.Hovered(), 2u);
}

TEST(SceneViewControlRegistryTests, ActiveOwnerSurvivesHoverRebuildUntilCancel)
{
    SceneViewControlRegistry controls;
    controls.Begin(1u);
    controls.Register(7u, 0.0f, 1u);
    controls.CommitHover();
    ASSERT_TRUE(controls.TryActivate(7u, SceneViewControlOwner::Gizmo));
    EXPECT_TRUE(controls.Owns(7u));
    EXPECT_EQ(controls.ActiveOwner(), SceneViewControlOwner::Gizmo);
    controls.Begin(2u);
    controls.Register(9u, 0.0f, 2u);
    controls.CommitHover();
    EXPECT_TRUE(controls.Owns(7u));
    EXPECT_FALSE(controls.TryActivate(9u, SceneViewControlOwner::Orientation));
    controls.Cancel();
    EXPECT_FALSE(controls.HasActive());
}
