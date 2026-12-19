#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <algorithm>
#include <memory>
#include <string_view>
#include <vector>

#include "Core/ServiceLocator.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Tests/Support/TestServiceLocatorOverrides.h"
#include "Assets/AssetThumbnailService.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/SerializedFile.h"
#include "Guid.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Assets/TextureFileIcon.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/ResourceManagement/TextureArtifactUpload.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/Resources/Loaders/TextureLoader.h"
#include "Rendering/Resources/Texture.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/Resources/TextureCube.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/Settings/EGraphicsBackend.h"
#include <Image.h>

namespace
{
    size_t CountTelemetryStage(
        const std::vector<NLS::Core::ArtifactLoadTelemetryRecord>& records,
        const NLS::Core::ArtifactLoadTelemetryStage stage)
    {
        return static_cast<size_t>(std::count_if(
            records.begin(),
            records.end(),
            [stage](const auto& record)
            {
                return record.stage == stage;
            }));
    }

    void WriteBytes(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        output.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }

    class TestAdapter final : public NLS::Render::RHIAdapter
    {
    public:
        std::string_view GetDebugName() const override { return "TextureResourceLifecycleTestsAdapter"; }
        NLS::Render::NativeBackendType GetBackendType() const override { return NLS::Render::NativeBackendType::DX12; }
        std::string_view GetVendor() const override { return "TestVendor"; }
        std::string_view GetHardware() const override { return "TestHardware"; }
    };

    class TestTexture final : public NLS::Render::RHITexture
    {
    public:
        explicit TestTexture(NLS::Render::RHITextureDesc desc)
            : m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override { return NLS::Render::ResourceState::Unknown; }

    private:
        NLS::Render::RHITextureDesc m_desc {};
    };

    class TestTextureView final : public NLS::Render::RHITextureView
    {
    public:
        TestTextureView(
            std::shared_ptr<NLS::Render::RHITexture> texture,
            NLS::Render::RHITextureViewDesc desc)
            : m_texture(std::move(texture))
            , m_desc(std::move(desc))
        {
        }

        std::string_view GetDebugName() const override { return m_desc.debugName; }
        const NLS::Render::RHITextureViewDesc& GetDesc() const override { return m_desc; }
        const std::shared_ptr<NLS::Render::RHITexture>& GetTexture() const override { return m_texture; }

    private:
        std::shared_ptr<NLS::Render::RHITexture> m_texture;
        NLS::Render::RHITextureViewDesc m_desc {};
    };

    class TestExplicitDevice final : public NLS::Render::RHIDevice
    {
    public:
        using NLS::Render::RHIDevice::CreateBuffer;
        using NLS::Render::RHIDevice::CreateTexture;

        TestExplicitDevice()
            : m_adapter(std::make_shared<TestAdapter>())
        {
            m_nativeDeviceInfo.backend = NLS::Render::NativeBackendType::DX12;
            m_capabilities.backendReady = true;
            m_capabilities.supportsGraphics = true;
            m_capabilities.supportsCurrentSceneRenderer = true;
        }

