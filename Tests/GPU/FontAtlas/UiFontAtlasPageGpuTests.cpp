#include <gtest/gtest.h>

#include <Rendering/RHI/Backends/RHIDeviceFactory.h>
#include <Rendering/RHI/Core/RHIBinding.h>
#include <Rendering/RHI/Core/RHICommand.h>
#include <Rendering/RHI/Core/RHIDevice.h>
#include <Rendering/RHI/Core/RHIResource.h>
#include <Rendering/RHI/Core/RHISync.h>
#include <Rendering/Settings/DriverSettings.h>
#include <Rendering/UI/RHIUiFontAtlas.h>
#include <UI/Text/UIFontAtlas.h>

#include <array>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{
    namespace R = NLS::Render;
    namespace H = NLS::Render;

    constexpr uint32_t kPageSize = 64u;

    // Drives RHIUiFontAtlas on a real device and exposes the per-page textures
    // it created. No overlay pipeline or shader is involved: the contract under
    // test is "one texture per page, refreshed only when that page changes".
    struct AtlasHarness
    {
        std::shared_ptr<H::RHIDevice> device;
        std::shared_ptr<H::RHIBindingLayout> layout;
        std::shared_ptr<H::RHICommandPool> commandPool;
        std::shared_ptr<H::RHICommandBuffer> commandBuffer;
        std::shared_ptr<H::RHIFence> fence;
        R::RHIUiFontAtlas atlas;

        bool Initialize(std::string& error)
        {
            R::DriverSettings settings;
            settings.graphicsBackend = R::EGraphicsBackend::DX12;
            settings.debugMode = true;
            device = R::CreateRhiDevice(settings);
            if (device == nullptr || !device->IsBackendReady())
            {
                error = "DX12 device unavailable";
                return false;
            }

            H::RHIBindingLayoutDesc layoutDesc;
            layoutDesc.debugName = "UiFontAtlasPageTestLayout";
            layoutDesc.entries.push_back({
                "FontAtlasTexture",
                H::BindingType::Texture,
                0u, 0u, 1u,
                H::ShaderStageMask::Fragment,
                0u, 0u
            });
            layoutDesc.entries.push_back({
                "FontAtlasSampler",
                H::BindingType::Sampler,
                0u, 1u, 1u,
                H::ShaderStageMask::Fragment,
                0u, 0u
            });
            layout = device->CreateBindingLayout(layoutDesc);
            if (layout == nullptr)
            {
                error = "failed to create binding layout";
                return false;
            }
            commandPool = device->CreateCommandPool(H::QueueType::Graphics, "UiFontAtlasPageTest");
            commandBuffer = commandPool != nullptr
                ? commandPool->CreateCommandBuffer("UiFontAtlasPageTest")
                : nullptr;
            fence = device->CreateFence("UiFontAtlasPageTest");
            return commandBuffer != nullptr && fence != nullptr;
        }

        bool Upload(std::string& error)
        {
            commandBuffer->Begin();
            const bool uploaded = atlas.EnsureUploaded(
                *device, *commandBuffer, layout, 1u, error);
            commandBuffer->End();
            if (!uploaded)
                return false;

            fence->Reset();
            H::RHISubmitDesc submit;
            submit.commandBuffers = { commandBuffer };
            submit.signalFence = fence;
            const auto submitted = device->GetQueue(H::QueueType::Graphics)->SubmitChecked(submit);
            if (!submitted.Succeeded())
            {
                error = submitted.message;
                return false;
            }
            if (!fence->Wait(30000000000ull))
            {
                error = "atlas upload fence wait timed out";
                return false;
            }
            return true;
        }
    };
} // namespace

TEST(UiFontAtlasPageGpu, SingleGlyphChangeUploadsOnlyItsDirtyRegion)
{
#if !defined(_WIN32) || !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "DX12 acceptance with test hooks";
#else
    AtlasHarness harness;
    std::string error;
    ASSERT_TRUE(harness.Initialize(error)) << error;

    auto& sharedAtlas = NLS::UI::GetSharedUIFontAtlas();
    sharedAtlas.Clear();
    sharedAtlas.Configure(kPageSize, kPageSize, 4u);
    ASSERT_TRUE(sharedAtlas.EnsurePage(1u));
    ASSERT_TRUE(sharedAtlas.PaintPageRegionForTesting(0u, 4u, 4u, 8u, 8u,
        { 255u, 0u, 0u, 255u }));

    // First upload: the page is created, so the whole page must be copied.
    ASSERT_TRUE(harness.Upload(error)) << error;
    const auto fullPageBytes = harness.atlas.GetUploadedByteCount();
    EXPECT_EQ(fullPageBytes, uint64_t(kPageSize) * kPageSize * 4u);
    EXPECT_EQ(harness.atlas.GetRegionUploadCount(), 0u);
    EXPECT_EQ(harness.atlas.GetPageUploadCount(), 1u);

    // One glyph-sized change: only its rect may be re-uploaded.
    ASSERT_TRUE(sharedAtlas.PaintPageRegionForTesting(0u, 16u, 16u, 8u, 8u,
        { 0u, 255u, 0u, 255u }));
    const auto bytesBefore = harness.atlas.GetUploadedByteCount();
    ASSERT_TRUE(harness.Upload(error)) << error;
    const auto regionBytes = harness.atlas.GetUploadedByteCount() - bytesBefore;

    EXPECT_EQ(harness.atlas.GetRegionUploadCount(), 1u);
    EXPECT_EQ(regionBytes, uint64_t(8u) * 8u * 4u)
        << "a single glyph change must upload its rect, not the whole page";
    EXPECT_LT(regionBytes, fullPageBytes / 16u)
        << "region refresh must be far smaller than a full page";

    // Baseline table for the plan's Phase 0/1 acceptance record.
    std::cout << "[Baseline][UiFontAtlas] page=" << kPageSize << "x" << kPageSize
              << " fullPageBytes=" << fullPageBytes
              << " singleGlyphRegionBytes=" << regionBytes
              << " regionUploads=" << harness.atlas.GetRegionUploadCount()
              << " pageUploads=" << harness.atlas.GetPageUploadCount()
              << " totalBytes=" << harness.atlas.GetUploadedByteCount()
              << std::endl;
#endif
}

