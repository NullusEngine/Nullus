#include <gtest/gtest.h>

#if defined(_WIN32)
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

#include <Windows.h>

#include "Rendering/RHI/Backends/DX12/DX12Device.h"
#include "Rendering/Context/RhiCommandListExecutor.h"
#include "Rendering/RHI/Backends/DX12/DX12ExplicitDeviceFactory.h"
#include "Rendering/RHI/Backends/DX12/DX12ReadbackUtils.h"
#include "Rendering/RHI/Backends/DX12/DX12Resource.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIEnums.h"
#include "Rendering/RHI/Core/RHIResource.h"

namespace
{
    class ScopedReadbackSubmitLane final
    {
    public:
        ScopedReadbackSubmitLane()
        {
            auto& executor = NLS::Render::RhiCommandListExecutor::Get();
            executor.ResetForTesting();
            executor.Initialize(NLS::Render::RhiThreadMode::None, {});
        }
        ~ScopedReadbackSubmitLane()
        {
            auto& executor = NLS::Render::RhiCommandListExecutor::Get();
            executor.Shutdown();
            executor.ResetForTesting();
        }
    };
    class TestTexture final : public NLS::Render::RHITexture
    {
    public:
        explicit TestTexture(NLS::Render::ResourceState state)
            : m_state(state)
        {
        }

        std::string_view GetDebugName() const override { return "DX12ReadbackUtilsTestsTexture"; }
        const NLS::Render::RHITextureDesc& GetDesc() const override { return m_desc; }
        NLS::Render::ResourceState GetState() const override { return m_state; }

    private:
        NLS::Render::RHITextureDesc m_desc{};
        NLS::Render::ResourceState m_state = NLS::Render::ResourceState::Unknown;
    };
}

TEST(DX12ReadbackUtilsTests, AlignsSinglePixelReadbackRowsToDx12PitchRequirement)
{
    const auto layout = NLS::Render::BuildDX12ReadbackLayout(DXGI_FORMAT_R8G8B8A8_UNORM, 1u, 1u);

    EXPECT_EQ(layout.bytesPerPixel, 4u);
    EXPECT_EQ(layout.rowPitch, 256u);
    EXPECT_EQ(layout.readbackSize, 256u);
}

TEST(DX12ReadbackUtilsTests, PreservesAlreadyAlignedRowPitch)
{
    const auto layout = NLS::Render::BuildDX12ReadbackLayout(DXGI_FORMAT_R8G8B8A8_UNORM, 64u, 2u);

    EXPECT_EQ(layout.bytesPerPixel, 4u);
    EXPECT_EQ(layout.rowPitch, 256u);
    EXPECT_EQ(layout.readbackSize, 512u);
}

TEST(DX12ReadbackUtilsTests, UsesFormatByteSizeWhenComputingReadbackFootprint)
{
    const auto layout = NLS::Render::BuildDX12ReadbackLayout(DXGI_FORMAT_R16G16B16A16_FLOAT, 3u, 1u);

    EXPECT_EQ(layout.bytesPerPixel, 8u);
    EXPECT_EQ(layout.rowPitch, 256u);
    EXPECT_EQ(layout.readbackSize, 256u);
}

TEST(DX12ReadbackUtilsTests, PlansScratchReadbackResourceReuseUntilCapacityIsExceeded)
{
    const auto firstUse = NLS::Render::BuildDX12ReadbackScratchResourcePlan(0u, 512u);
    EXPECT_TRUE(firstUse.needsNewResource);
    EXPECT_EQ(firstUse.committedCapacity, 512u);

    const auto reuse = NLS::Render::BuildDX12ReadbackScratchResourcePlan(512u, 256u);
    EXPECT_FALSE(reuse.needsNewResource);
    EXPECT_EQ(reuse.committedCapacity, 512u);

    const auto grow = NLS::Render::BuildDX12ReadbackScratchResourcePlan(512u, 1024u);
    EXPECT_TRUE(grow.needsNewResource);
    EXPECT_EQ(grow.committedCapacity, 1024u);
}