        std::string_view GetDebugName() const override { return "TextureResourceLifecycleTestsDevice"; }
        const std::shared_ptr<NLS::Render::RHIAdapter>& GetAdapter() const override { return m_adapter; }
        const NLS::Render::RHIDeviceCapabilities& GetCapabilities() const override { return m_capabilities; }
        NLS::Render::NativeRenderDeviceInfo GetNativeDeviceInfo() const override { return m_nativeDeviceInfo; }
        bool IsBackendReady() const override { return true; }
        std::shared_ptr<NLS::Render::RHIQueue> GetQueue(NLS::Render::QueueType) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHISwapchain> CreateSwapchain(const NLS::Render::SwapchainDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIBuffer> CreateBuffer(
            const NLS::Render::RHIBufferDesc&,
            const NLS::Render::RHIBufferUploadDesc&) override
        {
            return nullptr;
        }
        std::shared_ptr<NLS::Render::RHITexture> CreateTexture(
            const NLS::Render::RHITextureDesc& desc,
            const NLS::Render::RHITextureUploadDesc& uploadDesc) override
        {
            ++textureCreateCalls;
            lastTextureUploadDesc = uploadDesc;
            if (failTextureCreateCall != 0u && textureCreateCalls == failTextureCreateCall)
                return nullptr;

            return std::make_shared<TestTexture>(desc);
        }
        std::shared_ptr<NLS::Render::RHITextureView> CreateTextureView(
            const std::shared_ptr<NLS::Render::RHITexture>& texture,
            const NLS::Render::RHITextureViewDesc& desc) override
        {
            return std::make_shared<TestTextureView>(texture, desc);
        }
        std::shared_ptr<NLS::Render::RHISampler> CreateSampler(const NLS::Render::SamplerDesc&, std::string = {}) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIBindingLayout> CreateBindingLayout(const NLS::Render::RHIBindingLayoutDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIBindingSet> CreateBindingSet(const NLS::Render::RHIBindingSetDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIPipelineLayout> CreatePipelineLayout(const NLS::Render::RHIPipelineLayoutDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIShaderModule> CreateShaderModule(const NLS::Render::RHIShaderModuleDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIGraphicsPipeline> CreateGraphicsPipeline(const NLS::Render::RHIGraphicsPipelineDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIComputePipeline> CreateComputePipeline(const NLS::Render::RHIComputePipelineDesc&) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHICommandPool> CreateCommandPool(NLS::Render::QueueType, std::string = {}) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHIFence> CreateFence(std::string = {}) override { return nullptr; }
        std::shared_ptr<NLS::Render::RHISemaphore> CreateSemaphore(std::string = {}) override { return nullptr; }
        NLS::Render::RHIUpdateResult UpdateTexture(const NLS::Render::RHITextureUpdateDesc& desc) override
        {
            ++textureUpdateCalls;
            lastTextureUpdateDesc = desc;
            return textureUpdateResult;
        }
        void ReadPixels(
            const std::shared_ptr<NLS::Render::RHITexture>&,
            uint32_t,
            uint32_t,
            uint32_t,
            uint32_t,
            NLS::Render::EPixelDataFormat,
            NLS::Render::EPixelDataType,
            void*) override {}

        size_t textureCreateCalls = 0u;
        size_t failTextureCreateCall = 0u;
        size_t textureUpdateCalls = 0u;
        NLS::Render::RHITextureUploadDesc lastTextureUploadDesc {};
        NLS::Render::RHITextureUpdateDesc lastTextureUpdateDesc {};
        NLS::Render::RHIUpdateResult textureUpdateResult {
            NLS::Render::RHIUpdateStatusCode::Success,
            {}
        };

    private:
        std::shared_ptr<NLS::Render::RHIAdapter> m_adapter;
        NLS::Render::NativeRenderDeviceInfo m_nativeDeviceInfo {};
        NLS::Render::RHIDeviceCapabilities m_capabilities {};
    };

    class TestTextureResource final : public NLS::Render::Texture
    {
    public:
        using NLS::Render::Texture::Texture;

        bool RecreateForTest(uint32_t width, uint32_t height, const void* initialData)
        {
            const size_t initialDataSize = initialData != nullptr
                ? static_cast<size_t>(width) * static_cast<size_t>(height) * sizeof(uint32_t)
                : 0u;
            return RecreateRHITextureIfNeeded(
                width,
                height,
                NLS::Render::TextureFormat::RGBA8,
                NLS::Render::TextureFilter::Nearest,
                NLS::Render::TextureFilter::Nearest,
                NLS::Render::TextureWrap::Repeat,
                NLS::Render::TextureWrap::Repeat,
                false,
                initialData,
                initialDataSize);
        }
    };

    void SetTextureTestDevice(
        NLS::Render::Driver& driver,
        const std::shared_ptr<TestExplicitDevice>& device)
    {
        NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(driver);
        // These devices exercise texture creation and upload, without a native queue.
        (void)NLS::Render::DriverTestAccess::EnsureFrameContext(driver, 0u);
        NLS::Render::DriverTestAccess::SetExplicitDevice(driver, device);
    }
}

TEST(TextureResourceLifecycleTests, FailedRecreateKeepsPreviousTextureAndView)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    TestTextureResource texture;
    const auto previousTexture = texture.GetTextureHandle();
    const auto previousView = texture.GetOrCreateExplicitTextureView("PreviousTextureView");
    ASSERT_NE(previousTexture, nullptr);
    ASSERT_NE(previousView, nullptr);

    const uint32_t pixel = 0xffffffffu;
    explicitDevice->failTextureCreateCall = explicitDevice->textureCreateCalls + 1u;
    texture.RecreateForTest(2u, 2u, &pixel);

    ASSERT_EQ(texture.GetTextureHandle(), previousTexture);
    ASSERT_EQ(texture.GetOrCreateExplicitTextureView("AfterFailedRecreateView"), previousView);
    EXPECT_EQ(texture.GetTextureHandle()->GetDesc().extent.width, 1u);
    EXPECT_EQ(texture.GetTextureHandle()->GetDesc().extent.height, 1u);
}

TEST(TextureResourceLifecycleTests, SameSizeTextureDataUpdateUsesInPlaceUploadInsteadOfRecreate)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    TestTextureResource texture;
    const uint32_t firstPixels[4] = { 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu };
    ASSERT_TRUE(texture.RecreateForTest(2u, 2u, firstPixels));
    const auto createdTexture = texture.GetTextureHandle();
    const size_t createCallsAfterFirstUpload = explicitDevice->textureCreateCalls;

    const uint32_t updatedPixels[4] = { 0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xffffffffu };
    ASSERT_TRUE(texture.RecreateForTest(2u, 2u, updatedPixels));

    EXPECT_EQ(texture.GetTextureHandle(), createdTexture);
    EXPECT_EQ(explicitDevice->textureCreateCalls, createCallsAfterFirstUpload);
    ASSERT_EQ(explicitDevice->textureUpdateCalls, 1u);
    EXPECT_EQ(explicitDevice->lastTextureUpdateDesc.texture, createdTexture);
    EXPECT_EQ(explicitDevice->lastTextureUpdateDesc.extent.width, 2u);
    EXPECT_EQ(explicitDevice->lastTextureUpdateDesc.extent.height, 2u);
    EXPECT_EQ(explicitDevice->lastTextureUpdateDesc.rowPitch, 8u);
}

TEST(TextureResourceLifecycleTests, UnsupportedTextureUpdatesReplaceOnlyAfterSuccessfulUpload)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto device = std::make_shared<TestExplicitDevice>(); SetTextureTestDevice(driver,device);
    TestTextureResource texture;
    const auto original = texture.GetTextureHandle();
    const auto originalView = texture.GetOrCreateExplicitTextureView("TextureBeforeUnsupportedUpdate");
    const uint32_t pixel = 0xff0000ff;
    device->textureUpdateResult = {NLS::Render::RHIUpdateStatusCode::BackendFailure,"Failed upload"};
    EXPECT_FALSE(texture.RecreateForTest(1,1,&pixel)); EXPECT_EQ(texture.GetTextureHandle(),original);
    device->textureUpdateResult.code = NLS::Render::RHIUpdateStatusCode::Unsupported;
    device->failTextureCreateCall = device->textureCreateCalls+1;
    EXPECT_FALSE(texture.RecreateForTest(1,1,&pixel));
    EXPECT_EQ(texture.GetTextureHandle(),original);
    EXPECT_EQ(texture.GetOrCreateExplicitTextureView("TextureAfterRejectedUpload"),originalView);
    ASSERT_TRUE(texture.RecreateForTest(1,1,&pixel));
    EXPECT_NE(texture.GetTextureHandle(),original);
    EXPECT_NE(texture.GetOrCreateExplicitTextureView("TextureAfterSuccessfulUpload"),originalView);
    EXPECT_EQ(device->lastTextureUploadDesc.data,&pixel);
    EXPECT_EQ(device->lastTextureUploadDesc.dataSize,sizeof(pixel));
}

TEST(TextureResourceLifecycleTests, FailedCreateFromMemoryUploadKeepsFallbackTextureCompatibility)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    uint8_t pixels[2u * 2u * 4u] {};
    explicitDevice->failTextureCreateCall = explicitDevice->textureCreateCalls + 2u;

    std::unique_ptr<NLS::Render::Texture2D> texture(
        NLS::Render::TextureLoader::CreateFromMemory(
            pixels,
            2u,
            2u,
            NLS::Render::ETextureFilteringMode::NEAREST,
            NLS::Render::ETextureFilteringMode::NEAREST,
            false));

    ASSERT_NE(texture, nullptr);
    ASSERT_NE(texture->GetTextureHandle(), nullptr);
    EXPECT_EQ(explicitDevice->textureCreateCalls, 2u);
    EXPECT_EQ(texture->GetTextureHandle()->GetDesc().extent.width, 1u);
    EXPECT_EQ(texture->GetTextureHandle()->GetDesc().extent.height, 1u);
    EXPECT_EQ(texture->width, 1u);
    EXPECT_EQ(texture->height, 1u);
}

TEST(TextureResourceLifecycleTests, CreateFromMemoryPreservesFallbackTextureCompatibility)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    uint8_t pixels[3u * 2u * 4u] {};
    std::unique_ptr<NLS::Render::Texture2D> texture(
        NLS::Render::TextureLoader::CreateFromMemory(
            pixels,
            3u,
            2u,
            NLS::Render::ETextureFilteringMode::NEAREST,
            NLS::Render::ETextureFilteringMode::NEAREST,
            false));

    ASSERT_NE(texture, nullptr);
    ASSERT_NE(texture->GetTextureHandle(), nullptr);
    EXPECT_EQ(explicitDevice->textureCreateCalls, 2u)
        << "The generic image loader keeps its 1x1 fallback texture compatibility for older callers.";
    EXPECT_EQ(texture->GetTextureHandle()->GetDesc().extent.width, 3u);
    EXPECT_EQ(texture->GetTextureHandle()->GetDesc().extent.height, 2u);
    EXPECT_EQ(texture->width, 3u);
    EXPECT_EQ(texture->height, 2u);
}

TEST(TextureResourceLifecycleTests, CreateFromRgba8MemoryUploadsDirectly)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    uint8_t pixels[3u * 2u * 4u] {};
    std::unique_ptr<NLS::Render::Texture2D> texture(
        NLS::Render::TextureLoader::CreateFromRgba8Memory(
            pixels,
            sizeof(pixels),
            3u,
            2u,
            NLS::Render::ETextureFilteringMode::NEAREST,
            NLS::Render::ETextureFilteringMode::NEAREST,
            false));

