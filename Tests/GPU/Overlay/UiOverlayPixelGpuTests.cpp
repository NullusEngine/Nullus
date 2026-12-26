#include <gtest/gtest.h>

#include <Core/ResourceManagement/ShaderManager.h>
#include <Core/ServiceLocator.h>
#include <Rendering/Context/RhiCommandListExecutor.h>
#include <Rendering/RHI/Backends/RHIDeviceFactory.h>
#include <Rendering/RHI/Core/RHIBinding.h>
#include <Rendering/RHI/Core/RHICommand.h>
#include <Rendering/RHI/Core/RHIDevice.h>
#include <Rendering/RHI/Core/RHIResource.h>
#include <Rendering/RHI/Core/RHISync.h>
#include <Rendering/Settings/DriverSettings.h>
#include <Rendering/UI/RHIUiOverlayRenderer.h>
#include <UI/Rendering/UIDrawSnapshot.h>
#include <UI/Rendering/UIDrawSnapshotAdapter.h>
#include <UI/Rendering/UIRenderTreeManager.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>
#include <UI/Text/UIFontAtlas.h>

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace
{
    namespace R = NLS::Render;
    namespace H = NLS::Render;

    constexpr uint32_t kWidth = 64u;
    constexpr uint32_t kHeight = 64u;
    constexpr uint32_t kPageSize = 64u;

    class UiOverlayPixelGpu : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto& executor = R::RhiCommandListExecutor::Get();
            if (!executor.IsInitialized())
            {
                executor.Initialize(R::RhiThreadMode::None, {}, nullptr, this);
                ownsExecutor = true;
            }
        }

        void TearDown() override
        {
            if (!ownsExecutor)
                return;
            auto& executor = R::RhiCommandListExecutor::Get();
            executor.Shutdown(R::RhiFlushFlags::ReleaseResources, this);
            executor.ResetForTesting();
        }

    private:
        bool ownsExecutor = false;
    };

    struct OverlayHarness
    {
        std::shared_ptr<H::RHIDevice> device;
        std::unique_ptr<NLS::Core::ShaderManager> shaders;
        R::RHIUiOverlayRenderer renderer;
        std::shared_ptr<H::RHITexture> target;
        std::shared_ptr<H::RHITextureView> targetView;
        std::shared_ptr<H::RHICommandPool> commandPool;
        std::shared_ptr<H::RHICommandBuffer> commandBuffer;
        std::shared_ptr<H::RHIFence> fence;

        ~OverlayHarness()
        {
            if (shaders != nullptr)
                NLS::Core::ServiceLocator::Remove<NLS::Core::ShaderManager>();
        }

        bool Initialize(std::string& error)
        {
            R::DriverSettings settings;
            settings.debugMode = true;
            device = R::CreateRhiDevice(settings);
            if (device == nullptr || !device->IsBackendReady())
            {
                error = "Platform graphics device unavailable";
                return false;
            }

            // The overlay resolves its shader through ShaderManager, which compiles
            // the engine HLSL on demand; point it at the source tree.
            shaders = std::make_unique<NLS::Core::ShaderManager>();
            const auto engineAssets =
                (std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Engine").string() + "/";
            shaders->ProvideAssetPaths("", engineAssets);
            NLS::Core::ServiceLocator::Provide(*shaders);

            H::RHITextureDesc targetDesc;
            targetDesc.extent = { kWidth, kHeight, 1u };
            targetDesc.format = H::TextureFormat::RGBA8;
            targetDesc.usage = H::TextureUsageFlags::ColorAttachment | H::TextureUsageFlags::CopySrc;
            target = device->CreateTexture(targetDesc);
            if (target == nullptr)
            {
                error = "failed to create overlay target";
                return false;
            }
            H::RHITextureViewDesc viewDesc;
            viewDesc.format = targetDesc.format;
            targetView = device->CreateTextureView(target, viewDesc);
            if (targetView == nullptr)
            {
                error = "failed to create overlay target view";
                return false;
            }
            commandPool = device->CreateCommandPool(H::QueueType::Graphics, "UiOverlayPixelTest");
            commandBuffer = commandPool != nullptr
                ? commandPool->CreateCommandBuffer("UiOverlayPixelTest")
                : nullptr;
            fence = device->CreateFence("UiOverlayPixelTest");
            return commandBuffer != nullptr && fence != nullptr;
        }

        bool Draw(const NLS::UI::UIDrawSnapshot& source, std::vector<uint8_t>& pixels, std::string& error)
        {
            NLS::UI::UIDrawSnapshotUvOptions uv;
            uv.whitePixelUv = NLS::UI::GetSharedUIFontAtlas().GetWhitePixelUv();
            uv.untexturedTextureId = NLS::UI::MakeUiFontAtlasTextureId(0u);
            uv.untexturedTextureGeneration = 1u;
            const auto snapshot = NLS::UI::AdaptUIDrawSnapshot(source, uv);
            if (snapshot == nullptr)
            {
                error = "failed to adapt the UI snapshot";
                return false;
            }

            return DrawFrame(
                [&](const auto& layout)
                { return renderer.PrepareFrameResources(*device, *commandBuffer, *snapshot, 0u, layout); },
                [&]
                { return renderer.RecordPrepared(*commandBuffer, *snapshot, 0u); },
                pixels,
                error);
        }

        bool Draw(const R::RHIUiCommandStreamSnapshot& stream, std::vector<uint8_t>& pixels, std::string& error)
        {
            return DrawFrame(
                [&](const auto& layout)
                { return renderer.PrepareCommandStreamResources(*device, *commandBuffer, stream, 0u, layout); },
                [&]
                { return renderer.RecordCommandStream(*commandBuffer, stream, 0u); },
                pixels,
                error);
        }

        template<typename Prepare, typename Record>
        bool DrawFrame(Prepare prepareFrame, Record recordFrame, std::vector<uint8_t>& pixels, std::string& error)
        {
            H::RHIRenderTargetLayoutDesc layout;
            layout.colorFormats = { H::TextureFormat::RGBA8 };
            layout.colorSpaces = { H::TextureColorSpace::Linear };
            layout.sampleCount = 1u;

            commandPool->Reset();
            commandBuffer->Reset();
            commandBuffer->Begin();
            const auto prepare = prepareFrame(layout);
            if (!prepare.success)
            {
                error = prepare.message;
                commandBuffer->End();
                return false;
            }

            H::RHIRenderPassDesc pass;
            pass.renderArea = { 0u, 0u, kWidth, kHeight };
            H::RHIRenderPassColorAttachmentDesc colour;
            colour.view = targetView;
            colour.clearValue = { 0.0f, 0.0f, 0.0f, 1.0f };
            pass.colorAttachments = { colour };
            commandBuffer->BeginRenderPass(pass);
            commandBuffer->SetViewport({ 0.0f, 0.0f, float(kWidth), float(kHeight), 0.0f, 1.0f });
            commandBuffer->SetScissor({ 0u, 0u, kWidth, kHeight });
            const auto record = recordFrame();
            commandBuffer->EndRenderPass();
            commandBuffer->End();
            if (!record.success)
            {
                error = record.message;
                return false;
            }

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
                error = "overlay fence wait timed out";
                return false;
            }

            pixels.assign(size_t(kWidth) * kHeight * 4u, 0u);
            const auto read = device->BeginReadPixels(
                target, 0u, 0u, kWidth, kHeight,
                R::EPixelDataFormat::RGBA,
                R::EPixelDataType::UNSIGNED_BYTE,
                pixels.data());
            if (!read.Succeeded())
            {
                error = read.message;
                return false;
            }
            if (read.completion != nullptr)
                return read.completion->Wait(30000000000ull).Succeeded();
            return true;
        }
    };

    std::array<uint8_t, 4> PixelAt(const std::vector<uint8_t>& pixels, int x, int y)
    {
        const size_t index = (size_t(y) * kWidth + size_t(x)) * 4u;
        return { pixels[index], pixels[index + 1u], pixels[index + 2u], pixels[index + 3u] };
    }
} // namespace