TEST(DX12ReadbackUtilsTests, PreservesTrackedSourceStateAroundCopy)
{
    const auto states = NLS::Render::BuildDX12ReadbackBarrierStates(
        NLS::Render::ResourceState::RenderTarget);

    EXPECT_EQ(states.beforeCopy, NLS::Render::ResourceState::RenderTarget);
    EXPECT_EQ(states.afterCopy, NLS::Render::ResourceState::RenderTarget);
}

TEST(DX12ReadbackUtilsTests, UnknownSourceStateFallsBackToCommonEquivalent)
{
    const auto states = NLS::Render::BuildDX12ReadbackBarrierStates(
        NLS::Render::ResourceState::Unknown);

    EXPECT_EQ(states.beforeCopy, NLS::Render::ResourceState::Unknown);
    EXPECT_EQ(states.afterCopy, NLS::Render::ResourceState::Unknown);
}

TEST(DX12ReadbackUtilsTests, ValidatesSupportedRgbAndRgbaUnsignedByteRequests)
{
    const auto rgb = NLS::Render::ValidateDX12ReadbackRequest(
        DXGI_FORMAT_R8G8B8A8_UNORM,
        NLS::Render::EPixelDataFormat::RGB,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE);
    EXPECT_TRUE(rgb.supported);
    EXPECT_EQ(rgb.destinationBytesPerPixel, 3u);
    EXPECT_TRUE(rgb.reason.empty());

    const auto rgba = NLS::Render::ValidateDX12ReadbackRequest(
        DXGI_FORMAT_R8G8B8A8_UNORM,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE);
    EXPECT_TRUE(rgba.supported);
    EXPECT_EQ(rgba.destinationBytesPerPixel, 4u);
    EXPECT_TRUE(rgba.reason.empty());
}

TEST(DX12ReadbackUtilsTests, ReportsUnsupportedReadbackRequestReason)
{
    const auto unsupportedType = NLS::Render::ValidateDX12ReadbackRequest(
        DXGI_FORMAT_R8G8B8A8_UNORM,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::FLOAT);
    EXPECT_FALSE(unsupportedType.supported);
    EXPECT_NE(unsupportedType.reason.find("UNSIGNED_BYTE"), std::string::npos);

    const auto unsupportedSource = NLS::Render::ValidateDX12ReadbackRequest(
        DXGI_FORMAT_UNKNOWN,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE);
    EXPECT_FALSE(unsupportedSource.supported);
    EXPECT_NE(unsupportedSource.reason.find("source format"), std::string::npos);
}

TEST(DX12ReadbackUtilsTests, ValidateReadPixelsInputsReturnsStatusAndMessage)
{
    auto texture = std::make_shared<TestTexture>(NLS::Render::ResourceState::ShaderRead);
    std::array<uint8_t, 16> data{};

    const auto ok = NLS::Render::ValidateDX12ReadPixelsInputs(
        texture,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        data.data());
    EXPECT_TRUE(ok.Succeeded());

    const auto invalid = NLS::Render::ValidateDX12ReadPixelsInputs(
        nullptr,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        data.data());
    EXPECT_EQ(invalid.code, NLS::Render::DX12ReadbackStatusCode::InvalidArgument);
    EXPECT_NE(invalid.message.find("texture"), std::string::npos);
}

TEST(DX12ReadbackUtilsTests, DeviceRemovedReadbackFailureMessageIncludesReason)
{
    const auto expected = NLS::Render::DX12ReadbackStatusCode::DeviceLost;
    const auto result = NLS::Render::BuildDX12DeviceRemovedReadbackFailure(
        DXGI_ERROR_DEVICE_HUNG,
        "ReadPixels preflight");

    EXPECT_EQ(result.code, expected);
    EXPECT_NE(result.message.find("ReadPixels preflight"), std::string::npos);
    EXPECT_NE(result.message.find("device removed"), std::string::npos);
    EXPECT_NE(result.message.find(std::to_string(static_cast<long>(DXGI_ERROR_DEVICE_HUNG))), std::string::npos);
}