    ASSERT_NE(texture, nullptr);
    ASSERT_NE(texture->GetTextureHandle(), nullptr);
    EXPECT_EQ(explicitDevice->textureCreateCalls, 1u);
    EXPECT_EQ(explicitDevice->lastTextureUploadDesc.data, pixels);
    EXPECT_EQ(explicitDevice->lastTextureUploadDesc.dataSize, sizeof(pixels));
    EXPECT_EQ(explicitDevice->lastTextureUploadDesc.rowPitch, 12u);
    EXPECT_EQ(explicitDevice->lastTextureUploadDesc.slicePitch, sizeof(pixels));
    EXPECT_EQ(texture->width, 3u);
    EXPECT_EQ(texture->height, 2u);
}

TEST(TextureResourceLifecycleTests, FailedCreateFromRgba8MemoryUploadReturnsNullWithoutFallbackTexture)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    uint8_t pixels[2u * 2u * 4u] {};
    explicitDevice->failTextureCreateCall = explicitDevice->textureCreateCalls + 1u;

    std::unique_ptr<NLS::Render::Texture2D> texture(
        NLS::Render::TextureLoader::CreateFromRgba8Memory(
            pixels,
            sizeof(pixels),
            2u,
            2u,
            NLS::Render::ETextureFilteringMode::NEAREST,
            NLS::Render::ETextureFilteringMode::NEAREST,
            false));

    EXPECT_EQ(texture, nullptr);
    EXPECT_EQ(explicitDevice->textureCreateCalls, 1u);

    texture.reset(NLS::Render::TextureLoader::CreateFromRgba8Memory(
        pixels,
        sizeof(pixels),
        UINT32_MAX,
        UINT32_MAX,
        NLS::Render::ETextureFilteringMode::NEAREST,
        NLS::Render::ETextureFilteringMode::NEAREST,
        false));
    EXPECT_EQ(texture, nullptr);
    EXPECT_EQ(explicitDevice->textureCreateCalls, 1u);
}

TEST(TextureResourceLifecycleTests, FailedTextureArtifactUploadReturnsNull)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    NLS::Render::TextureArtifactData artifact;
    artifact.width = 2u;
    artifact.height = 2u;
    artifact.format = NLS::Render::TextureFormat::RGBA8;
    artifact.mips.push_back({
        0u,
        2u,
        2u,
        8u,
        16u,
        std::vector<uint8_t>(16u, 255u)
    });

    explicitDevice->failTextureCreateCall = explicitDevice->textureCreateCalls + 1u;
    auto* texture = NLS::Render::TextureLoader::CreateFromArtifact(
        artifact,
        NLS::Render::ETextureFilteringMode::NEAREST,
        NLS::Render::ETextureFilteringMode::NEAREST,
        false);

    EXPECT_EQ(texture, nullptr);
}

TEST(TextureResourceLifecycleTests, TextureArtifactUploadCreatesOnlyFinalTexture)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    NLS::Render::TextureArtifactData artifact;
    artifact.width = 2u;
    artifact.height = 2u;
    artifact.format = NLS::Render::TextureFormat::RGBA8;
    artifact.mips.push_back({
        0u,
        2u,
        2u,
        8u,
        16u,
        std::vector<uint8_t>(16u, 255u)
    });

    auto* texture = NLS::Render::TextureLoader::CreateFromArtifact(
        artifact,
        NLS::Render::ETextureFilteringMode::NEAREST,
        NLS::Render::ETextureFilteringMode::NEAREST,
        false);

    ASSERT_NE(texture, nullptr);
    EXPECT_EQ(explicitDevice->textureCreateCalls, 1u);
    EXPECT_EQ(texture->GetTextureHandle()->GetDesc().extent.width, 2u);
    EXPECT_EQ(texture->GetTextureHandle()->GetDesc().extent.height, 2u);
    EXPECT_TRUE(NLS::Render::TextureLoader::Destroy(texture));
}

TEST(TextureResourceLifecycleTests, WrapExternalTexture2DSkipsFallbackTextureCreation)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    NLS::Render::RHITextureDesc desc{};
    desc.extent.width = 4u;
    desc.extent.height = 4u;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    auto externalTexture = std::make_shared<TestTexture>(desc);

    auto texture = NLS::Render::Texture2D::WrapExternal(externalTexture, 4u, 4u);

    ASSERT_NE(texture, nullptr);
    EXPECT_EQ(texture->GetTextureHandle(), externalTexture);
    EXPECT_EQ(explicitDevice->textureCreateCalls, 0u)
        << "Wrapping renderer-thread thumbnail textures must not create a UI-thread fallback RHI texture first.";
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
}

TEST(TextureResourceLifecycleTests, TextureLoaderCreateParsesNativeTextureArtifactOnce)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_texture_loader_single_parse_" + NLS::Guid::New().ToString());

    NLS::Render::TextureArtifactData artifact;
    artifact.width = 2u;
    artifact.height = 2u;
    artifact.format = NLS::Render::TextureFormat::RGBA8;
    artifact.mips.push_back({
        0u,
        2u,
        2u,
        8u,
        16u,
        std::vector<uint8_t>(16u, 255u)
    });
    const auto bytes = NLS::Render::SerializeTextureArtifact(artifact);
    const auto texturePath = root /
        "Library" /
        "Artifacts" /
        NLS::Core::BuildArtifactStorageRelativePath(
            NLS::Core::BuildArtifactStorageFileName(bytes.data(), bytes.size()));
    WriteBytes(texturePath, bytes);

    NLS::Core::ClearArtifactLoadTelemetry();
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    auto* texture = NLS::Render::TextureLoader::Create(
        texturePath.string(),
        NLS::Render::ETextureFilteringMode::NEAREST,
        NLS::Render::ETextureFilteringMode::NEAREST,
        false);
    const auto records = NLS::Core::SnapshotArtifactLoadTelemetry();

    ASSERT_NE(texture, nullptr);
    EXPECT_EQ(
        CountTelemetryStage(records, NLS::Core::ArtifactLoadTelemetryStage::NativeContainerParseHash),
        1u)
        << "NLS::Render::TextureLoader::Create must not parse/hash the native container once to detect it and again to load it.";
    EXPECT_EQ(
        CountTelemetryStage(records, NLS::Core::ArtifactLoadTelemetryStage::SerializedFileLowCopyView),
        1u);
    EXPECT_TRUE(NLS::Render::TextureLoader::Destroy(texture));

    NLS::Core::ClearArtifactLoadTelemetry();
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
    std::filesystem::remove_all(root);
}

TEST(TextureResourceLifecycleTests, TextureLoaderCreateSkipsArtifactProbeForNonArtifactPath)
{
    NLS::Core::ClearArtifactLoadTelemetry();

    auto* texture = NLS::Render::TextureLoader::Create(
        "Assets/Textures/Missing.png",
        NLS::Render::ETextureFilteringMode::NEAREST,
        NLS::Render::ETextureFilteringMode::NEAREST,
        false);

    EXPECT_EQ(texture, nullptr);
    const auto records = NLS::Core::SnapshotArtifactLoadTelemetry();
    EXPECT_EQ(
        CountTelemetryStage(records, NLS::Core::ArtifactLoadTelemetryStage::SerializedFileFileRead),
        0u)
        << "Ordinary source image paths must not pay native texture artifact load/probe cost.";
    EXPECT_EQ(
        CountTelemetryStage(records, NLS::Core::ArtifactLoadTelemetryStage::NativeContainerParseHash),
        0u);

    NLS::Core::ClearArtifactLoadTelemetry();
}

