#include <gtest/gtest.h>

#include "Core/ApplicationIdleFramePolicy.h"
#include "Core/ResizeRefreshPolicy.h"

TEST(ResizeRefreshPolicyTests, WaitsOnlyWhenTheEntireEditingWorkspaceIsMinimized)
{
    using NLS::Editor::CanWaitForMinimizedEditorInput;
    EXPECT_TRUE(CanWaitForMinimizedEditorInput(true, true, false, false));
    EXPECT_FALSE(CanWaitForMinimizedEditorInput(false, true, false, false));
    EXPECT_FALSE(CanWaitForMinimizedEditorInput(true, false, false, false));
    EXPECT_FALSE(CanWaitForMinimizedEditorInput(true, true, true, false));
    EXPECT_FALSE(CanWaitForMinimizedEditorInput(true, true, false, true));
}

TEST(ResizeRefreshPolicyTests, SceneViewRendersInitialAndIsolatedSizesImmediately)
{
    using namespace std::chrono_literals;
    using Policy = NLS::Editor::SceneViewResizePolicy;
    Policy policy;
    const Policy::Time start{};
    const Policy::Size initial{800, 600};
    const Policy::Size next{816, 612};
    EXPECT_EQ(policy.Resolve({}, initial, start), initial);
    EXPECT_EQ(policy.Resolve(initial, next, start + 200ms), next);
    EXPECT_EQ(policy.Resolve(next, initial, start + 220ms), next);
    EXPECT_EQ(policy.Resolve(next, initial, start + 339ms), next);
    EXPECT_EQ(policy.Resolve(next, initial, start + 340ms), initial);
}

TEST(ResizeRefreshPolicyTests, SceneViewAppliesLatestSizeDuringSustainedDrag)
{
    using namespace std::chrono_literals;
    using Policy = NLS::Editor::SceneViewResizePolicy;
    Policy policy;
    const Policy::Time start{};
    const Policy::Size active{800, 600};
    ASSERT_EQ(policy.Resolve({}, active, start), active);
    EXPECT_EQ(policy.Resolve(active, {810, 600}, start + 40ms), active);
    EXPECT_EQ(policy.Resolve(active, {820, 600}, start + 130ms), active);
    EXPECT_EQ(policy.Resolve(active, {840, 600}, start + 230ms), active);
    const Policy::Size latest{850, 600};
    EXPECT_EQ(policy.Resolve(active, latest, start + 250ms), latest);
    EXPECT_EQ(policy.Resolve(latest, {860, 600}, start + 265ms), latest);
    EXPECT_EQ(policy.Resolve(latest, latest, start + 280ms), latest);
    EXPECT_EQ(policy.Resolve(latest, latest, start + 500ms), latest);
}

TEST(ResizeRefreshPolicyTests, SceneViewNeverStretchesAcrossLargeOrEmptyLayouts)
{
    using namespace std::chrono_literals;
    using Policy = NLS::Editor::SceneViewResizePolicy;
    Policy policy;
    const Policy::Time start{};
    const Policy::Size initial{800, 600};
    const Policy::Size wide{1100, 600};
    const Policy::Size tall{1100, 900};
    ASSERT_EQ(policy.Resolve({}, initial, start), initial);
    EXPECT_EQ(policy.Resolve(initial, wide, start + 10ms), wide);
    EXPECT_EQ(policy.Resolve(wide, tall, start + 20ms), tall);
    EXPECT_EQ(policy.Resolve(tall, {}, start + 30ms), Policy::Size{});
    EXPECT_EQ(policy.Resolve({}, initial, start + 40ms), initial);
}

TEST(ResizeRefreshPolicyTests, CoalescesRepeatedMessagesBeforeNativeRefreshInterval)
{
    using namespace std::chrono_literals;
    EXPECT_FALSE(NLS::Editor::ShouldRefreshNativeResizeFrame(false, 0ms));
    EXPECT_FALSE(NLS::Editor::ShouldRefreshNativeResizeFrame(false, 15ms));
    EXPECT_TRUE(NLS::Editor::ShouldRefreshNativeResizeFrame(true, 0ms));
}

TEST(ResizeRefreshPolicyTests, ContinuesFramesWhileNativeResizeCursorStopsMoving)
{
    using namespace std::chrono_literals;
    EXPECT_TRUE(NLS::Editor::ShouldRefreshNativeResizeFrame(false, 16ms));
    EXPECT_TRUE(NLS::Editor::ShouldRefreshNativeResizeFrame(false, 100ms));
}