TEST_F(UiOverlayPixelGpu, PageTexturesReachTheScreenThroughTheOverlayShader)
{
#if (!defined(_WIN32) && !NLS_HAS_METAL) || !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "Requires DX12 or Metal and test hooks";
#else
    OverlayHarness harness;
    std::string error;
    ASSERT_TRUE(harness.Initialize(error)) << error;

    auto& atlas = NLS::UI::GetSharedUIFontAtlas();
    atlas.Clear();
    atlas.Configure(kPageSize, kPageSize, 4u);
    ASSERT_TRUE(atlas.EnsurePage(1u));
    NLS::UI::UIFontGlyph first;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 0x41u, 48u }, 1u, first, false));
    NLS::UI::UIFontGlyph second;
    ASSERT_TRUE(atlas.EnsureGlyph({ 1u, 0x42u, 48u }, 1u, second, false));
    ASSERT_EQ(atlas.GetPages().size(), 2u);
    ASSERT_TRUE(atlas.PaintPageForTesting(0u, { 255u, 0u, 0u, 255u }));
    ASSERT_TRUE(atlas.PaintPageForTesting(1u, { 0u, 255u, 0u, 255u }));

    // Two full-screen halves, each sampling its own page texture.
    NLS::UI::UIDrawSnapshot snapshot;
    snapshot.frameId = 1u;
    snapshot.viewportWidth = kWidth;
    snapshot.viewportHeight = kHeight;
    snapshot.AddTexturedQuad(0.0f, 0.0f, 32.0f, 64.0f,
        { 0.25f, 0.25f }, { 0.75f, 0.75f },
        { 1.0f, 1.0f, 1.0f, 1.0f },
        NLS::UI::UIClipIndexNone, NLS::UI::MakeUiFontAtlasTextureId(0u), 0u, 1u);
    snapshot.AddTexturedQuad(32.0f, 0.0f, 64.0f, 64.0f,
        { 0.25f, 0.25f }, { 0.75f, 0.75f },
        { 1.0f, 1.0f, 1.0f, 1.0f },
        NLS::UI::UIClipIndexNone, NLS::UI::MakeUiFontAtlasTextureId(1u), 0u, 1u);

    std::vector<uint8_t> pixels;
    ASSERT_TRUE(harness.Draw(snapshot, pixels, error)) << error;

    // Full-screen pixel evidence: the sampled page colour must land on screen.
    EXPECT_EQ(PixelAt(pixels, 16, 32), (std::array<uint8_t, 4>{ 255u, 0u, 0u, 255u }))
        << "the left half must sample page 0";
    EXPECT_EQ(PixelAt(pixels, 48, 32), (std::array<uint8_t, 4>{ 0u, 255u, 0u, 255u }))
        << "the right half must sample page 1";

    // Baseline: overlay upload counters for the same frame.
    std::cout << "[Baseline][UiOverlay] pages=" << atlas.GetPages().size()
              << " pageUploads=" << harness.renderer.GetFontAtlasPageUploadCount()
              << " uploadedBytes=" << harness.renderer.GetFontAtlasUploadedByteCount()
              << std::endl;