namespace
{
struct TextureMipFile
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("nullus_texture_mips_" + NLS::Guid::New().ToString());
    const std::filesystem::path path = root / "texture";
    NLS::Render::TextureArtifactData texture;

    TextureMipFile()
    {
        texture.width = 8;
        texture.height = 4;
        texture.format = NLS::Render::TextureFormat::RGBA8;
        texture.colorSpace = NLS::Render::TextureArtifactColorSpace::Srgb;
        texture.buildIdentity = "material-color";
        texture.mips.push_back({0, 8, 4, 32, 128, std::vector<uint8_t>(128, 11)});
        texture.mips.push_back({1, 4, 2, 16, 32, std::vector<uint8_t>(32, 73)});
        texture.mips.push_back({2, 2, 1, 8, 8, std::vector<uint8_t>(8, 115)});
    }

    ~TextureMipFile()
    {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
};
} // namespace

TEST(TextureResourceLifecycleTests, FileIconFitsTheShortAxisAndClearsItsOwnBottomRow)
{
    using namespace NLS::Render;
    TextureMipFile file;
    const auto icon = BuildTextureFileIcon(file.texture, false, false, TextureFormat::RGBA8);
    ASSERT_TRUE(icon);
    const auto alpha = [&](size_t y)
    {
        return icon->pixels[(y * 16 + 5) * 4 + 3];
    };
    EXPECT_EQ(alpha(3), 0);
    EXPECT_EQ(alpha(4), 255);
    EXPECT_EQ(alpha(10), 255);
    EXPECT_EQ(alpha(11), 0);
    EXPECT_EQ(icon->pixels[11 * 16 * 4], 11);
    EXPECT_EQ(icon->pixels[12 * 16 * 4], 0);
}

TEST(TextureResourceLifecycleTests, FileIconReconstructsBc5NormalZAndKeepsTheSpacingRowUnprocessed)
{
    using namespace NLS::Render;
    TextureArtifactData texture;
    texture.width = texture.height = 16;
    texture.mips.push_back({0, 16, 16, 64, 1024, std::vector<uint8_t>(1024, 38)});
    auto& pixels = texture.mips.front().pixels;
    pixels[0] = 0;
    pixels[1] = 17;
    pixels[4] = 17;
    pixels[5] = 68;
    const auto icon = BuildTextureFileIcon(texture, false, true, TextureFormat::BC5);
    ASSERT_TRUE(icon);
    EXPECT_EQ(icon->pixels[2], 255);
    EXPECT_EQ(icon->pixels[3], 255);
    EXPECT_EQ(icon->pixels[6], 149);
    EXPECT_EQ(icon->pixels[7], 255);
    EXPECT_EQ(icon->pixels[15 * 64 + 2], 38);
    EXPECT_EQ(icon->pixels[15 * 64 + 3], 0);
}

TEST(TextureResourceLifecycleTests, FileIconFiltersOddExtentsWithoutLosingTheLastRowOrColumn)
{
    using namespace NLS::Render;
    TextureArtifactData source;
    source.width = source.height = 33;
    std::vector<uint8_t> pixels(33 * 33 * 4, 255);
    for (uint32_t y = 0; y < 33; ++y)
    {
        for (uint32_t x = 0; x < 33; ++x)
        {
            const auto i = (33 * y + x) * 4;
            pixels[i] = static_cast<uint8_t>(x * 7);
            pixels[i + 1] = static_cast<uint8_t>(y * 7);
        }
    }
    source.mips.push_back({0, 33, 33, 132, 4356, std::move(pixels)});
    source.mips.push_back({1, 16, 16, 64, 1024, std::vector<uint8_t>(1024, 100)});
    source.mips.push_back({2, 8, 8, 32, 256, std::vector<uint8_t>(256, 200)});
    const auto icon = BuildTextureFileIcon(source, false, false, TextureFormat::RGBA8, TextureFileIconMipSource::FilterFromBase);
    ASSERT_TRUE(icon);
    EXPECT_EQ(icon->pixels[0], 11);
    EXPECT_EQ(icon->pixels[1], 11);
    EXPECT_EQ(icon->pixels[15 * 4], 212);
    EXPECT_EQ(icon->pixels[15 * 64 + 1], 213);
    EXPECT_EQ(icon->pixels[15 * 64 + 3], 0);
    EXPECT_EQ(source.mips.back().pixels.front(), 200);
    source.mips.front().pixels.pop_back();
    EXPECT_FALSE(BuildTextureFileIcon(source, false, false, TextureFormat::RGBA8, TextureFileIconMipSource::FilterFromBase));
}

TEST(TextureResourceLifecycleTests, FileIconRoundsOnlyAfterTheSelectedLinearMip)
{
    using namespace NLS::Render;
    TextureArtifactData source;
    source.width = source.height = 64;
    source.colorSpace = TextureArtifactColorSpace::Srgb;
    std::vector<uint8_t> pixels(64 * 64 * 4, 255);
    for (size_t i = 0; i < pixels.size(); i += 4)
    {
        const auto x = i / 4;
        pixels[i] = x % 2 ? 255 : 0;
        pixels[i + 3] = x % 4 ? 1 : 2;
    }
    source.mips.push_back({0, 64, 64, 256, 16384, std::move(pixels)});
    source.mips.push_back({1, 32, 32, 128, 4096, std::vector<uint8_t>(4096, 128)});
    source.mips.push_back({2, 16, 16, 64, 1024, std::vector<uint8_t>(1024, 128)});
    const auto icon = BuildTextureFileIcon(source, true, false, TextureFormat::RGBA8, TextureFileIconMipSource::FilterFromBase);
    ASSERT_TRUE(icon);
    EXPECT_EQ(icon->pixels[0], 188);
    EXPECT_EQ(icon->pixels[3], 1);
    source.colorSpace = TextureArtifactColorSpace::Linear;
    const auto linear = BuildTextureFileIcon(source, true, false, TextureFormat::RGBA8, TextureFileIconMipSource::FilterFromBase);
    ASSERT_TRUE(linear);
    EXPECT_EQ(linear->pixels[0], 128);
    EXPECT_EQ(linear->pixels[3], 1);
}

TEST(TextureResourceLifecycleTests, FileIconSelectsTheImportedMipBeforeBilinearSampling)
{
    using namespace NLS::Render;
    TextureArtifactData texture;
    texture.width = 32;
    texture.height = 32;
    texture.mips.push_back({0, 32, 32, 128, 4096, std::vector<uint8_t>(4096, 10)});
    texture.mips.push_back({1, 16, 16, 64, 1024, std::vector<uint8_t>(1024, 83)});
    texture.mips.push_back({2, 8, 8, 32, 256, std::vector<uint8_t>(256, 170)});
    const auto icon = BuildTextureFileIcon(texture, true, false, TextureFormat::RGBA8);
    ASSERT_TRUE(icon);
    EXPECT_EQ(icon->pixels[3], 83);
    EXPECT_EQ(icon->pixels[16 * 15 * 4 + 3], 0);
    EXPECT_EQ(icon->pixels[16 * 15 * 4], 83);
    const auto split = BuildTextureFileIcon(texture, false, false, TextureFormat::BC5);
    ASSERT_TRUE(split);
    EXPECT_EQ(split->pixels[0], 83);
    EXPECT_EQ(split->pixels[1], 83);
    EXPECT_EQ(split->pixels[2], 0);
    EXPECT_EQ(split->pixels[3], 255);
}

