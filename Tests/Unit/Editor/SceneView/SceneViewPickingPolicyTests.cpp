#include <gtest/gtest.h>

#include "Panels/SceneViewPickingPolicy.h"

namespace
{
    NLS::Editor::HitProxyPickingSignature MakeSignature()
    {
        return {
            1920u,
            1080u,
            0x1000u,
            0x2000u,
            0x3000u,
            0x4000u
        };
    }
}

TEST(SceneViewPickingPolicyTests, ReusesReadablePickingFrameWhenSignatureMatches)
{
    const auto signature = MakeSignature();

    EXPECT_TRUE(NLS::Editor::ShouldReuseHitProxyPickingFrame(
        true,
        signature,
        signature));
}

TEST(SceneViewPickingPolicyTests, RejectsPickingFrameReuseWhenAnySignatureFieldDiffers)
{
    const auto signature = MakeSignature();

    auto differentExtent = signature;
    differentExtent.renderWidth += 1u;
    EXPECT_FALSE(NLS::Editor::ShouldReuseHitProxyPickingFrame(
        true,
        signature,
        differentExtent));

    auto differentCamera = signature;
    differentCamera.cameraViewHash += 1u;
    EXPECT_FALSE(NLS::Editor::ShouldReuseHitProxyPickingFrame(
        true,
        signature,
        differentCamera));

    auto differentRevision = signature;
    differentRevision.pickableSceneRevision += 1u;
    EXPECT_FALSE(NLS::Editor::ShouldReuseHitProxyPickingFrame(
        true,
        signature,
        differentRevision));

    auto differentDrawSources = signature;
    differentDrawSources.pickableDrawSourceHash += 1u;
    EXPECT_FALSE(NLS::Editor::ShouldReuseHitProxyPickingFrame(
        true,
        signature,
        differentDrawSources));

    auto differentView = signature;
    differentView.viewId += 1u;
    EXPECT_FALSE(NLS::Editor::ShouldReuseHitProxyPickingFrame(
        true,
        signature,
        differentView));
}

TEST(SceneViewPickingPolicyTests, DrawCommandReuseIgnoresFrameOnlySignatureFields)
{
    const auto signature = MakeSignature();

    auto differentFrame = signature;
    differentFrame.renderWidth += 1u;
    differentFrame.renderHeight += 1u;
    differentFrame.cameraViewHash += 1u;

    EXPECT_TRUE(NLS::Editor::HitProxyPickingDrawCommandSignaturesMatch(
        signature,
        differentFrame));
    EXPECT_FALSE(NLS::Editor::HitProxyPickingSignaturesMatch(
        signature,
        differentFrame));
}

TEST(SceneViewPickingPolicyTests, DrawCommandReuseRejectsSceneDrawSourceOrViewChanges)
{
    const auto signature = MakeSignature();

    auto differentRevision = signature;
    differentRevision.pickableSceneRevision += 1u;
    EXPECT_FALSE(NLS::Editor::HitProxyPickingDrawCommandSignaturesMatch(
        signature,
        differentRevision));

    auto differentDrawSources = signature;
    differentDrawSources.pickableDrawSourceHash += 1u;
    EXPECT_FALSE(NLS::Editor::HitProxyPickingDrawCommandSignaturesMatch(
        signature,
        differentDrawSources));

    auto differentView = signature;
    differentView.viewId += 1u;
    EXPECT_FALSE(NLS::Editor::HitProxyPickingDrawCommandSignaturesMatch(
        signature,
        differentView));
}

TEST(SceneViewPickingPolicyTests, DoesNotReuseWhenNoReadablePickingFrameExists)
{
    const auto signature = MakeSignature();

    EXPECT_FALSE(NLS::Editor::ShouldReuseHitProxyPickingFrame(
        false,
        signature,
        signature));
}

TEST(SceneViewPickingPolicyTests, HoverBudgetCanSkipHoverButNeverClick)
{
    constexpr uint64_t visiblePickableDrawCount = 2048u;
    constexpr uint64_t hoverBudget = 1024u;

    EXPECT_TRUE(NLS::Editor::ShouldSkipHitProxyPickingForVisibleDrawBudget(
        NLS::Editor::HitProxyPickingRequestKind::Hover,
        visiblePickableDrawCount,
        hoverBudget));

    EXPECT_FALSE(NLS::Editor::ShouldSkipHitProxyPickingForVisibleDrawBudget(
        NLS::Editor::HitProxyPickingRequestKind::Click,
        visiblePickableDrawCount,
        hoverBudget));
}

TEST(SceneViewPickingPolicyTests, ZeroHoverBudgetDisablesBudgetSkip)
{
    EXPECT_FALSE(NLS::Editor::ShouldSkipHitProxyPickingForVisibleDrawBudget(
        NLS::Editor::HitProxyPickingRequestKind::Hover,
        2048u,
        0u));
}