#endif
}

TEST_F(UiOverlayPixelGpu, RoundedPreviewMaskKeepsInteriorAndClipsCornersUnlessInverted)
{
#if (!defined(_WIN32) && !NLS_HAS_METAL) || !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "Requires DX12 or Metal and test hooks";
#else
    OverlayHarness harness;
    std::string error;
    ASSERT_TRUE(harness.Initialize(error)) << error;
    auto& atlas = NLS::UI::GetSharedUIFontAtlas();
    atlas.Clear();
    atlas.Configure(kPageSize, kPageSize, 4u);
    ASSERT_TRUE(atlas.EnsurePage(0u));
    ASSERT_TRUE(atlas.PaintPageForTesting(0u, {255u, 255u, 255u, 255u}));

    NLS::UI::UIDrawSnapshot source;
    source.frameId = 1u;
    source.viewportWidth = kWidth;
    source.viewportHeight = kHeight;
    const auto page = NLS::UI::MakeUiFontAtlasTextureId(0u);
    for (const bool inverted : {false, true})
    {
        const float x = inverted ? 32.0f : 0.0f;
        NLS::UI::UIDrawMaskLayer mask;
        mask.kind = NLS::UI::UIMaskKind::Rect;
        mask.rect = {x, 16.0f, x + 32.0f, 48.0f};
        mask.cornerRadii = {8.0f, 8.0f, 8.0f, 8.0f};
        mask.inverted = inverted;
        const auto layer = source.AddMaskLayer(mask);
        source.currentMaskStackIndex = source.InternMaskStack(&layer, 1u);
        source.AddTexturedQuad(x, 16.0f, x + 32.0f, 48.0f, {0.25f, 0.25f}, {0.75f, 0.75f}, {1.0f, 0.0f, 0.0f, 1.0f}, NLS::UI::UIClipIndexNone, page, 0u, 1u);
    }

    std::vector<uint8_t> pixels;
    ASSERT_TRUE(harness.Draw(source, pixels, error)) << error;
    const std::array<uint8_t, 4> red{255u, 0u, 0u, 255u};
    const std::array<uint8_t, 4> black{0u, 0u, 0u, 255u};
    EXPECT_EQ(PixelAt(pixels, 16, 32), red);
    EXPECT_EQ(PixelAt(pixels, 48, 32), black);
    for (const int x : {0, 31})
    {
        for (const int y : {16, 47})
        {
            EXPECT_EQ(PixelAt(pixels, x, y), black);
            EXPECT_EQ(PixelAt(pixels, x + 32, y), red);
        }
    }
#endif
}