TEST(DX12ReadbackUtilsTests, PositiveNanosecondTimeoutsRoundUpToAtLeastOneMillisecond)
{
    EXPECT_EQ(NLS::Render::ConvertDX12WaitTimeoutNanosecondsToMilliseconds(1u), 1u);
    EXPECT_EQ(NLS::Render::ConvertDX12WaitTimeoutNanosecondsToMilliseconds(999999u), 1u);
    EXPECT_EQ(NLS::Render::ConvertDX12WaitTimeoutNanosecondsToMilliseconds(1000000u), 1u);
    EXPECT_EQ(NLS::Render::ConvertDX12WaitTimeoutNanosecondsToMilliseconds(1000001u), 2u);
}

TEST(DX12ReadbackUtilsTests, ZeroNanosecondTimeoutMeansInfiniteWait)
{
    EXPECT_EQ(
        NLS::Render::ConvertDX12WaitTimeoutNanosecondsToMilliseconds(0u),
        INFINITE);
}

TEST(DX12ReadbackUtilsTests, ReusesDeviceOwnedInitialUploadCommandObjectsAcrossSequentialTextures)
{
    ScopedReadbackSubmitLane submitLane;
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.IsValid())
    {
        GTEST_SKIP() << "DX12 device unavailable on this test machine";
    }

    const std::array<uint8_t, 4> sourcePixel{ 16u, 32u, 48u, 255u };
    NLS::Render::RHITextureDesc textureDesc{};
    textureDesc.extent = { 1u, 1u, 1u };
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    textureDesc.usage = NLS::Render::TextureUsageFlags::Sampled;
    textureDesc.debugName = "InitialUploadCommandReuseTexture";

    NLS::Render::RHITextureUploadDesc uploadDesc{};
    uploadDesc.data = sourcePixel.data();
    uploadDesc.dataSize = sourcePixel.size();
    uploadDesc.extent = textureDesc.extent;
    uploadDesc.debugName = "InitialUploadCommandReuseTextureUpload";

    NLS::Render::DX12InitialUploadCommandObjects commandObjects;
    auto firstTexture = NLS::Render::CreateNativeDX12Texture(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        &commandObjects,
        textureDesc,
        uploadDesc);
    ASSERT_NE(firstTexture, nullptr);
    ASSERT_NE(commandObjects.allocator, nullptr);
    ASSERT_NE(commandObjects.commandList, nullptr);
    ID3D12CommandAllocator* const firstAllocator = commandObjects.allocator.Get();
    ID3D12GraphicsCommandList* const firstCommandList = commandObjects.commandList.Get();

    auto secondTexture = NLS::Render::CreateNativeDX12Texture(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        &commandObjects,
        textureDesc,
        uploadDesc);
    ASSERT_NE(secondTexture, nullptr);
    EXPECT_EQ(commandObjects.allocator.Get(), firstAllocator);
    EXPECT_EQ(commandObjects.commandList.Get(), firstCommandList);
}

TEST(DX12ReadbackUtilsTests, PollingCompletedAsyncReadbackFinalizesAndAllowsNextReadback)
{
    ScopedReadbackSubmitLane submitLane;
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.IsValid())
    {
        GTEST_SKIP() << "DX12 device unavailable on this test machine";
    }

    const std::array<uint8_t, 4> sourcePixel{ 16u, 32u, 48u, 255u };
    NLS::Render::RHITextureDesc textureDesc{};
    textureDesc.extent = { 1u, 1u, 1u };
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    textureDesc.usage = NLS::Render::TextureUsageFlags::Sampled;
    textureDesc.debugName = "ReadbackPollingTexture";

    NLS::Render::RHITextureUploadDesc uploadDesc{};
    uploadDesc.data = sourcePixel.data();
    uploadDesc.dataSize = sourcePixel.size();
    uploadDesc.extent = textureDesc.extent;
    uploadDesc.debugName = "ReadbackPollingTextureUpload";

    auto texture = NLS::Render::CreateNativeDX12Texture(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        nullptr,
        textureDesc,
        uploadDesc);
    ASSERT_NE(texture, nullptr);

    NLS::Render::DX12ReadbackContext context;
    std::array<uint8_t, 4> firstReadback{};
    auto first = context.Begin(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        texture,
        0u,
        0u,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        firstReadback.data());
    ASSERT_TRUE(first.Succeeded()) << first.message;
    ASSERT_NE(first.completion, nullptr);

    NLS::Render::RHICompletionStatus status{};
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        status = first.completion->GetStatus();
        if (status.IsComplete())
            break;
        Sleep(1);
    }
    ASSERT_EQ(status.code, NLS::Render::RHICompletionStatusCode::Success) << status.message;
    EXPECT_EQ(firstReadback, sourcePixel);

    std::array<uint8_t, 4> secondReadback{};
    auto second = context.Begin(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        texture,
        0u,
        0u,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        secondReadback.data());
    EXPECT_TRUE(second.Succeeded()) << second.message;
}