TEST(UiFontAtlasPageGpu, EachPageGetsItsOwnTexture)
{
#if !defined(_WIN32) || !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "DX12 acceptance with test hooks";
#else
    AtlasHarness harness;
    std::string error;
    ASSERT_TRUE(harness.Initialize(error)) << error;

    auto& sharedAtlas = NLS::UI::GetSharedUIFontAtlas();
    sharedAtlas.Clear();
    sharedAtlas.Configure(kPageSize, kPageSize, 4u);
    ASSERT_TRUE(sharedAtlas.EnsurePage(1u));
    NLS::UI::UIFontGlyph first;
    ASSERT_TRUE(sharedAtlas.EnsureGlyph({ 1u, 0x41u, 48u }, 1u, first, false));
    NLS::UI::UIFontGlyph second;
    ASSERT_TRUE(sharedAtlas.EnsureGlyph({ 1u, 0x42u, 48u }, 1u, second, false));
    ASSERT_EQ(sharedAtlas.GetPages().size(), 2u);
    ASSERT_EQ(first.pageIndex, 0u);
    ASSERT_EQ(second.pageIndex, 1u);

    ASSERT_TRUE(harness.Upload(error)) << error;
    const auto page0 = harness.atlas.TextureViewForPage(0u);
    const auto page1 = harness.atlas.TextureViewForPage(1u);
    ASSERT_NE(page0, nullptr);
    ASSERT_NE(page1, nullptr);
    EXPECT_NE(page0->GetTexture(), page1->GetTexture())
        << "each atlas page must own a distinct texture";
    EXPECT_NE(harness.atlas.BindingSetForPage(0u), harness.atlas.BindingSetForPage(1u))
        << "each page must bind its own texture";
    EXPECT_EQ(harness.atlas.TextureViewForPage(2u), nullptr);
#endif
}

TEST(UiFontAtlasPageGpu, AddingAPageKeepsExistingPageTextureIdentity)
{
#if !defined(_WIN32) || !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "DX12 acceptance with test hooks";
#else
    AtlasHarness harness;
    std::string error;
    ASSERT_TRUE(harness.Initialize(error)) << error;

    auto& sharedAtlas = NLS::UI::GetSharedUIFontAtlas();
    sharedAtlas.Clear();
    sharedAtlas.Configure(kPageSize, kPageSize, 4u);
    ASSERT_TRUE(sharedAtlas.EnsurePage(1u));
    // Fill page 0 so the next same-size glyph must open page 1.
    NLS::UI::UIFontGlyph first;
    ASSERT_TRUE(sharedAtlas.EnsureGlyph({ 1u, 0x41u, 48u }, 1u, first, false));
    ASSERT_EQ(first.pageIndex, 0u);
    ASSERT_EQ(sharedAtlas.GetPages().size(), 1u);
    ASSERT_TRUE(sharedAtlas.PaintPageForTesting(0u, { 255u, 0u, 0u, 255u }));

    ASSERT_TRUE(harness.Upload(error)) << error;
    const auto page0Before = harness.atlas.TextureViewForPage(0u);
    ASSERT_NE(page0Before, nullptr);

    // Nothing changed: a second prepare must not touch any page texture.
    ASSERT_TRUE(harness.Upload(error)) << error;
    EXPECT_FALSE(harness.atlas.UploadedAnyPage())
        << "an unchanged atlas must not re-upload";

    // A second page appears; only that page may be uploaded.
    NLS::UI::UIFontGlyph second;
    ASSERT_TRUE(sharedAtlas.EnsureGlyph({ 1u, 0x42u, 48u }, 2u, second, false));
    ASSERT_EQ(sharedAtlas.GetPages().size(), 2u);
    ASSERT_TRUE(sharedAtlas.PaintPageForTesting(1u, { 0u, 0u, 255u, 255u }));

    ASSERT_TRUE(harness.Upload(error)) << error;
    EXPECT_TRUE(harness.atlas.UploadedAnyPage());
    const auto uploaded = harness.atlas.UploadedPageTextureViews();
    ASSERT_EQ(uploaded.size(), 1u) << "only the new page should be uploaded";
    EXPECT_EQ(uploaded.front(), harness.atlas.TextureViewForPage(1u));

    const auto page0After = harness.atlas.TextureViewForPage(0u);
    EXPECT_EQ(page0Before->GetTexture(), page0After->GetTexture())
        << "page 0 must keep its texture identity when page 1 appears";

    // Refreshing page 1 must leave page 0 untouched as well.
    ASSERT_TRUE(sharedAtlas.PaintPageForTesting(1u, { 0u, 255u, 0u, 255u }));
    ASSERT_TRUE(harness.Upload(error)) << error;
    ASSERT_EQ(harness.atlas.UploadedPageTextureViews().size(), 1u);
    EXPECT_EQ(harness.atlas.UploadedPageTextureViews().front(),
        harness.atlas.TextureViewForPage(1u));
    EXPECT_EQ(page0Before->GetTexture(), harness.atlas.TextureViewForPage(0u)->GetTexture());
#endif
}
