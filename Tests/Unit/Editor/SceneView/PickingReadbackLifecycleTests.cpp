#include <gtest/gtest.h>

#include "Rendering/PickingReadbackLifecycle.h"

namespace
{
    struct TestScene {};

    NLS::Editor::HitProxyPickingSignature MakeSignature()
    {
        NLS::Editor::HitProxyPickingSignature signature;
        signature.renderWidth = 640u;
        signature.renderHeight = 480u;
        signature.cameraViewHash = 11u;
        signature.pickableSceneRevision = 22u;
        signature.pickableDrawSourceHash = 33u;
        signature.viewId = 44u;
        return signature;
    }

    TEST(PickingReadbackLifecycleTests, ClickSamplesCenterBeforeAxesAndDiagonalsFromOneBlock)
    {
        using namespace NLS::Editor;
        const auto region = PickingRegion::Around({10u, 20u}, {32u, 32u}, HitProxyPickingRequestKind::Click);
        ASSERT_EQ(region.count, 9u);
        EXPECT_EQ(region.width, 5u);
        EXPECT_EQ(region.height, 5u);
        PickingRegion::Pixels data{};
        for (uint8_t i = 0; i < 25u; ++i)
            data[i * 3u] = i + 1u;
        const std::array<uint32_t, 9> expected{13u, 11u, 15u, 3u, 23u, 1u, 5u, 21u, 25u};
        for (size_t i = 0; i < expected.size(); ++i)
            EXPECT_EQ(region.Decode(data, region.points[i]), expected[i]);
    }

    TEST(PickingReadbackLifecycleTests, EdgeClickClampsTheBlockAndAvoidsDuplicateSamples)
    {
        using namespace NLS::Editor;
        const auto edge = PickingRegion::Around({0u, 2u}, {2u, 3u}, HitProxyPickingRequestKind::Click);
        ASSERT_EQ(edge.count, 4u);
        EXPECT_EQ(edge.width, 2u);
        EXPECT_EQ(edge.height, 3u);
        PickingRegion::Pixels data{};
        data[12] = 0x56u;
        data[13] = 0x34u;
        data[14] = 0x12u;
        data[3] = 9u;
        EXPECT_EQ(edge.Decode(data, edge.points.front()), 0x123456u);
        EXPECT_EQ(edge.Decode(data, edge.points[3]), 9u);
        EXPECT_EQ(PickingRegion::Around({2u, 1u}, {2u, 3u}, HitProxyPickingRequestKind::Click).count, 0u);
    }

    TEST(PickingReadbackLifecycleTests, HoverReadsOnlyTheExactPointerPixel)
    {
        using namespace NLS::Editor;
        const auto region = PickingRegion::Around({2u, 6u}, {8u, 8u}, HitProxyPickingRequestKind::Hover);
        EXPECT_EQ(region.left, 2u);
        EXPECT_EQ(region.top, 6u);
        EXPECT_EQ(region.width, 1u);
        EXPECT_EQ(region.height, 1u);
        EXPECT_EQ(region.count, 1u);
    }

    TEST(PickingReadbackLifecycleTests, PendingFrameIsNotReadableUntilReadbackIsAvailable)
    {
        TestScene scene;
        NLS::Editor::PickingReadbackLifecycle<TestScene> lifecycle;

        lifecycle.QueueSubmittedFrame({ &scene, 640u, 480u, 3u, nullptr });
        lifecycle.PromotePendingFrameIfReadbackAvailable(false);

        EXPECT_EQ(lifecycle.GetReadableFrame(), nullptr);
    }

    TEST(PickingReadbackLifecycleTests, PromotesPendingFrameWhenReadbackBecomesAvailable)
    {
        TestScene scene;
        NLS::Editor::PickingReadbackLifecycle<TestScene> lifecycle;

        lifecycle.QueueSubmittedFrame({ &scene, 640u, 480u, 5u, nullptr });
        lifecycle.PromotePendingFrameIfReadbackAvailable(true);

        const auto* readableFrame = lifecycle.GetReadableFrame();
        ASSERT_NE(readableFrame, nullptr);
        EXPECT_EQ(readableFrame->scene, &scene);
        EXPECT_EQ(readableFrame->width, 640u);
        EXPECT_EQ(readableFrame->height, 480u);
        EXPECT_EQ(readableFrame->serial, 5u);
    }