TEST(DX12ReadbackUtilsTests, AllowsThreeConcurrentAsyncReadbacksBeforeApplyingBackpressure)
{
    ScopedReadbackSubmitLane submitLane;
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.IsValid())
    {
        GTEST_SKIP() << "DX12 device unavailable on this test machine";
    }

    const std::array<uint8_t, 4> sourcePixel{ 16u, 32u, 48u, 255u };
    NLS::Render::RHITextureDesc textureDesc{};
    textureDesc.extent = { 1u, 1u, 1u };
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    textureDesc.usage = NLS::Render::TextureUsageFlags::Sampled;
    textureDesc.debugName = "ConcurrentReadbackTexture";

    NLS::Render::RHITextureUploadDesc uploadDesc{};
    uploadDesc.data = sourcePixel.data();
    uploadDesc.dataSize = sourcePixel.size();
    uploadDesc.extent = textureDesc.extent;
    uploadDesc.debugName = "ConcurrentReadbackTextureUpload";

    auto texture = NLS::Render::CreateNativeDX12Texture(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        nullptr,
        textureDesc,
        uploadDesc);
    ASSERT_NE(texture, nullptr);

    NLS::Render::DX12ReadbackContext context;
    std::array<std::array<uint8_t, 4>, 3> pixels{};
    std::array<NLS::Render::DX12ReadbackResult, 3> readbacks{};
    for (size_t index = 0u; index < readbacks.size(); ++index)
    {
        readbacks[index] = context.Begin(
            resources.device.Get(),
            resources.graphicsQueue.Get(),
            texture,
            0u,
            0u,
            1u,
            1u,
            NLS::Render::EPixelDataFormat::RGBA,
            NLS::Render::EPixelDataType::UNSIGNED_BYTE,
            pixels[index].data());
        ASSERT_TRUE(readbacks[index].Succeeded()) << readbacks[index].message;
        ASSERT_NE(readbacks[index].completion, nullptr);
    }

    std::array<uint8_t, 4> fourthPixel{};
    const auto fourth = context.Begin(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        texture,
        0u,
        0u,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        fourthPixel.data());
    EXPECT_FALSE(fourth.Succeeded());
    EXPECT_NE(fourth.message.find("previous async readback"), std::string::npos);

    for (auto& readback : readbacks)
    {
        NLS::Render::RHICompletionStatus status{};
        for (int attempt = 0; attempt < 100; ++attempt)
        {
            status = readback.completion->GetStatus();
            if (status.IsComplete())
                break;
            Sleep(1);
        }
        ASSERT_EQ(status.code, NLS::Render::RHICompletionStatusCode::Success) << status.message;
    }
    for (const auto& pixel : pixels)
        EXPECT_EQ(pixel, sourcePixel);

    std::array<uint8_t, 4> reusablePixel{};
    const auto reusable = context.Begin(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        texture,
        0u,
        0u,
        1u,
        1u,
        NLS::Render::EPixelDataFormat::RGBA,
        NLS::Render::EPixelDataType::UNSIGNED_BYTE,
        reusablePixel.data());
    EXPECT_TRUE(reusable.Succeeded()) << reusable.message;
}

