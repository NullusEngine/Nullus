#include <chrono>

#include <gtest/gtest.h>

#include "Rendering/Context/SwapchainResizePolicy.h"
#include "Rendering/RHI/Backends/DX12/DX12PresentPolicy.h"

using namespace std::chrono_literals;

TEST(SwapchainResizePolicyTests, InteractiveResizeAppliesImmediatelyByDefault)
{
    EXPECT_EQ(NLS::Render::GetInteractiveSwapchainResizeDebounce(), 0ms);
    EXPECT_TRUE(NLS::Render::ShouldApplyPendingSwapchainResize(0ms));
}

TEST(SwapchainResizePolicyTests, HonorsCustomDebounceWhenExplicitlyProvided)
{
    EXPECT_FALSE(NLS::Render::ShouldApplyPendingSwapchainResize(10ms, 100ms));
    EXPECT_TRUE(NLS::Render::ShouldApplyPendingSwapchainResize(100ms, 100ms));
    EXPECT_TRUE(NLS::Render::ShouldApplyPendingSwapchainResize(150ms, 100ms));
}

TEST(DX12PresentationTests, WindowedSwapchainsKeepTearingWhenDisplayModeSwitchesAreUnavailable)
{
    EXPECT_EQ(NLS::Render::ResolveDX12SwapchainFlags(true, false), 0x800u);
    EXPECT_EQ(NLS::Render::ResolveDX12SwapchainFlags(false, false), 0u);
    EXPECT_EQ(NLS::Render::ResolveDX12SwapchainFlags(true, true), 0x801u);
    EXPECT_EQ(NLS::Render::ResolveDX12SwapchainFlags(false, true), 1u);
}

TEST(DX12PresentationTests, ExclusiveFullscreenNeverRequestsTearing)
{
    EXPECT_EQ(NLS::Render::ResolveDX12PresentFlags(false, true, true), 0u);
    EXPECT_EQ(NLS::Render::ResolveDX12PresentFlags(false, true, false), 0x200u);
    EXPECT_EQ(NLS::Render::ResolveDX12PresentFlags(true, true, false), 0u);
    EXPECT_EQ(NLS::Render::ResolveDX12PresentFlags(false, false, false), 0u);
}

TEST(DX12PresentationTests, VsyncControlsPresentSyncInterval)
{
    EXPECT_EQ(NLS::Render::ResolveDX12PresentSyncInterval(true), 1u);
    EXPECT_EQ(NLS::Render::ResolveDX12PresentSyncInterval(false), 0u);
}