TEST_F(UiOverlayPixelGpu, PendingResizeClipsLargerUiFrameToAcquiredTarget)
{
#if (!defined(_WIN32) && !NLS_HAS_METAL) || !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "Requires DX12 or Metal and test hooks";
#else
    OverlayHarness harness;
    std::string error;
    ASSERT_TRUE(harness.Initialize(error)) << error;
    auto& atlas = NLS::UI::GetSharedUIFontAtlas();
    atlas.Clear();
    atlas.Configure(kPageSize, kPageSize, 4u);
    ASSERT_TRUE(atlas.EnsurePage(0u));
    ASSERT_TRUE(atlas.PaintPageForTesting(0u, {255u, 255u, 255u, 255u}));

    NLS::UI::UIDrawSnapshot source;
    source.frameId = 1u;
    source.viewportWidth = 96u;
    source.viewportHeight = 80u;
    source.clips.push_back({16.0f, 8.0f, 96.0f, 80.0f});
    source.clips.push_back({72.0f, 0.0f, 96.0f, 80.0f});
    const auto page = NLS::UI::MakeUiFontAtlasTextureId(0u);
    source.AddTexturedQuad(0.0f, 0.0f, 96.0f, 80.0f, {0.25f, 0.25f}, {0.75f, 0.75f}, {1.0f, 0.0f, 0.0f, 1.0f}, 0u, page, 0u, 1u);
    source.AddTexturedQuad(0.0f, 0.0f, 96.0f, 80.0f, {0.25f, 0.25f}, {0.75f, 0.75f}, {0.0f, 1.0f, 0.0f, 1.0f}, 1u, page, 0u, 1u);

    std::vector<uint8_t> pixels;
    ASSERT_TRUE(harness.Draw(source, pixels, error)) << error;
    const std::array<uint8_t, 4> black{0u, 0u, 0u, 255u};
    const std::array<uint8_t, 4> red{255u, 0u, 0u, 255u};
    EXPECT_EQ(PixelAt(pixels, 15, 8), black);
    EXPECT_EQ(PixelAt(pixels, 16, 7), black);
    EXPECT_EQ(PixelAt(pixels, 16, 8), red);
    EXPECT_EQ(PixelAt(pixels, kWidth - 1, kHeight - 1), red);
#endif
}