TEST(SceneViewPickingPolicyTests, ClickResolveRequiresFreshReadableSerialAndMatchingSignature)
{
    const auto signature = MakeSignature();
    auto differentSignature = signature;
    differentSignature.cameraViewHash += 1u;

    EXPECT_FALSE(NLS::Editor::ShouldResolveHitProxyPickingRequest(
        NLS::Editor::HitProxyPickingRequestKind::Click,
        false,
        8u,
        8u,
        signature,
        signature));

    EXPECT_FALSE(NLS::Editor::ShouldResolveHitProxyPickingRequest(
        NLS::Editor::HitProxyPickingRequestKind::Click,
        true,
        7u,
        8u,
        signature,
        signature));

    EXPECT_FALSE(NLS::Editor::ShouldResolveHitProxyPickingRequest(
        NLS::Editor::HitProxyPickingRequestKind::Click,
        true,
        8u,
        8u,
        signature,
        differentSignature));

    EXPECT_TRUE(NLS::Editor::ShouldResolveHitProxyPickingRequest(
        NLS::Editor::HitProxyPickingRequestKind::Click,
        true,
        8u,
        8u,
        signature,
        signature));
}

TEST(SceneViewPickingPolicyTests, HoverResolveRequiresReadableMatchingSignatureButNoMinimumSerial)
{
    const auto signature = MakeSignature();

    EXPECT_TRUE(NLS::Editor::ShouldResolveHitProxyPickingRequest(
        NLS::Editor::HitProxyPickingRequestKind::Hover,
        true,
        1u,
        99u,
        signature,
        signature));
}

TEST(SceneViewPickingPolicyTests, PendingClickMinimumSerialRequiresNextSubmittedFrame)
{
    EXPECT_EQ(
        NLS::Editor::ComputePendingClickMinimumReadablePickingFrameSerial(0u, true),
        0u);
    EXPECT_EQ(
        NLS::Editor::ComputePendingClickMinimumReadablePickingFrameSerial(41u, true),
        41u);
    EXPECT_EQ(
        NLS::Editor::ComputePendingClickMinimumReadablePickingFrameSerial(41u, false),
        42u);
}

TEST(SceneViewPickingPolicyTests, ClickPickingForcesStaticFrameRenderEvenWhenHoverSampleExists)
{
    EXPECT_TRUE(NLS::Editor::ShouldForceSceneViewStaticFrameRenderForPicking(
        true,
        true,
        true));

    EXPECT_FALSE(NLS::Editor::ShouldForceSceneViewStaticFrameRenderForPicking(
        true,
        true,
        false));
}

TEST(SceneViewPickingPolicyTests, SubmittedPendingClickDoesNotRequestAnotherClickPickingFrame)
{
    EXPECT_TRUE(NLS::Editor::ShouldRequestHitProxyPickingFrameForClick(
        true,
        false,
        false));

    EXPECT_TRUE(NLS::Editor::ShouldRequestHitProxyPickingFrameForClick(
        false,
        true,
        false));

    EXPECT_FALSE(NLS::Editor::ShouldRequestHitProxyPickingFrameForClick(
        false,
        true,
        true));

    EXPECT_FALSE(NLS::Editor::ShouldRequestHitProxyPickingFrameForClick(
        false,
        false,
        false));
}

TEST(SceneViewPickingPolicyTests, SubmittedPendingClickBlocksHoverPickingUntilClickReadbackResolves)
{
    EXPECT_FALSE(NLS::Editor::ShouldRequestHitProxyPickingFrameWhileClickReadbackPending(
        false,
        true,
        true));
    EXPECT_TRUE(NLS::Editor::ShouldForceSceneViewStaticFrameRenderForPendingClick(
        true));

    EXPECT_TRUE(NLS::Editor::ShouldRequestHitProxyPickingFrameWhileClickReadbackPending(
        true,
        true,
        true));

    EXPECT_TRUE(NLS::Editor::ShouldRequestHitProxyPickingFrameWhileClickReadbackPending(
        false,
        true,
        false));

    EXPECT_TRUE(NLS::Editor::ShouldRequestHitProxyPickingFrameWhileClickReadbackPending(
        false,
        false,
        false));
    EXPECT_FALSE(NLS::Editor::ShouldForceSceneViewStaticFrameRenderForPendingClick(
        false));
}

TEST(SceneViewPickingPolicyTests, AnyPressedUiControlOwnsPointerBeforeSceneNavigation)
{
    EXPECT_TRUE(NLS::Editor::ShouldSceneViewBlockCameraInput(false, true, true, false));
    EXPECT_TRUE(NLS::Editor::ShouldSceneViewBlockCameraInput(false, true, false, false));
    EXPECT_TRUE(NLS::Editor::ShouldSceneViewBlockCameraInput(false, false, true, true));
    EXPECT_FALSE(NLS::Editor::ShouldSceneViewBlockCameraInput(false, false, true, false));
}
