#include <gtest/gtest.h>

#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Context/DriverInternal.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHISync.h"

#include <atomic>
#include <memory>
#include <string>

#if defined(NLS_ENABLE_TEST_HOOKS)

namespace
{
using namespace NLS::Render;

NLS::Render::DriverSettings MakeNullDriverSettings()
{
    // A null backend keeps this test free of a real GPU while still exercising
    // the driver-owned transient pool and its frame slots.
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    return settings;
}

/**
 * Minimal device that only answers the calls the transient path needs. The
 * transient-acquire/release contract is entirely about object reuse and fence
 * ordering, so a counting fake is enough to prove it without a real backend.
 */
class TransientPathAdapter final : public RHIAdapter
{
public:
    std::string_view GetDebugName() const override { return "TransientPathAdapter"; }
    NativeBackendType GetBackendType() const override { return NativeBackendType::DX12; }
    std::string_view GetVendor() const override { return "TestVendor"; }
    std::string_view GetHardware() const override { return "TestHardware"; }
};

class TransientPathTexture final : public RHITexture
{
public:
    explicit TransientPathTexture(const RHITextureDesc& desc) : m_desc(desc) {}
    std::string_view GetDebugName() const override { return "TransientPathTexture"; }
    const RHITextureDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }

private:
    RHITextureDesc m_desc;
};

class TransientPathBuffer final : public RHIBuffer
{
public:
    explicit TransientPathBuffer(const RHIBufferDesc& desc) : m_desc(desc) {}
    std::string_view GetDebugName() const override { return "TransientPathBuffer"; }
    const RHIBufferDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }
    uint64_t GetGPUAddress() const override { return 0u; }

private:
    RHIBufferDesc m_desc;
};

class TransientPathFence final : public RHIFence
{
public:
    std::string_view GetDebugName() const override { return "TransientPathFence"; }
    bool IsSignaled() const override { return m_signaled.load(); }
    void Reset() override { m_signaled.store(false); }
    bool Wait(uint64_t) override { return m_signaled.load(); }
    void Signal() { m_signaled.store(true); }

private:
    std::atomic<bool> m_signaled{ false };
};

class TransientPathCommandPool final : public RHICommandPool
{
public:
    std::string_view GetDebugName() const override { return "TransientPathCommandPool"; }
    QueueType GetQueueType() const override { return QueueType::Graphics; }
    // Frame-context creation only needs the pool to exist; nothing records here.
    std::shared_ptr<RHICommandBuffer> CreateCommandBuffer(std::string) override { return nullptr; }
    void Reset() override {}
};

class TransientPathDevice final : public RHIDevice
{
public:
    TransientPathDevice()
        : m_adapter(std::make_shared<TransientPathAdapter>())
    {
        m_nativeDeviceInfo.backend = NativeBackendType::DX12;
        m_capabilities.backendReady = true;
        m_capabilities.supportsGraphics = true;
    }

    std::string_view GetDebugName() const override { return "TransientPathDevice"; }
    const std::shared_ptr<RHIAdapter>& GetAdapter() const override { return m_adapter; }
    const RHIDeviceCapabilities& GetCapabilities() const override { return m_capabilities; }
    NativeRenderDeviceInfo GetNativeDeviceInfo() const override { return m_nativeDeviceInfo; }
    bool IsBackendReady() const override { return true; }
    std::shared_ptr<RHIQueue> GetQueue(QueueType) override { return nullptr; }
    std::shared_ptr<RHISwapchain> CreateSwapchain(const SwapchainDesc&) override { return nullptr; }

    std::shared_ptr<RHIBuffer> CreateBuffer(
        const RHIBufferDesc& desc,
        const RHIBufferUploadDesc&) override
    {
        ++bufferCreateCalls;
        return std::make_shared<TransientPathBuffer>(desc);
    }

    std::shared_ptr<RHITexture> CreateTexture(
        const RHITextureDesc& desc,
        const RHITextureUploadDesc&) override
    {
        ++textureCreateCalls;
        return std::make_shared<TransientPathTexture>(desc);
    }