TEST(TextureResourceLifecycleTests, TextureMipRangeChecksSelectedBytesIndependentlyOfSiblings)
{
    using namespace NLS::Render;
    TextureMipFile file;
    auto bytes = SerializeTextureArtifact(file.texture);
    ASSERT_FALSE(bytes.empty());
    bytes.back() ^= 1;
    WriteBytes(file.path, bytes);
    const auto mip = LoadTextureArtifactForSize(file.path, 3, TextureMipSelection::Cover);
    ASSERT_TRUE(mip);
    EXPECT_EQ(mip->width, 4u);
    EXPECT_EQ(mip->height, 2u);
    EXPECT_EQ(mip->buildIdentity, file.texture.buildIdentity);
    EXPECT_EQ(mip->colorSpace, file.texture.colorSpace);
    ASSERT_EQ(mip->mips.size(), 1u);
    EXPECT_EQ(mip->mips.front().level, 0u);
    EXPECT_EQ(mip->mips.front().pixels, file.texture.mips[1].pixels);
    ASSERT_EQ(mip->subresources.size(), 1u);
    EXPECT_EQ(mip->subresources.front().dataSize, 32u);
    EXPECT_FALSE(LoadTextureArtifactForSize(file.path, 3, TextureMipSelection::Fit));
    EXPECT_FALSE(LoadTextureArtifact(file.path));
}

TEST(TextureResourceLifecycleTests, PreviewMipChainRebasesOnlyTheSelectedLevels)
{
    using namespace NLS::Render;
    TextureMipFile file;
    auto bytes = SerializeTextureArtifact(file.texture);
    const auto header = NLS::Core::ReadSerializedFileHeader(bytes, bytes.size());
    ASSERT_TRUE(header);
    const auto container = NLS::Core::ReadSerializedFile(bytes, NLS::Core::ArtifactType::Texture, 4);
    ASSERT_TRUE(container);
    const auto* base = container->metadata.FindObject(-1);
    ASSERT_NE(base, nullptr);
    bytes.at(header->payloadOffset + base->byteStart) ^= 1;
    WriteBytes(file.path, bytes);

    const auto chain = LoadTextureArtifactForSize(file.path, 5, TextureMipSelection::FitMipChain);
    ASSERT_TRUE(chain);
    EXPECT_EQ(chain->width, 4u);
    EXPECT_EQ(chain->height, 2u);
    ASSERT_EQ(chain->mips.size(), 2u);
    ASSERT_EQ(chain->subresources.size(), 2u);
    for (size_t i = 0; i < chain->mips.size(); ++i)
    {
        EXPECT_EQ(chain->mips[i].level, i);
        EXPECT_EQ(chain->mips[i].pixels, file.texture.mips[i + 1].pixels);
        EXPECT_EQ(chain->subresources[i].level, i);
        EXPECT_EQ(chain->subresources[i].dataOffset, i == 0 ? 0u : 32u);
    }
    EXPECT_FALSE(LoadTextureArtifactForSize(file.path, 8, TextureMipSelection::FitMipChain));
}

TEST(TextureResourceLifecycleTests, SmallPreviewTextureUploadsAllImportedLevelsWithoutResizing)
{
    using namespace NLS::Render;
    TextureMipFile file;
    WriteBytes(file.path, SerializeTextureArtifact(file.texture));
    auto chain = LoadTextureArtifactForSize(file.path, 512u, TextureMipSelection::FitMipChain);
    ASSERT_TRUE(chain);
    const auto upload = BuildRuntimeTextureUploadRequest("preview", *chain, RHIDeviceCapabilities{});
    ASSERT_TRUE(upload);
    EXPECT_EQ(upload->desc.extent.width, 8u);
    EXPECT_EQ(upload->desc.extent.height, 4u);
    EXPECT_EQ(upload->desc.mipLevels, 3u);
    EXPECT_EQ(upload->desc.colorSpace, TextureColorSpace::SRGB);
    ASSERT_EQ(upload->mips.size(), 3u);
    EXPECT_EQ(upload->mips.front().pixels, file.texture.mips.front().pixels);
    EXPECT_EQ(upload->mips.back().pixels, file.texture.mips.back().pixels);
    EXPECT_EQ(upload->ByteSize(), 168u);
}

TEST(TextureResourceLifecycleTests, PreviewMipChainRejectsCorruptSmallerLevels)
{
    using namespace NLS::Render;
    TextureMipFile file;
    auto bytes = SerializeTextureArtifact(file.texture);
    ASSERT_FALSE(bytes.empty());
    bytes.back() ^= 1;
    WriteBytes(file.path, bytes);
    EXPECT_TRUE(LoadTextureArtifactForSize(file.path, 4, TextureMipSelection::Fit));
    EXPECT_FALSE(LoadTextureArtifactForSize(file.path, 4, TextureMipSelection::FitMipChain));
}

TEST(TextureResourceLifecycleTests, TextureMipRangeValidatesDirectoryAndObjectExtents)
{
    using namespace NLS::Render;
    TextureMipFile file;
    auto bytes = SerializeTextureArtifact(file.texture);
    auto container = NLS::Core::ReadSerializedFile(bytes, NLS::Core::ArtifactType::Texture, 4);
    ASSERT_TRUE(container);
    const auto header = NLS::Core::ReadSerializedFileHeader(bytes, bytes.size());
    ASSERT_TRUE(header);
    bytes[header->payloadOffset + 63] ^= 1;
    WriteBytes(file.path, bytes);
    EXPECT_FALSE(LoadTextureArtifactForSize(file.path, 4, TextureMipSelection::Cover));

    auto& objects = container->metadata.objects;
    ASSERT_EQ(objects.size(), 4u);
    std::swap(objects[0].localIdentifierInFile, objects[1].localIdentifierInFile);
    const auto mismatched = NLS::Core::WriteSerializedFile(container->metadata, container->payload);
    ASSERT_FALSE(mismatched.empty());
    WriteBytes(file.path, mismatched);
    EXPECT_FALSE(LoadTextureArtifactForSize(file.path, 4, TextureMipSelection::Cover));
}

TEST(TextureResourceLifecycleTests, TextureMipRangeRetainsBlockPitchForSmallBcLevels)
{
    using namespace NLS::Render;
    TextureMipFile file;
    file.texture.format = TextureFormat::BC7;
    for (auto& mip : file.texture.mips)
    {
        mip.rowPitch = mip.width == 8u ? 32u : 16u;
        mip.slicePitch = mip.rowPitch;
        mip.pixels.resize(mip.slicePitch);
    }
    WriteBytes(file.path, SerializeTextureArtifact(file.texture));
    const auto mip = LoadTextureArtifactForSize(file.path, 3, TextureMipSelection::Fit);
    ASSERT_TRUE(mip);
    EXPECT_EQ(mip->format, TextureFormat::BC7);
    EXPECT_EQ(mip->width, 2u);
    EXPECT_EQ(mip->height, 1u);
    ASSERT_EQ(mip->mips.size(), 1u);
    EXPECT_EQ(mip->mips.front().rowPitch, 16u);
    EXPECT_EQ(mip->mips.front().pixels, file.texture.mips[2].pixels);
    const std::atomic_bool cancelled{true};
    EXPECT_FALSE(LoadTextureArtifactForSize(file.path, 3, TextureMipSelection::Fit, &cancelled));
}