TEST(DX12ReadbackUtilsTests, DroppingAsyncReadbackCompletionKeepsResourcesUntilFenceRetires)
{
    ScopedReadbackSubmitLane submitLane;
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.IsValid())
    {
        GTEST_SKIP() << "DX12 device unavailable on this test machine";
    }

    const std::array<uint8_t, 4> sourcePixel{ 16u, 32u, 48u, 255u };
    NLS::Render::RHITextureDesc textureDesc{};
    textureDesc.extent = { 1u, 1u, 1u };
    textureDesc.format = NLS::Render::TextureFormat::RGBA8;
    textureDesc.usage = NLS::Render::TextureUsageFlags::Sampled;
    textureDesc.debugName = "ReadbackAbandonedTexture";

    NLS::Render::RHITextureUploadDesc uploadDesc{};
    uploadDesc.data = sourcePixel.data();
    uploadDesc.dataSize = sourcePixel.size();
    uploadDesc.extent = textureDesc.extent;
    uploadDesc.debugName = "ReadbackAbandonedTextureUpload";

    auto texture = NLS::Render::CreateNativeDX12Texture(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        nullptr,
        textureDesc,
        uploadDesc);
    ASSERT_NE(texture, nullptr);
    std::weak_ptr<NLS::Render::RHITexture> weakTexture = texture;

    std::array<uint8_t, 4> abandonedReadback{};
    {
        NLS::Render::DX12ReadbackContext context;
        auto first = context.Begin(
            resources.device.Get(),
            resources.graphicsQueue.Get(),
            texture,
            0u,
            0u,
            1u,
            1u,
            NLS::Render::EPixelDataFormat::RGBA,
            NLS::Render::EPixelDataType::UNSIGNED_BYTE,
            abandonedReadback.data());
        ASSERT_TRUE(first.Succeeded()) << first.message;
        ASSERT_NE(first.completion, nullptr);

        first.completion.reset();
        texture.reset();
        EXPECT_NE(weakTexture.lock(), nullptr);
    }
    EXPECT_NE(weakTexture.lock(), nullptr);

    auto secondTexture = NLS::Render::CreateNativeDX12Texture(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        nullptr,
        textureDesc,
        uploadDesc);
    ASSERT_NE(secondTexture, nullptr);

    std::array<uint8_t, 4> secondReadback{};
    NLS::Render::DX12ReadbackResult second;
    NLS::Render::DX12ReadbackContext secondContext;
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        second = secondContext.Begin(
            resources.device.Get(),
            resources.graphicsQueue.Get(),
            secondTexture,
            0u,
            0u,
            1u,
            1u,
            NLS::Render::EPixelDataFormat::RGBA,
            NLS::Render::EPixelDataType::UNSIGNED_BYTE,
            secondReadback.data());
        if (second.Succeeded())
            break;
        Sleep(1);
    }

    EXPECT_TRUE(second.Succeeded()) << second.message;
    EXPECT_EQ(weakTexture.lock(), nullptr);
}