TEST(ResizeRefreshPolicyTests, TicksImmediatelyWhenIdle)
{
    EXPECT_TRUE(NLS::Editor::ShouldTickResizeImmediately(
        true,
        false,
        false,
        false));
}

TEST(ResizeRefreshPolicyTests, DefersWhilePollingEventsInsideOuterFrame)
{
    // This case used to return true and nest a Present inside a Present. The Win32 event pump runs
    // inside TickFrame, so a WM_SIZE drained during that poll arrives with isTicking already true;
    // refreshing there is the contract violation the joint review names S4. This test is now the
    // only place that pins it -- the Win32Spike state machine that also modelled it has been deleted,
    // its job done once this policy agreed with the contract.
    EXPECT_FALSE(NLS::Editor::ShouldTickResizeImmediately(
        true,
        true,
        true,
        false));
}

TEST(ResizeRefreshPolicyTests, DefersNonNativeResizeCallbacksToMainLoop)
{
    EXPECT_FALSE(NLS::Editor::ShouldTickResizeImmediately(
        false,
        false,
        false,
        false));
}

TEST(ResizeRefreshPolicyTests, DefersWhenAlreadyRunningNonPollingFrameWork)
{
    EXPECT_FALSE(NLS::Editor::ShouldTickResizeImmediately(
        true,
        true,
        false,
        false));
}

TEST(ResizeRefreshPolicyTests, DefersWhenResizeTickIsAlreadyRunning)
{
    EXPECT_FALSE(NLS::Editor::ShouldTickResizeImmediately(
        true,
        false,
        true,
        true));
}

TEST(ResizeRefreshPolicyTests, RunsFollowUpFrameAfterPlatformResize)
{
    EXPECT_TRUE(NLS::Editor::ShouldRunResizeFollowUpFrame(
        true,
        false,
        false));
}

TEST(ResizeRefreshPolicyTests, NativeResizeCallbackRendersOnlyOneFrame)
{
    EXPECT_FALSE(NLS::Editor::ShouldRunResizeFollowUpFrame(true, false, false, true));
    EXPECT_TRUE(NLS::Editor::ShouldRunResizeFollowUpFrame(true, false, false, false));
}

TEST(ResizeRefreshPolicyTests, RunsFollowUpFrameWhileDraggingResizeSplitter)
{
    EXPECT_TRUE(NLS::Editor::ShouldRunResizeFollowUpFrame(
        false,
        true,
        true));
}

TEST(ResizeRefreshPolicyTests, DoesNotRunFollowUpFrameWhenOnlyHoveringResizeSplitter)
{
    EXPECT_FALSE(NLS::Editor::ShouldRunResizeFollowUpFrame(
        false,
        true,
        false));
}

TEST(ResizeRefreshPolicyTests, DoesNotRunFollowUpFrameWithoutResizeSignal)
{
    EXPECT_FALSE(NLS::Editor::ShouldRunResizeFollowUpFrame(
        false,
        false,
        true));
}

TEST(ApplicationIdleFramePolicyTests, PacesOnlyTrulyIdleEditorFrames)
{
    EXPECT_FALSE(NLS::Editor::ShouldPaceIdleEditorFrame(
        false,
        false,
        false,
        false,
        false,
        false));

    EXPECT_TRUE(NLS::Editor::ShouldPaceIdleEditorFrame(
        true,
        false,
        false,
        false,
        false,
        false));

    EXPECT_FALSE(NLS::Editor::ShouldPaceIdleEditorFrame(
        true,
        true,
        false,
        false,
        false,
        false));
    EXPECT_FALSE(NLS::Editor::ShouldPaceIdleEditorFrame(
        true,
        false,
        true,
        false,
        false,
        false));
    EXPECT_FALSE(NLS::Editor::ShouldPaceIdleEditorFrame(
        true,
        false,
        false,
        true,
        false,
        false));
    EXPECT_FALSE(NLS::Editor::ShouldPaceIdleEditorFrame(
        true,
        false,
        false,
        false,
        true,
        false));
    EXPECT_FALSE(NLS::Editor::ShouldPaceIdleEditorFrame(
        true,
        false,
        false,
        false,
        false,
        true));

    EXPECT_GT(NLS::Editor::GetIdleEditorFramePacingMilliseconds(), 0u);
}