TEST(TextureResourceLifecycleTests, SingleObjectTextureVerifiesEntirePayloadBeforeSelectingMip)
{
    using namespace NLS::Render;
    TextureMipFile file;
    NLS::Core::SerializedFileMetadata metadata;
    metadata.artifactType = NLS::Core::ArtifactType::Texture;
    metadata.schemaName = "texture";
    metadata.schemaVersion = 4u;
    auto bytes = NLS::Core::WriteSerializedFile(metadata, SerializeTextureArtifactPayload(file.texture));
    ASSERT_FALSE(bytes.empty());
    WriteBytes(file.path, bytes);
    const auto mip = LoadTextureArtifactForSize(file.path, 4, TextureMipSelection::Fit);
    ASSERT_TRUE(mip);
    ASSERT_EQ(mip->mips.size(), 1u);
    EXPECT_EQ(mip->mips.front().PixelSize(), 32u);
    EXPECT_EQ(mip->mips.front().PixelData()[0], 73u);
    const auto chain = LoadTextureArtifactForSize(file.path, 4, TextureMipSelection::FitMipChain);
    ASSERT_TRUE(chain);
    ASSERT_EQ(chain->mips.size(), 2u);
    EXPECT_EQ(chain->mips[1].PixelData()[0], 115u);
    bytes.back() ^= 1;
    WriteBytes(file.path, bytes);
    EXPECT_FALSE(LoadTextureArtifactForSize(file.path, 4, TextureMipSelection::Fit));
}

TEST(TextureResourceLifecycleTests, LoadTextureArtifactUsesBackedPixelViews)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_texture_loader_pixel_views_" + NLS::Guid::New().ToString());
    const auto texturePath = root / "texture-artifact";

    NLS::Render::TextureArtifactData artifact;
    artifact.width = 2u;
    artifact.height = 2u;
    artifact.format = NLS::Render::TextureFormat::RGBA8;
    artifact.mips.push_back({
        0u,
        2u,
        2u,
        8u,
        16u,
        std::vector<uint8_t>(16u, 255u)
    });

    const auto bytes = NLS::Render::SerializeTextureArtifact(artifact);
    WriteBytes(texturePath, bytes);

    const auto loaded = NLS::Render::LoadTextureArtifact(texturePath);
    ASSERT_TRUE(loaded.has_value());
    ASSERT_NE(loaded->backingBytes, nullptr);
    ASSERT_EQ(loaded->mips.size(), 1u);
    EXPECT_TRUE(loaded->mips[0].pixels.empty());
    ASSERT_TRUE(loaded->mips[0].HasPixels());
    EXPECT_EQ(loaded->mips[0].PixelSize(), 16u);
    const auto* backingBegin = loaded->backingBytes->data();
    const auto* backingEnd = backingBegin + loaded->backingBytes->size();
    EXPECT_GE(loaded->mips[0].PixelData(), backingBegin);
    EXPECT_LT(loaded->mips[0].PixelData(), backingEnd);

    const auto decoded = NLS::Render::DeserializeTextureArtifact(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->backingBytes, nullptr);
    ASSERT_EQ(decoded->mips.size(), 1u);
    EXPECT_FALSE(decoded->mips[0].pixels.empty());
    EXPECT_TRUE(decoded->mips[0].pixelView.empty());

    std::filesystem::remove_all(root);
}

TEST(TextureResourceLifecycleTests, LoadTextureArtifactRecordsReadAndDeserializeTelemetry)
{
    const auto root = std::filesystem::temp_directory_path() /
        ("nullus_texture_loader_telemetry_" + NLS::Guid::New().ToString());
    const auto texturePath = root / "texture-artifact";

    NLS::Render::TextureArtifactData artifact;
    artifact.width = 2u;
    artifact.height = 2u;
    artifact.format = NLS::Render::TextureFormat::RGBA8;
    artifact.mips.push_back({
        0u,
        2u,
        2u,
        8u,
        16u,
        std::vector<uint8_t>(16u, 255u)
    });

    const auto bytes = NLS::Render::SerializeTextureArtifact(artifact);
    WriteBytes(texturePath, bytes);

    NLS::Core::ClearArtifactLoadTelemetry();
    const auto loaded = NLS::Render::LoadTextureArtifact(texturePath);
    const auto records = NLS::Core::SnapshotArtifactLoadTelemetry();

    ASSERT_TRUE(loaded.has_value());
    auto findStage = [&records](const NLS::Core::ArtifactLoadTelemetryStage stage)
        -> const NLS::Core::ArtifactLoadTelemetryRecord*
    {
        const auto found = std::find_if(
            records.begin(),
            records.end(),
            [stage](const auto& record)
            {
                return record.stage == stage;
            });
        return found == records.end() ? nullptr : &*found;
    };

    const auto* fileRead = findStage(NLS::Core::ArtifactLoadTelemetryStage::SerializedFileFileRead);
    ASSERT_NE(fileRead, nullptr);
    EXPECT_EQ(fileRead->byteCount, bytes.size());
    EXPECT_GT(fileRead->elapsed.count(), 0);

    const auto* cpuDeserialize = findStage(NLS::Core::ArtifactLoadTelemetryStage::CpuDeserialize);
    ASSERT_NE(cpuDeserialize, nullptr);
    // FileRead counts the complete native container; CpuDeserialize counts only
    // the contained texture payload passed to the texture decoder.
    EXPECT_GT(cpuDeserialize->byteCount, 0u);
    EXPECT_LT(cpuDeserialize->byteCount, fileRead->byteCount);
    EXPECT_GT(cpuDeserialize->elapsed.count(), 0);

    NLS::Core::ClearArtifactLoadTelemetry();
    std::filesystem::remove_all(root);
}

TEST(TextureResourceLifecycleTests, TextureLoaderCreateFromArtifactRecordsRuntimeAndGpuTelemetry)
{
    NLS::Core::ClearArtifactLoadTelemetry();
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    NLS::Render::TextureArtifactData artifact;
    artifact.width = 2u;
    artifact.height = 2u;
    artifact.format = NLS::Render::TextureFormat::RGBA8;
    artifact.mips.push_back({
        0u,
        2u,
        2u,
        8u,
        16u,
        std::vector<uint8_t>(16u, 255u)
    });

    auto* texture = NLS::Render::TextureLoader::CreateFromArtifact(
        artifact,
        NLS::Render::ETextureFilteringMode::NEAREST,
        NLS::Render::ETextureFilteringMode::NEAREST,
        false);
    const auto records = NLS::Core::SnapshotArtifactLoadTelemetry();

    ASSERT_NE(texture, nullptr);
    auto findStage = [&records](const NLS::Core::ArtifactLoadTelemetryStage stage)
        -> const NLS::Core::ArtifactLoadTelemetryRecord*
    {
        const auto found = std::find_if(
            records.begin(),
            records.end(),
            [stage](const auto& record)
            {
                return record.stage == stage;
            });
        return found == records.end() ? nullptr : &*found;
    };

    const auto* runtimeCreation = findStage(NLS::Core::ArtifactLoadTelemetryStage::RuntimeResourceCreation);
    ASSERT_NE(runtimeCreation, nullptr);
    EXPECT_EQ(runtimeCreation->byteCount, 16u);
    EXPECT_GT(runtimeCreation->elapsed.count(), 0);

    const auto* gpuUpload = findStage(NLS::Core::ArtifactLoadTelemetryStage::GpuUpload);
    ASSERT_NE(gpuUpload, nullptr);
    EXPECT_EQ(gpuUpload->byteCount, 16u);
    EXPECT_GT(gpuUpload->elapsed.count(), 0);

    EXPECT_TRUE(NLS::Render::TextureLoader::Destroy(texture));
    NLS::Core::ClearArtifactLoadTelemetry();
    NLS::Core::ServiceLocator::Remove<NLS::Render::Driver>();
}