TEST(DX12ReadbackUtilsTests, PollingCompletedAsyncBufferReadbackCopiesGpuBufferBytes)
{
    ScopedReadbackSubmitLane submitLane;
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.IsValid())
    {
        GTEST_SKIP() << "DX12 device unavailable on this test machine";
    }

    const std::array<uint32_t, 4u> sourceData{ 11u, 22u, 33u, 44u };
    NLS::Render::RHIBufferDesc bufferDesc;
    bufferDesc.size = sizeof(sourceData);
    bufferDesc.usage = NLS::Render::BufferUsageFlags::CopySrc |
        NLS::Render::BufferUsageFlags::ShaderRead;
    bufferDesc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
    bufferDesc.debugName = "DX12AsyncBufferReadbackSource";

    NLS::Render::RHIBufferUploadDesc uploadDesc;
    uploadDesc.data = sourceData.data();
    uploadDesc.dataSize = sizeof(sourceData);
    uploadDesc.debugName = "DX12AsyncBufferReadbackSourceUpload";

    auto device = NLS::Render::CreateNativeDX12ExplicitDevice(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        resources.computeQueue.Get(),
        resources.factory.Get(),
        resources.adapter.Get(),
        resources.capabilities,
        resources.vendor,
        resources.hardware);
    ASSERT_NE(device, nullptr);

    auto sourceBuffer = device->CreateBuffer(bufferDesc, uploadDesc);
    ASSERT_NE(sourceBuffer, nullptr);
    ASSERT_TRUE(sourceBuffer->GetNativeBufferHandle().IsValid());

    std::array<uint32_t, 4u> readbackData{};
    NLS::Render::RHIBufferReadbackDesc readbackDesc;
    readbackDesc.source = sourceBuffer;
    readbackDesc.sourceState = NLS::Render::ResourceState::CopySrc;
    readbackDesc.size = sizeof(readbackData);
    readbackDesc.data = readbackData.data();
    readbackDesc.debugName = "DX12AsyncBufferReadback";

    NLS::Render::DX12ReadbackContext context;
    auto result = context.BeginBuffer(
        resources.device.Get(),
        resources.graphicsQueue.Get(),
        readbackDesc);
    ASSERT_TRUE(result.Succeeded()) << result.message;
    ASSERT_NE(result.completion, nullptr);
    sourceBuffer.reset();
    readbackDesc.source.reset();

    NLS::Render::RHICompletionStatus status{};
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        status = result.completion->Poll();
        if (status.IsComplete())
            break;
        Sleep(1);
    }

    ASSERT_EQ(status.code, NLS::Render::RHICompletionStatusCode::Success) << status.message;
    EXPECT_EQ(readbackData, sourceData);
}