    std::shared_ptr<RHITextureView> CreateTextureView(
        const std::shared_ptr<RHITexture>&,
        const RHITextureViewDesc&) override { return nullptr; }
    std::shared_ptr<RHISampler> CreateSampler(const SamplerDesc&, std::string = {}) override { return nullptr; }
    std::shared_ptr<RHIBindingLayout> CreateBindingLayout(const RHIBindingLayoutDesc&) override { return nullptr; }
    std::shared_ptr<RHIBindingSet> CreateBindingSet(const RHIBindingSetDesc&) override { return nullptr; }
    std::shared_ptr<RHIPipelineLayout> CreatePipelineLayout(const RHIPipelineLayoutDesc&) override { return nullptr; }
    std::shared_ptr<RHIShaderModule> CreateShaderModule(const RHIShaderModuleDesc&) override { return nullptr; }
    std::shared_ptr<RHIGraphicsPipeline> CreateGraphicsPipeline(const RHIGraphicsPipelineDesc&) override { return nullptr; }
    std::shared_ptr<RHIComputePipeline> CreateComputePipeline(const RHIComputePipelineDesc&) override { return nullptr; }
    std::shared_ptr<RHICommandPool> CreateCommandPool(QueueType, std::string) override
    {
        // The pool contract only needs frame contexts to exist; command
        // recording is never exercised here.
        return std::make_shared<TransientPathCommandPool>();
    }
    std::shared_ptr<RHIFence> CreateFence(std::string) override
    {
        return std::make_shared<TransientPathFence>();
    }
    std::shared_ptr<RHISemaphore> CreateSemaphore(std::string) override { return nullptr; }
    void ReadPixels(
        const std::shared_ptr<RHITexture>&,
        uint32_t, uint32_t, uint32_t, uint32_t,
        EPixelDataFormat,
        EPixelDataType,
        void*) override
    {
    }

    uint32_t textureCreateCalls = 0u;
    uint32_t bufferCreateCalls = 0u;

private:
    std::shared_ptr<TransientPathAdapter> m_adapter;
    RHIDeviceCapabilities m_capabilities{};
    NativeRenderDeviceInfo m_nativeDeviceInfo{};
};

RHITextureDesc MakeAccumulatorDesc()
{
    RHITextureDesc desc;
    desc.extent.width = 64u;
    desc.extent.height = 64u;
    desc.extent.depth = 1u;
    desc.dimension = TextureDimension::Texture2D;
    desc.format = TextureFormat::RGBA16F;
    desc.usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled;
    desc.debugName = "SceneDebugAccumulator";
    return desc;
}
}

TEST(TransientResourcePathTests, AcquireIsRejectedWithoutActiveFrameContext)
{
    // No scoped frame context means no retirement fence, so the pool must not
    // hand anything out: there would be no proof point for reuse.
    Driver driver(MakeNullDriverSettings());
    auto device = std::make_shared<TransientPathDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);

    EXPECT_EQ(DriverRendererAccess::GetActiveFrameRetirementFence(driver), nullptr);
    EXPECT_EQ(DriverRendererAccess::AcquireTransientTexture(driver, MakeAccumulatorDesc()), nullptr)
        << "Without a frame fence the caller must fall back to direct creation.";
    EXPECT_EQ(device->textureCreateCalls, 0u);
}

TEST(TransientResourcePathTests, AcquireAndReleaseRecycleThroughTheFrameFence)
{
    Driver driver(MakeNullDriverSettings());
    auto device = std::make_shared<TransientPathDevice>();
    DriverTestAccess::SetExplicitDevice(driver, device);

    auto* impl = DriverTestAccess::GetImplForTesting(driver);
    ASSERT_NE(impl, nullptr);
    ASSERT_NE(impl->transientResourcePool, nullptr)
        << "A device-backed driver must own a transient pool.";

    // Chip a frame slot by hand: the pool contract needs only a frame context
    // with a retirement fence, not a recorded command buffer.
    impl->EnsureFrameContexts(1u);
    auto& frameContext = impl->GetFrameContext(0u);
    auto fence = std::make_shared<TransientPathFence>();
    frameContext.frameFence = fence;

    ScopedFrameResourceContext frameScope(driver, 0u);

    EXPECT_NE(DriverRendererAccess::GetActiveFrameRetirementFence(driver), nullptr)
        << "A bound frame scope must expose its retirement fence.";

    // First acquire creates, second must recycle the same shape.
    auto first = DriverRendererAccess::AcquireTransientTexture(driver, MakeAccumulatorDesc());
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(device->textureCreateCalls, 1u);

    DriverRendererAccess::ReleaseTransientTexture(driver, first);
    // The frame fence has not signalled, so the object must stay pending.
    EXPECT_EQ(impl->transientResourcePool->GetStats().availableTextureCount, 0u);
    EXPECT_EQ(impl->transientResourcePool->GetStats().pendingRetirementTextureCount, 1u);

    // While pending, a new request must allocate rather than alias.
    auto second = DriverRendererAccess::AcquireTransientTexture(driver, MakeAccumulatorDesc());
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(device->textureCreateCalls, 2u)
        << "An unreleased GPU frame must never satisfy a new pool request.";

    // Once the fence signals, the retired object becomes available again.
    fence->Signal();
    impl->transientResourcePool->CollectCompleted();
    EXPECT_EQ(impl->transientResourcePool->GetStats().availableTextureCount, 1u);
    EXPECT_EQ(impl->transientResourcePool->GetStats().pendingRetirementTextureCount, 0u);

    auto third = DriverRendererAccess::AcquireTransientTexture(driver, MakeAccumulatorDesc());
    ASSERT_NE(third, nullptr);
    EXPECT_EQ(device->textureCreateCalls, 2u)
        << "After the fence signals the retired texture must be reused.";
}
#endif