TEST(TextureResourceLifecycleTests, MiniThumbnailReusesPinnedObjectAtNativeSizeWithoutLoadingOrQueuing)
{
    using namespace NLS::Editor;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    NLS::Render::Driver driver(settings);
    NLS::Tests::ScopedServiceOverride driverScope(driver);
    auto device = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, device);
    NLS::Core::TextureManager manager;
    NLS::Tests::ScopedServiceOverride managerScope(manager);
    AssetThumbnailService service;
    AssetThumbnailRequest request;
    request.kind = AssetThumbnailKind::Texture;
    request.sourceAssetPath = "Assets/Thumbnail.png";
    request.requestedSize = 16u;
    const auto missing = service.GetMiniThumbnail(request);
    EXPECT_EQ(missing.status, AssetThumbnailServiceStatus::Fallback);
    EXPECT_EQ(manager.GetResourceCount(), 0u);
    EXPECT_EQ(device->textureCreateCalls, 0u);

    NLS::Render::RHITextureDesc desc{};
    desc.extent.width = 301u;
    desc.extent.height = 159u;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    desc.arrayLayers = 1u;
    auto texture = std::make_shared<TestTexture>(desc);
    auto object = NLS::Render::Texture2D::WrapExternal(texture, 301u, 159u);
    ASSERT_TRUE(object);
    auto* registered = manager.RegisterResource(request.sourceAssetPath, object.release());
    ASSERT_TRUE(registered);
    const auto view = registered->GetOrCreateExplicitTextureView("Resident");
    ASSERT_TRUE(view);
    auto mini = service.GetMiniThumbnail(request);
    ASSERT_TRUE(mini.gpuTexture.IsValid());
    EXPECT_EQ(mini.gpuTexture.texture, texture);
    EXPECT_EQ(mini.gpuTexture.textureView, view);
    EXPECT_EQ(mini.gpuTexture.width, 301u);
    EXPECT_EQ(mini.gpuTexture.height, 159u);
    EXPECT_EQ(mini.previewQuality, ThumbnailPreviewQuality::ResidentArtifact);
    EXPECT_FALSE(mini.cacheEntry);
    EXPECT_FALSE(service.IsLoadingAssetPreview(request));
    EXPECT_FALSE(service.HasInFlightRequest());
    EXPECT_EQ(device->textureCreateCalls, 0u);

    auto child = request;
    child.artifactType = NLS::Core::ArtifactType::Sprite;
    child.subAssetKey = "sprite:one";
    EXPECT_EQ(service.GetMiniThumbnail(child).status, AssetThumbnailServiceStatus::Fallback);
    request.packArtifactPath = "Library/Artifacts/updated";
    EXPECT_EQ(service.GetMiniThumbnail(request).status, AssetThumbnailServiceStatus::Fallback);
    request.packArtifactPath.clear();
    std::weak_ptr<void> lifetime = mini.gpuTexture.renderTargetLease;
    manager.UnloadResource(request.sourceAssetPath);
    EXPECT_EQ(service.GetMiniThumbnail(request).status, AssetThumbnailServiceStatus::Fallback);
    EXPECT_FALSE(lifetime.expired());
    EXPECT_EQ(mini.gpuTexture.textureView->GetTexture(), texture);
    mini = {};
    EXPECT_TRUE(lifetime.expired());
}

TEST(TextureResourceLifecycleTests, DefaultTextureViewCoversUploadedMipChain)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    NLS::Render::Texture texture;
    NLS::Render::RHITextureDesc desc{};
    desc.extent.width = 8u;
    desc.extent.height = 8u;
    desc.dimension = NLS::Render::TextureDimension::Texture2D;
    desc.format = NLS::Render::TextureFormat::RGBA8;
    desc.mipLevels = 4u;
    desc.arrayLayers = 1u;
    texture.SetRHITexture(std::make_shared<TestTexture>(desc));

    const auto view = texture.GetOrCreateExplicitTextureView("MipChainView");
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->GetDesc().subresourceRange.mipLevelCount, 4u);
    EXPECT_EQ(view->GetDesc().subresourceRange.arrayLayerCount, 1u);
}

TEST(TextureResourceLifecycleTests, RuntimeUploadPreservesBlockRowsAndSmallMipsAfterTheSourceExpires)
{
    using namespace NLS::Render;
    RHIDeviceCapabilities capabilities;
    auto support = capabilities.GetTextureFormatCapability(TextureFormat::BC7);
    support.sampled = true;
    support.upload = true;
    support.supportsSrgbView = true;
    capabilities.SetTextureFormatCapability(TextureFormat::BC7, support);
    TextureArtifactData artifact;
    artifact.width = 7u;
    artifact.height = 5u;
    artifact.format = TextureFormat::BC7;
    artifact.colorSpace = TextureArtifactColorSpace::Srgb;
    artifact.mips.push_back({0u, 7u, 5u, 32u, 64u, std::vector<uint8_t>(64u, 7u)});
    artifact.mips.push_back({1u, 3u, 2u, 16u, 16u, std::vector<uint8_t>(16u, 8u)});
    auto& tail = artifact.mips.emplace_back();
    tail.level = 2u;
    tail.width = tail.height = 1u;
    tail.rowPitch = tail.slicePitch = 16u;
    std::vector<uint8_t> source(16u, 9u);
    tail.pixelView = source;

    auto request = BuildRuntimeTextureUploadRequest("odd-bc7", artifact, capabilities);
    ASSERT_TRUE(request.has_value());
    source.assign(source.size(), 0u);
    artifact = {};
    ASSERT_EQ(request->mips.size(), 3u);
    EXPECT_EQ(request->desc.colorSpace, TextureColorSpace::SRGB);
    EXPECT_EQ(request->desc.format, TextureFormat::BC7);
    EXPECT_EQ(request->ByteSize(), 96u);
    EXPECT_EQ(request->mips[0].rowPitch, 32u);
    EXPECT_EQ(request->mips[0].slicePitch, 64u);
    EXPECT_EQ(request->mips[0].pixels, std::vector<uint8_t>(64u, 7u));
    EXPECT_EQ(request->mips[1].pixels, std::vector<uint8_t>(16u, 8u));
    EXPECT_EQ(request->mips[2].pixels, std::vector<uint8_t>(16u, 9u));
}

