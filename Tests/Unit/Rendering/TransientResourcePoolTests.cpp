#include <gtest/gtest.h>

#include "Rendering/FrameGraph/TransientResourcePool.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHISync.h"

#include <atomic>
#include <memory>
#include <string>

namespace
{
using namespace NLS::Render;
using namespace NLS::Render;

class PoolTestAdapter final : public RHIAdapter
{
public:
    std::string_view GetDebugName() const override { return "PoolTestAdapter"; }
    NativeBackendType GetBackendType() const override { return NativeBackendType::DX12; }
    std::string_view GetVendor() const override { return "TestVendor"; }
    std::string_view GetHardware() const override { return "TestHardware"; }
};

class PoolTestTexture final : public RHITexture
{
public:
    explicit PoolTestTexture(const RHITextureDesc& desc) : m_desc(desc) {}
    std::string_view GetDebugName() const override { return "PoolTestTexture"; }
    const RHITextureDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }

private:
    RHITextureDesc m_desc;
};

class PoolTestBuffer final : public RHIBuffer
{
public:
    explicit PoolTestBuffer(const RHIBufferDesc& desc) : m_desc(desc) {}
    std::string_view GetDebugName() const override { return "PoolTestBuffer"; }
    const RHIBufferDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }
    uint64_t GetGPUAddress() const override { return 0u; }

private:
    RHIBufferDesc m_desc;
};

class PoolTestFence final : public RHIFence
{
public:
    std::string_view GetDebugName() const override { return "PoolTestFence"; }
    bool IsSignaled() const override { return m_signaled.load(); }
    void Reset() override { m_signaled.store(false); }
    bool Wait(uint64_t) override { return m_signaled.load(); }
    void Signal() { m_signaled.store(true); }

private:
    std::atomic<bool> m_signaled{ false };
};

class PoolTestDevice final : public RHIDevice
{
public:
    PoolTestDevice()
        : m_adapter(std::make_shared<PoolTestAdapter>())
    {
        m_nativeDeviceInfo.backend = NativeBackendType::DX12;
        m_capabilities.backendReady = true;
        m_capabilities.supportsGraphics = true;
    }

    std::string_view GetDebugName() const override { return "PoolTestDevice"; }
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
        return std::make_shared<PoolTestBuffer>(desc);
    }

    std::shared_ptr<RHITexture> CreateTexture(
        const RHITextureDesc& desc,
        const RHITextureUploadDesc&) override
    {
        ++textureCreateCalls;
        return std::make_shared<PoolTestTexture>(desc);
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
    std::shared_ptr<RHICommandPool> CreateCommandPool(QueueType, std::string) override { return nullptr; }
    std::shared_ptr<RHIFence> CreateFence(std::string) override { return nullptr; }
    std::shared_ptr<RHISemaphore> CreateSemaphore(std::string) override { return nullptr; }
    void ReadPixels(
        const std::shared_ptr<RHITexture>&,
        uint32_t,
        uint32_t,
        uint32_t,
        uint32_t,
        NLS::Render::EPixelDataFormat,
        NLS::Render::EPixelDataType,
        void*) override
    {
    }

    uint32_t textureCreateCalls = 0u;
    uint32_t bufferCreateCalls = 0u;

private:
    std::shared_ptr<PoolTestAdapter> m_adapter;
    RHIDeviceCapabilities m_capabilities{};
    NativeRenderDeviceInfo m_nativeDeviceInfo{};
};

RHITextureDesc MakeColorDesc(uint32_t width, uint32_t height)
{
    RHITextureDesc desc;
    desc.extent.width = static_cast<uint16_t>(width);
    desc.extent.height = static_cast<uint16_t>(height);
    desc.extent.depth = 1u;
    desc.dimension = TextureDimension::Texture2D;
    desc.format = TextureFormat::RGBA8;
    desc.usage = TextureUsageFlags::ColorAttachment;
    return desc;
}
}

TEST(TransientResourcePoolTests, CompatibleTextureIsReusedWithoutRefetching)
{
    PoolTestDevice device;
    TransientResourcePool pool;

    auto first = pool.AcquireTexture(device, MakeColorDesc(64u, 32u));
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(device.textureCreateCalls, 1u);

    pool.ReleaseTexture(device, first);
    auto second = pool.AcquireTexture(device, MakeColorDesc(64u, 32u));
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(device.textureCreateCalls, 1u)
        << "An idle, shape-compatible texture must be reused.";
    EXPECT_EQ(pool.GetStats().reuseTextureCount, 1u);
}