TEST(DX12ReadbackUtilsTests, InitialBufferUploadBatchPreservesEveryGpuBuffer)
{
    ScopedReadbackSubmitLane submitLane;
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.IsValid())
        GTEST_SKIP() << "DX12 device unavailable on this test machine";

    auto device = NLS::Render::CreateNativeDX12ExplicitDevice(
        resources.device.Get(), resources.graphicsQueue.Get(), resources.computeQueue.Get(),
        resources.factory.Get(), resources.adapter.Get(), resources.capabilities,
        resources.vendor, resources.hardware);
    ASSERT_NE(device, nullptr);

    std::array<std::array<uint32_t, 4u>, 32u> sourceData{};
    std::array<std::shared_ptr<NLS::Render::RHIBuffer>, 32u> buffers{};
    ASSERT_TRUE(device->BeginInitialBufferUploadBatch(
        std::vector<uint64_t>(buffers.size(), sizeof(sourceData[0]))));
    for (size_t index = 0u; index < buffers.size(); ++index)
    {
        sourceData[index] = {static_cast<uint32_t>(index + 1u), 22u, 33u, 44u};
        NLS::Render::RHIBufferDesc desc;
        desc.size = sizeof(sourceData[index]);
        desc.usage = NLS::Render::BufferUsageFlags::CopySrc |
            NLS::Render::BufferUsageFlags::ShaderRead;
        desc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
        desc.debugName = "DX12BatchedBuffer" + std::to_string(index);
        NLS::Render::RHIBufferUploadDesc upload;
        upload.data = sourceData[index].data();
        upload.dataSize = sizeof(sourceData[index]);
        buffers[index] = device->CreateBuffer(desc, upload);
        ASSERT_NE(buffers[index], nullptr);
    }
    ASSERT_TRUE(device->EndInitialBufferUploadBatch());

    const std::array<uint32_t, 4u> nextData{98u, 76u, 54u, 32u};
    NLS::Render::RHIBufferDesc nextDesc;
    nextDesc.size = sizeof(nextData);
    nextDesc.usage = NLS::Render::BufferUsageFlags::CopySrc |
        NLS::Render::BufferUsageFlags::ShaderRead;
    nextDesc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
    NLS::Render::RHIBufferUploadDesc nextUpload;
    nextUpload.data = nextData.data();
    nextUpload.dataSize = sizeof(nextData);
    ASSERT_TRUE(device->BeginInitialBufferUploadBatch({sizeof(nextData)}));
    auto nextBuffer = device->CreateBuffer(nextDesc, nextUpload);
    ASSERT_NE(nextBuffer, nullptr);
    ASSERT_TRUE(device->EndInitialBufferUploadBatch());

    NLS::Render::DX12ReadbackContext readback;
    for (size_t index = 0u; index < buffers.size(); ++index)
    {
        std::array<uint32_t, 4u> received{};
        NLS::Render::RHIBufferReadbackDesc desc;
        desc.source = buffers[index];
        desc.sourceState = NLS::Render::ResourceState::CopySrc;
        desc.size = sizeof(received);
        desc.data = received.data();
        auto result = readback.BeginBuffer(resources.device.Get(), resources.graphicsQueue.Get(), desc);
        ASSERT_TRUE(result.Succeeded()) << result.message;
        ASSERT_NE(result.completion, nullptr);
        const auto status = result.completion->Wait(5'000'000'000ull);
        ASSERT_EQ(status.code, NLS::Render::RHICompletionStatusCode::Success) << status.message;
        EXPECT_EQ(received, sourceData[index]);
    }

    std::array<uint32_t, 4u> nextReceived{};
    NLS::Render::RHIBufferReadbackDesc nextReadback;
    nextReadback.source = nextBuffer;
    nextReadback.sourceState = NLS::Render::ResourceState::CopySrc;
    nextReadback.size = sizeof(nextReceived);
    nextReadback.data = nextReceived.data();
    auto nextResult = readback.BeginBuffer(resources.device.Get(), resources.graphicsQueue.Get(), nextReadback);
    ASSERT_TRUE(nextResult.Succeeded()) << nextResult.message;
    ASSERT_NE(nextResult.completion, nullptr);
    const auto nextStatus = nextResult.completion->Wait(5'000'000'000ull);
    ASSERT_EQ(nextStatus.code, NLS::Render::RHICompletionStatusCode::Success) << nextStatus.message;
    EXPECT_EQ(nextReceived, nextData);

    // The readbacks completed on the upload queue, so both earlier submissions are retired.
    const auto priorBytes = NLS::Render::GetPendingDX12InitialUploadStagingBytes(resources.device.Get());
    const std::array<uint32_t, 8u> replacement{1u, 3u, 5u, 7u, 9u, 11u, 13u, 15u};
    nextDesc.size = sizeof(replacement);
    nextUpload.data = replacement.data();
    nextUpload.dataSize = sizeof(replacement);
    ASSERT_TRUE(device->BeginInitialBufferUploadBatch({sizeof(replacement)}));
    auto replacementBuffer = device->CreateBuffer(nextDesc, nextUpload);
    ASSERT_NE(replacementBuffer, nullptr);
    ASSERT_TRUE(device->EndInitialBufferUploadBatch());
    EXPECT_GE(priorBytes, sizeof(sourceData));
    EXPECT_EQ(NLS::Render::GetPendingDX12InitialUploadStagingBytes(resources.device.Get()), priorBytes);

    std::array<uint32_t, 8u> resultBytes{};
    nextReadback.source = replacementBuffer;
    nextReadback.size = sizeof(resultBytes);
    nextReadback.data = resultBytes.data();
    auto result = readback.BeginBuffer(resources.device.Get(), resources.graphicsQueue.Get(), nextReadback);
    ASSERT_TRUE(result.Succeeded()) << result.message;
    ASSERT_NE(result.completion, nullptr);
    ASSERT_EQ(result.completion->Wait(5'000'000'000ull).code, NLS::Render::RHICompletionStatusCode::Success);
    EXPECT_EQ(resultBytes, replacement);
}

TEST(DX12ReadbackUtilsTests, InitialBufferUploadBatchRejectsOverflowWithoutSubmitting)
{
    ScopedReadbackSubmitLane submitLane;
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.IsValid())
        GTEST_SKIP() << "DX12 device unavailable on this test machine";

    auto device = NLS::Render::CreateNativeDX12ExplicitDevice(
        resources.device.Get(), resources.graphicsQueue.Get(), resources.computeQueue.Get(),
        resources.factory.Get(), resources.adapter.Get(), resources.capabilities,
        resources.vendor, resources.hardware);
    ASSERT_NE(device, nullptr);

    const uint32_t value = 123u;
    NLS::Render::RHIBufferDesc desc;
    desc.size = sizeof(value);
    desc.usage = NLS::Render::BufferUsageFlags::CopySrc;
    desc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
    NLS::Render::RHIBufferUploadDesc upload;
    upload.data = &value;
    upload.dataSize = sizeof(value);

    ASSERT_TRUE(device->BeginInitialBufferUploadBatch(std::vector<uint64_t>(64u, sizeof(value))));
    for (size_t index = 0u; index < 64u; ++index)
        ASSERT_NE(device->CreateBuffer(desc, upload), nullptr);
    EXPECT_EQ(device->CreateBuffer(desc, upload), nullptr);
    EXPECT_FALSE(device->EndInitialBufferUploadBatch());

    ASSERT_TRUE(device->BeginInitialBufferUploadBatch({sizeof(value)}));
    ASSERT_NE(device->CreateBuffer(desc, upload), nullptr);
    EXPECT_TRUE(device->EndInitialBufferUploadBatch());
}

TEST(DX12ReadbackUtilsTests, SubmittedUploadOwnersSurviveWorkerExitAndDeviceShutdownDrainsThem)
{
    ScopedReadbackSubmitLane submitLane;
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.IsValid())
        GTEST_SKIP() << "DX12 device unavailable on this test machine";

    auto device = NLS::Render::CreateNativeDX12ExplicitDevice(
        resources.device.Get(), resources.graphicsQueue.Get(), resources.computeQueue.Get(),
        resources.factory.Get(), resources.adapter.Get(), resources.capabilities,
        resources.vendor, resources.hardware);
    ASSERT_NE(device, nullptr);
    EXPECT_EQ(NLS::Render::GetPendingDX12InitialUploadStagingBytes(resources.device.Get()), 0u);

    const std::array<uint32_t, 4u> values{12u, 34u, 56u, 78u};
    NLS::Render::RHIBufferDesc desc;
    desc.size = sizeof(values);
    desc.usage = NLS::Render::BufferUsageFlags::CopySrc;
    desc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
    NLS::Render::RHIBufferUploadDesc upload;
    upload.data = values.data();
    upload.dataSize = sizeof(values);
    std::shared_ptr<NLS::Render::RHIBuffer> buffer;
    std::thread worker([&]
    {
        ASSERT_TRUE(device->BeginInitialBufferUploadBatch({sizeof(values)}));
        buffer = device->CreateBuffer(desc, upload);
        ASSERT_NE(buffer, nullptr);
        ASSERT_TRUE(device->EndInitialBufferUploadBatch());
    });
    worker.join();
    ASSERT_NE(buffer, nullptr);
    EXPECT_TRUE(device->HasPendingInitialUploads());
    EXPECT_EQ(NLS::Render::GetPendingDX12InitialUploadStagingBytes(resources.device.Get()), sizeof(values));

    std::array<uint32_t, 4u> received{};
    NLS::Render::DX12ReadbackContext readback;
    NLS::Render::RHIBufferReadbackDesc readDesc;
    readDesc.source = buffer;
    readDesc.sourceState = NLS::Render::ResourceState::CopySrc;
    readDesc.size = sizeof(received);
    readDesc.data = received.data();
    auto result = readback.BeginBuffer(resources.device.Get(), resources.graphicsQueue.Get(), readDesc);
    ASSERT_TRUE(result.Succeeded()) << result.message;
    ASSERT_NE(result.completion, nullptr);
    const auto status = result.completion->Wait(5'000'000'000ull);
    ASSERT_EQ(status.code, NLS::Render::RHICompletionStatusCode::Success) << status.message;
    EXPECT_EQ(received, values);

    device.reset();
    EXPECT_FALSE(NLS::Render::HasPendingDX12InitialUploads(resources.device.Get()));
    EXPECT_EQ(NLS::Render::GetPendingDX12InitialUploadStagingBytes(resources.device.Get()), 0u);
}
#endif