TEST(TextureResourceLifecycleTests, RuntimeUploadTakesPreparedMipBuffersAfterMappingIsReleased)
{
    using namespace NLS::Render;
    TextureArtifactData artifact;
    artifact.width = artifact.height = 2u;
    artifact.format = TextureFormat::RGBA8;
    auto mapping = std::make_shared<std::vector<uint8_t>>(16u, 37u);
    std::weak_ptr<std::vector<uint8_t>> source = mapping;
    artifact.backingStorage = mapping;
    artifact.mips.push_back({0u, 2u, 2u, 8u, 16u, {}, *mapping});
    artifact.mips.push_back({1u, 1u, 1u, 4u, 4u, {1u, 2u, 3u, 4u}});
    mapping.reset();
    const auto* tail = artifact.mips.back().pixels.data();
    ASSERT_TRUE(PrepareTextureUploadPixels(artifact, nullptr));
    EXPECT_TRUE(source.expired());
    EXPECT_TRUE(artifact.mips.front().pixelView.empty());
    const auto* prepared = artifact.mips.front().pixels.data();
    auto upload = BuildRuntimeTextureUploadRequest("prepared", artifact, RHIDeviceCapabilities{});
    ASSERT_TRUE(upload.has_value());
    artifact = {};
    ASSERT_EQ(upload->mips.size(), 2u);
    EXPECT_EQ(upload->mips.front().pixels.data(), prepared);
    EXPECT_EQ(upload->mips.back().pixels.data(), tail);
    EXPECT_EQ(upload->mips.front().pixels, std::vector<uint8_t>(16u, 37u));
    EXPECT_EQ(upload->mips.back().pixels, (std::vector<uint8_t>{1u, 2u, 3u, 4u}));
}

TEST(TextureResourceLifecycleTests, CancelledTexturePreparationLeavesUnreadMappingAlive)
{
    using namespace NLS::Render;
    TextureArtifactData artifact;
    artifact.width = artifact.height = 1u;
    artifact.backingBytes = std::make_shared<std::vector<uint8_t>>(4u, 27u);
    artifact.mips.push_back({0u, 1u, 1u, 4u, 4u, {}, *artifact.backingBytes});
    const std::atomic_bool cancelled{true};
    EXPECT_FALSE(PrepareTextureUploadPixels(artifact, &cancelled));
    ASSERT_TRUE(artifact.backingBytes);
    EXPECT_EQ(artifact.mips.front().PixelData(), artifact.backingBytes->data());
    EXPECT_TRUE(artifact.mips.front().pixels.empty());
}

TEST(TextureResourceLifecycleTests, RuntimeUploadRejectsUnsupportedOrTruncatedChainsBeforeMovingPixels)
{
    using namespace NLS::Render;
    RHIDeviceCapabilities capabilities;
    TextureArtifactData artifact;
    artifact.width = artifact.height = 8u;
    artifact.format = TextureFormat::BC1;
    artifact.mips.push_back({0u, 8u, 8u, 16u, 32u, std::vector<uint8_t>(32u, 5u)});
    artifact.mips.push_back({1u, 4u, 4u, 8u, 8u, std::vector<uint8_t>(8u, 6u)});
    EXPECT_FALSE(BuildRuntimeTextureUploadRequest("unsupported", artifact, capabilities));
    auto support = capabilities.GetTextureFormatCapability(TextureFormat::BC1);
    support.sampled = true;
    support.upload = true;
    capabilities.SetTextureFormatCapability(TextureFormat::BC1, support);
    artifact.mips.back().pixels.pop_back();
    EXPECT_FALSE(BuildRuntimeTextureUploadRequest("truncated", artifact, capabilities));
    EXPECT_EQ(artifact.mips.front().pixels, std::vector<uint8_t>(32u, 5u));
    artifact.mips.back().pixels.push_back(6u);
    auto request = BuildRuntimeTextureUploadRequest("repaired", artifact, capabilities);
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->ByteSize(), 40u);
}

TEST(TextureResourceLifecycleTests, CompressedTextureArtifactFailsClosedWhenDeviceLacksFormatCapability)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    NLS::Render::TextureArtifactData artifact;
    artifact.width = 4u;
    artifact.height = 4u;
    artifact.format = NLS::Render::TextureFormat::BC1;
    artifact.mips.push_back({
        0u,
        4u,
        4u,
        NLS::Render::CalculateTextureRowPitch(NLS::Render::TextureFormat::BC1, 4u),
        NLS::Render::CalculateTextureSlicePitch(NLS::Render::TextureFormat::BC1, 4u, 4u, 1u),
        std::vector<uint8_t>(8u, 0u)
    });

    auto* texture = NLS::Render::TextureLoader::CreateFromArtifact(
        artifact,
        NLS::Render::ETextureFilteringMode::NEAREST,
        NLS::Render::ETextureFilteringMode::NEAREST,
        false);

    EXPECT_EQ(texture, nullptr);
}

TEST(TextureResourceLifecycleTests, FailedTextureCubeUploadReportsFailureAndKeepsFallbackTexture)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    std::vector<NLS::Image> images;
    images.reserve(NLS::Render::GetTextureLayerCount(NLS::Render::TextureDimension::TextureCube));
    std::vector<const NLS::Image*> imagePtrs;
    imagePtrs.reserve(NLS::Render::GetTextureLayerCount(NLS::Render::TextureDimension::TextureCube));
    for (uint32_t i = 0; i < NLS::Render::GetTextureLayerCount(NLS::Render::TextureDimension::TextureCube); ++i)
    {
        images.emplace_back(2, 2, 4);
        imagePtrs.push_back(&images.back());
    }

    NLS::Render::TextureCube cubeMap;
    const auto previousTexture = cubeMap.GetTextureHandle();
    ASSERT_NE(previousTexture, nullptr);

    explicitDevice->failTextureCreateCall = explicitDevice->textureCreateCalls + 1u;
    EXPECT_FALSE(cubeMap.SetTextureResource(imagePtrs));
    EXPECT_EQ(cubeMap.GetTextureHandle(), previousTexture);
    EXPECT_EQ(cubeMap.GetTextureHandle()->GetDesc().extent.width, 1u);
    EXPECT_EQ(cubeMap.GetTextureHandle()->GetDesc().extent.height, 1u);
}

TEST(TextureResourceLifecycleTests, CreateCubeMapReturnsNullWhenSourceImagesCannotLoad)
{
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    const std::vector<std::string> filePaths {
        "__missing_cubemap_px__.png",
        "__missing_cubemap_nx__.png",
        "__missing_cubemap_py__.png",
        "__missing_cubemap_ny__.png",
        "__missing_cubemap_pz__.png",
        "__missing_cubemap_nz__.png"
    };

    std::unique_ptr<NLS::Render::TextureCube> cubeMap(
        NLS::Render::TextureLoader::CreateCubeMap(filePaths));

    EXPECT_EQ(cubeMap, nullptr);
}

TEST(TextureResourceLifecycleTests, CreateCubeMapRejectsRuntimeSourceImages)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("nullus_cubemap_source_reject_" + NLS::Guid::New().ToString());
    std::filesystem::create_directories(root);

    std::vector<std::string> filePaths;
    filePaths.reserve(6u);
    for (const char* name : {"px.png", "nx.png", "py.png", "ny.png", "pz.png", "nz.png"})
    {
        const auto path = root / name;
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << "source image bytes";
        filePaths.push_back(path.string());
    }

    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;

    NLS::Render::Driver driver(settings);
    NLS::Core::ServiceLocator::Provide(driver);
    auto explicitDevice = std::make_shared<TestExplicitDevice>();
    SetTextureTestDevice(driver, explicitDevice);

    std::unique_ptr<NLS::Render::TextureCube> cubeMap(
        NLS::Render::TextureLoader::CreateCubeMap(filePaths));

    EXPECT_EQ(cubeMap, nullptr);

    std::filesystem::remove_all(root);
}