TEST(TransientResourcePoolTests, IncompatibleTextureIsNeverReused)
{
    PoolTestDevice device;
    TransientResourcePool pool;

    auto first = pool.AcquireTexture(device, MakeColorDesc(64u, 32u));
    ASSERT_NE(first, nullptr);
    pool.ReleaseTexture(device, first);

    // Same extents, different format and usage: must not alias the pooled object.
    RHITextureDesc other = MakeColorDesc(64u, 32u);
    other.format = TextureFormat::RGBA16F;
    other.usage = TextureUsageFlags::DepthStencilAttachment | TextureUsageFlags::Sampled;
    auto second = pool.AcquireTexture(device, other);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(device.textureCreateCalls, 2u);
    EXPECT_NE(first, second);
}

TEST(TransientResourcePoolTests, FencePendingTextureIsNotReusedUntilSignalled)
{
    PoolTestDevice device;
    TransientResourcePool pool;

    auto texture = pool.AcquireTexture(device, MakeColorDesc(64u, 64u));
    ASSERT_NE(texture, nullptr);

    auto fence = std::make_shared<PoolTestFence>();
    pool.ReleaseTexture(device, texture, fence);
    pool.CollectCompleted();

    EXPECT_EQ(pool.GetStats().pendingRetirementTextureCount, 1u);
    EXPECT_EQ(pool.GetStats().availableTextureCount, 0u);

    auto replacement = pool.AcquireTexture(device, MakeColorDesc(64u, 64u));
    ASSERT_NE(replacement, nullptr);
    EXPECT_EQ(device.textureCreateCalls, 2u)
        << "A texture waiting on an unsignalled fence must never enter Available.";

    fence->Signal();
    pool.CollectCompleted();
    EXPECT_EQ(pool.GetStats().pendingRetirementTextureCount, 0u);
    EXPECT_EQ(pool.GetStats().availableTextureCount, 1u);
}

TEST(TransientResourcePoolTests, BufferPoolRespectsShapeAndFence)
{
    PoolTestDevice device;
    TransientResourcePool pool;

    RHIBufferDesc desc;
    desc.size = 4096u;
    desc.usage = BufferUsageFlags::Storage;
    desc.memoryUsage = MemoryUsage::GPUOnly;

    auto buffer = pool.AcquireBuffer(device, desc);
    ASSERT_NE(buffer, nullptr);
    pool.ReleaseBuffer(device, buffer);
    auto reused = pool.AcquireBuffer(device, desc);
    ASSERT_NE(reused, nullptr);
    EXPECT_EQ(device.bufferCreateCalls, 1u);

    RHIBufferDesc larger = desc;
    larger.size = 8192u;
    auto extended = pool.AcquireBuffer(device, larger);
    ASSERT_NE(extended, nullptr);
    EXPECT_EQ(device.bufferCreateCalls, 2u)
        << "A different size must not be satisfied from the smaller pooled buffer.";
}

TEST(TransientResourcePoolTests, QuarantineStopsAllReuseAndRetainsObjects)
{
    PoolTestDevice device;
    TransientResourcePool pool;

    auto texture = pool.AcquireTexture(device, MakeColorDesc(32u, 32u));
    ASSERT_NE(texture, nullptr);
    pool.ReleaseTexture(device, texture);

    pool.Quarantine("simulated device loss");
    EXPECT_TRUE(pool.IsQuarantined());
    EXPECT_EQ(pool.GetStats().availableTextureCount, 0u);
    EXPECT_EQ(pool.GetLiveObjectCount(), 1u)
        << "Quarantined objects stay retained rather than being destroyed blindly.";

    auto fresh = pool.AcquireTexture(device, MakeColorDesc(32u, 32u));
    ASSERT_NE(fresh, nullptr);
    EXPECT_EQ(device.textureCreateCalls, 2u)
        << "A quarantined pool must not hand out retained objects.";

    pool.ClearQuarantine();
    pool.Reset();
    EXPECT_EQ(pool.GetLiveObjectCount(), 0u);
}

TEST(TransientResourcePoolTests, TrimDropsIdleTextureBeyondBudget)
{
    PoolTestDevice device;
    TransientResourcePool::Config config;
    config.maxIdleTextures = 1u;
    config.maxIdleBuffers = 1u;
    config.maxCachedBytes = 0u;
    TransientResourcePool pool(config);

    for (uint32_t index = 0u; index < 4u; ++index)
    {
        auto texture = pool.AcquireTexture(device, MakeColorDesc(32u + index, 16u));
        ASSERT_NE(texture, nullptr);
        pool.ReleaseTexture(device, texture);
    }

    EXPECT_EQ(pool.GetStats().availableTextureCount, 4u);
    pool.Trim();
    EXPECT_LE(pool.GetStats().availableTextureCount, 1u)
        << "Trim must enforce the configured idle budget.";
    EXPECT_GT(pool.GetStats().retiredTextureCount, 0u);
}