    TEST(PickingReadbackLifecycleTests, ImmediateReadableFrameSupportsSynchronousRendering)
    {
        TestScene scene;
        NLS::Editor::PickingReadbackLifecycle<TestScene> lifecycle;

        lifecycle.MarkSubmittedFrameImmediatelyReadable({ &scene, 320u, 240u, 7u, nullptr });

        const auto* readableFrame = lifecycle.GetReadableFrame();
        ASSERT_NE(readableFrame, nullptr);
        EXPECT_EQ(readableFrame->scene, &scene);
        EXPECT_EQ(readableFrame->width, 320u);
        EXPECT_EQ(readableFrame->height, 240u);
        EXPECT_EQ(readableFrame->serial, 7u);
    }

    TEST(PickingReadbackLifecycleTests, ResetSubmittedFrameClearsStaleReadableFrame)
    {
        TestScene scene;
        NLS::Editor::PickingReadbackLifecycle<TestScene> lifecycle;

        lifecycle.MarkSubmittedFrameImmediatelyReadable({ &scene, 320u, 240u, 9u, nullptr });
        lifecycle.ResetSubmittedFrame();

        EXPECT_EQ(lifecycle.GetReadableFrame(), nullptr);
    }

    TEST(PickingReadbackLifecycleTests, PixelReadbackInFlightSuppressesRepeatedAttemptsUntilCompleted)
    {
        NLS::Editor::PickingReadbackLifecycle<TestScene> lifecycle;

        EXPECT_TRUE(lifecycle.TryBeginPixelReadback());
        EXPECT_FALSE(lifecycle.TryBeginPixelReadback());

        lifecycle.EndPixelReadback();

        EXPECT_TRUE(lifecycle.TryBeginPixelReadback());
    }

    TEST(PickingReadbackLifecycleTests, PromotedReadableFramePreservesPickingSignature)
    {
        TestScene scene;
        NLS::Editor::PickingReadbackLifecycle<TestScene> lifecycle;
        const auto signature = MakeSignature();

        lifecycle.QueueSubmittedFrame({ &scene, 640u, 480u, 13u, nullptr, 0u, {}, signature });
        lifecycle.PromotePendingFrameIfReadbackAvailable(true);

        const auto* readableFrame = lifecycle.GetReadableFrame();
        ASSERT_NE(readableFrame, nullptr);
        EXPECT_TRUE(NLS::Editor::HitProxyPickingSignaturesMatch(
            signature,
            readableFrame->signature));
    }

    TEST(PickingReadbackLifecycleTests, CancellingUnpublishedFramePreservesEarlierReadableResult)
    {
        TestScene scene;
        NLS::Editor::PickingReadbackLifecycle<TestScene> lifecycle;
        lifecycle.MarkSubmittedFrameImmediatelyReadable({ &scene, 640u, 480u, 21u, nullptr });
        lifecycle.QueueSubmittedFrame({ &scene, 640u, 480u, 22u, nullptr });
        EXPECT_FALSE(lifecycle.CancelPendingFrame(21u));
        ASSERT_NE(lifecycle.GetPendingFrame(), nullptr);
        EXPECT_TRUE(lifecycle.CancelPendingFrame(22u));
        EXPECT_EQ(lifecycle.GetPendingFrame(), nullptr);
        lifecycle.PromotePendingFrameIfReadbackAvailable(true);
        ASSERT_NE(lifecycle.GetReadableFrame(), nullptr);
        EXPECT_EQ(lifecycle.GetReadableFrame()->serial, 21u);

        lifecycle.QueueSubmittedFrame({ &scene, 640u, 480u, 23u, nullptr });
        EXPECT_FALSE(lifecycle.CancelPendingFrame(22u));
        lifecycle.PromotePendingFrameIfReadbackAvailable(true);
        ASSERT_NE(lifecycle.GetReadableFrame(), nullptr);
        EXPECT_EQ(lifecycle.GetReadableFrame()->serial, 23u);
    }
}