TEST_F(UiOverlayPixelGpu, ResizingChildClipsCommandsAtIndependentFramebufferScales)
{
#if (!defined(_WIN32) && !NLS_HAS_METAL) || !defined(NLS_ENABLE_TEST_HOOKS)
    GTEST_SKIP() << "Requires DX12 or Metal and test hooks";
#else
    OverlayHarness harness;
    std::string error;
    ASSERT_TRUE(harness.Initialize(error)) << error;
    auto& atlas = NLS::UI::GetSharedUIFontAtlas();
    atlas.Clear();
    atlas.Configure(kPageSize, kPageSize, 4u);
    ASSERT_TRUE(atlas.EnsurePage(0u));
    ASSERT_TRUE(atlas.PaintPageForTesting(0u, {255u, 255u, 255u, 255u}));

    NLS::UI::UIDrawSnapshot source;
    source.frameId = 1u;
    source.viewportWidth = kWidth;
    source.viewportHeight = kHeight / 2u;
    source.clips.push_back({16.0f, 8.0f, 48.0f, 24.0f});
    const auto page = NLS::UI::MakeUiFontAtlasTextureId(0u);
    source.AddTexturedQuad(0.0f, 0.0f, 32.0f, 32.0f, {0.25f, 0.25f}, {0.75f, 0.75f}, {1.0f, 0.0f, 0.0f, 1.0f}, 0u, page, 0u, 1u);
    source.AddTexturedQuad(32.0f, 0.0f, 64.0f, 32.0f, {0.25f, 0.25f}, {0.75f, 0.75f}, {0.0f, 1.0f, 0.0f, 1.0f}, 0u, page, 0u, 1u);

    NLS::UI::UIRenderTreeManager tree;
    ASSERT_TRUE(tree.SetSnapshot(source));
    ASSERT_TRUE(tree.ProcessChanges());
    R::RHIUiCommandStreamSnapshot stream;
    stream.commands = tree.GetCommands();
    stream.device = tree.GetDevice();
    stream.shaderInfos = tree.GetShaderInfos();
    stream.clipTexture = tree.GetClipTexture();
    stream.params.frameId = source.frameId;
    stream.params.viewportWidth = source.viewportWidth;
    stream.params.viewportHeight = source.viewportHeight;
    stream.params.framebufferScaleY = 2.0f;

    std::vector<uint8_t> pixels;
    auto stagedStream = std::make_shared<R::RHIUiCommandStreamSnapshot>(stream);
    harness.renderer.StageCommandStream(stagedStream, 0u);
    ASSERT_TRUE(harness.Draw(*stagedStream, pixels, error)) << error;
    const std::array<uint8_t, 4> red{255u, 0u, 0u, 255u};
    const std::array<uint8_t, 4> green{0u, 255u, 0u, 255u};
    const std::array<uint8_t, 4> black{0u, 0u, 0u, 255u};
    EXPECT_EQ(PixelAt(pixels, 16, 16), red);
    EXPECT_EQ(PixelAt(pixels, 31, 32), red);
    EXPECT_EQ(PixelAt(pixels, 32, 32), green);
    EXPECT_EQ(PixelAt(pixels, 47, 47), green);
    EXPECT_EQ(PixelAt(pixels, 15, 32), black);
    EXPECT_EQ(PixelAt(pixels, 48, 32), black);
    EXPECT_EQ(PixelAt(pixels, 32, 15), black);
    EXPECT_EQ(PixelAt(pixels, 32, 48), black);

    harness.renderer.StageCommandStream(stagedStream, 0u);
    stream.params.viewportHeight = kHeight;
    stream.params.framebufferScaleY = 1.0f;
    ASSERT_TRUE(harness.Draw(stream, pixels, error)) << error;
    EXPECT_EQ(PixelAt(pixels, 16, 10), red);
    EXPECT_EQ(PixelAt(pixels, 16, 7), black);
    EXPECT_EQ(PixelAt(pixels, 32, 23), green);
    EXPECT_EQ(PixelAt(pixels, 32, 24), black);
#endif
}
