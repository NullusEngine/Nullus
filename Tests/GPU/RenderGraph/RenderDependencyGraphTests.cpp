#include <gtest/gtest.h>

#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/FrameGraph/RenderDependencyGraph.h"
#include "Rendering/FrameGraph/FrameGraphTexture.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "Rendering/RHI/Core/RHISync.h"
#include "Rendering/Settings/DriverSettings.h"

#include <algorithm>
#include <memory>
#include <string>

namespace
{
using namespace NLS::Render;
using namespace NLS::Render;
using namespace NLS::Render;

class RdgAdapter final : public RHIAdapter
{
public:
    std::string_view GetDebugName() const override { return "RdgAdapter"; }
    NativeBackendType GetBackendType() const override { return NativeBackendType::DX12; }
    std::string_view GetVendor() const override { return "TestVendor"; }
    std::string_view GetHardware() const override { return "TestHardware"; }
};

class RdgTexture final : public RHITexture
{
public:
    explicit RdgTexture(const RHITextureDesc& desc) : m_desc(desc) {}
    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const RHITextureDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }

private:
    RHITextureDesc m_desc;
};

class RdgTextureView final : public RHITextureView
{
public:
    RdgTextureView(std::shared_ptr<RHITexture> texture, const RHITextureViewDesc& desc)
        : m_texture(std::move(texture)), m_desc(desc) {}
    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const RHITextureViewDesc& GetDesc() const override { return m_desc; }
    const std::shared_ptr<RHITexture>& GetTexture() const override { return m_texture; }

private:
    std::shared_ptr<RHITexture> m_texture;
    RHITextureViewDesc m_desc;
};

class RdgBuffer final : public RHIBuffer
{
public:
    explicit RdgBuffer(const RHIBufferDesc& desc) : m_desc(desc) {}
    std::string_view GetDebugName() const override { return m_desc.debugName; }
    const RHIBufferDesc& GetDesc() const override { return m_desc; }
    ResourceState GetState() const override { return ResourceState::Unknown; }
    uint64_t GetGPUAddress() const override { return 0u; }

private:
    RHIBufferDesc m_desc;
};

class RdgDevice final : public RHIDevice
{
public:
    RdgDevice()
        : m_adapter(std::make_shared<RdgAdapter>())
    {
        m_nativeDeviceInfo.backend = NativeBackendType::DX12;
        m_capabilities.backendReady = true;
        m_capabilities.supportsGraphics = true;
    }

    std::string_view GetDebugName() const override { return "RdgDevice"; }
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
        return std::make_shared<RdgBuffer>(desc);
    }

    std::shared_ptr<RHITexture> CreateTexture(
        const RHITextureDesc& desc,
        const RHITextureUploadDesc&) override
    {
        ++textureCreateCalls;
        return std::make_shared<RdgTexture>(desc);
    }

    std::shared_ptr<RHITextureView> CreateTextureView(
        const std::shared_ptr<RHITexture>& texture,
        const RHITextureViewDesc& desc) override
    {
        return std::make_shared<RdgTextureView>(texture, desc);
    }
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
        uint32_t, uint32_t, uint32_t, uint32_t,
        EPixelDataFormat,
        EPixelDataType,
        void*) override
    {
    }

    uint32_t textureCreateCalls = 0u;
    uint32_t bufferCreateCalls = 0u;

private:
    std::shared_ptr<RHIAdapter> m_adapter;
    RHIDeviceCapabilities m_capabilities{};
    NativeRenderDeviceInfo m_nativeDeviceInfo{};
};

DriverSettings MakeNullDriverSettings()
{
    DriverSettings settings;
    settings.graphicsBackend = EGraphicsBackend::NONE;
    settings.enableExplicitRHI = false;
    return settings;
}

TransientResourcePool::Config MakePoolConfig()
{
    TransientResourcePool::Config config;
    config.maxIdleTextures = 32u;
    config.maxIdleBuffers = 32u;
    config.maxCachedBytes = 256u * 1024u * 1024u;
    return config;
}

FrameGraphTexture::Desc MakeColorDesc(uint32_t width, uint32_t height, const char* name)
{
    FrameGraphTexture::Desc desc;
    desc.extent.width = static_cast<uint16_t>(width);
    desc.extent.height = static_cast<uint16_t>(height);
    desc.extent.depth = 1u;
    desc.dimension = TextureDimension::Texture2D;
    desc.format = TextureFormat::RGBA8;
    desc.usage = TextureUsageFlags::ColorAttachment | TextureUsageFlags::Sampled;
    desc.debugName = name;
    return desc;
}

/**
 * Driver + null device + pool, mirroring how a test fixture binds the graph
 * execution context. The graph path under test only reads device and pool.
 */
struct RdgFixture
{
    Driver driver{ MakeNullDriverSettings() };
    TransientResourcePool pool{ MakePoolConfig() };
    RdgDevice device;

    FrameGraphExecutionContext Execution()
    {
        return FrameGraphExecutionContext{ driver, &device, nullptr, nullptr, &pool };
    }
};
}

TEST(RenderDependencyGraphTests, EmptyGraphFailsToCompile)
{
    RenderDependencyGraph graph;
    std::string diagnostic;
    EXPECT_FALSE(graph.Compile(&diagnostic));
    EXPECT_FALSE(diagnostic.empty());
    EXPECT_FALSE(graph.IsCompiled());
}

TEST(RenderDependencyGraphTests, ExecuteBeforeCompileFails)
{
    RdgFixture fixture;
    RenderDependencyGraph graph;
    auto execution = fixture.Execution();

    const auto result = graph.Execute(execution);
    EXPECT_FALSE(result.succeeded);
    EXPECT_FALSE(result.diagnostic.empty());
}

TEST(RenderDependencyGraphTests, CompiledGraphRunsPassAndCreatesTransientThroughPool)
{
    RdgFixture fixture;
    auto execution = fixture.Execution();

    RenderDependencyGraph graph;
    std::uint32_t passRunCount = 0u;

    graph.AddPass<int>(
        "Producer",
        [](::FrameGraph::Builder& builder, int&)
        {
            builder.create<FrameGraphTexture>("Transient", MakeColorDesc(32u, 32u, "RdgTransient"));
            // A producer whose output nothing in-graph reads still has to run
            // when the resource escapes the graph (or the pass has side effects).
            builder.setSideEffect();
        },
        [&passRunCount](const int&, ::FrameGraphPassResources& resources, void*)
        {
            ++passRunCount;
            const auto& texture = resources.get<FrameGraphTexture>(FrameGraphResource{ 0 });
            EXPECT_NE(texture.explicitTexture, nullptr);
            EXPECT_NE(texture.explicitView, nullptr);
        });

    ASSERT_TRUE(graph.Compile());
    EXPECT_TRUE(graph.IsCompiled());

    const auto result = graph.Execute(execution);
    EXPECT_TRUE(result.succeeded) << result.diagnostic;
    EXPECT_EQ(passRunCount, 1u);
    // The pool owns creation, so the device is asked exactly once and the pool
    // records it; a direct-create path would leave the pool counters at zero.
    EXPECT_EQ(fixture.device.textureCreateCalls, 1u);
    EXPECT_EQ(fixture.pool.GetStats().createdTextureCount, 1u);
}

TEST(RenderDependencyGraphTests, TransientReturnsToPoolAfterExecute)
{
    RdgFixture fixture;
    auto execution = fixture.Execution();

    RenderDependencyGraph graph;
    graph.AddPass<int>(
        "Producer",
        [](::FrameGraph::Builder& builder, int&)
        {
            builder.create<FrameGraphTexture>("Transient", MakeColorDesc(32u, 32u, "RdgTransient"));
            builder.setSideEffect();
        },
        [](const int&, ::FrameGraphPassResources&, void*) {});

    ASSERT_TRUE(graph.Compile());
    ASSERT_TRUE(graph.Execute(execution).succeeded);

    // destroy() runs at end-of-lifetime. Without a frame retirement fence the
    // pool cannot prove GPU completion, so it must NOT retain the object: it is
    // dropped instead. That is the deliberate guard against same-frame aliasing.
    const auto stats = fixture.pool.GetStats();
    EXPECT_EQ(stats.createdTextureCount, 1u);
    EXPECT_EQ(fixture.pool.GetLiveObjectCount(), 0u)
        << "Without a retirement fence the pool must not retain a transient.";
    EXPECT_EQ(stats.pendingRetirementTextureCount, 0u);
}

TEST(RenderDependencyGraphTests, UnreferencedPassIsCulledAndReported)
{
    RdgFixture fixture;
    auto execution = fixture.Execution();

    RenderDependencyGraph graph;
    std::uint32_t consumedRunCount = 0u;
    std::uint32_t orphanRunCount = 0u;

    graph.AddPass<int>(
        "Producer",
        [](::FrameGraph::Builder& builder, int&)
        {
            builder.create<FrameGraphTexture>("Rt", MakeColorDesc(16u, 16u, "RdgRt"));
        },
        [](const int&, ::FrameGraphPassResources&, void*) {});

    graph.AddPass<int>(
        "Consumer",
        [](::FrameGraph::Builder& builder, int&)
        {
            builder.read(FrameGraphResource{ 0 });
            builder.setSideEffect();
        },
        [&consumedRunCount](const int&, ::FrameGraphPassResources&, void*) { ++consumedRunCount; });

    graph.AddPass<int>(
        "Orphan",
        [](::FrameGraph::Builder&, int&) {},
        [&orphanRunCount](const int&, ::FrameGraphPassResources&, void*) { ++orphanRunCount; });

    ASSERT_TRUE(graph.Compile());
    const auto summary = graph.GetSummary();
    EXPECT_GE(summary.culledPassCount, 1u)
        << "A pass with no side effect and no consumed output must be culled.";

    const auto result = graph.Execute(execution);
    EXPECT_TRUE(result.succeeded) << result.diagnostic;
    EXPECT_EQ(consumedRunCount, 1u);
    EXPECT_EQ(orphanRunCount, 0u) << "A culled pass must not run.";
}

TEST(RenderDependencyGraphTests, LifetimeCoversFirstToLastUse)
{
    RdgFixture fixture;
    auto execution = fixture.Execution();

    RenderDependencyGraph graph;
    graph.AddPass<int>(
        "Producer",
        [](::FrameGraph::Builder& builder, int&)
        {
            builder.create<FrameGraphTexture>("Shared", MakeColorDesc(16u, 16u, "RdgShared"));
        },
        [](const int&, ::FrameGraphPassResources&, void*) {});

    graph.AddPass<int>(
        "Middle",
        [](::FrameGraph::Builder& builder, int&)
        {
            builder.read(FrameGraphResource{ 0 });
            builder.setSideEffect();
        },
        [](const int&, ::FrameGraphPassResources&, void*) {});

    graph.AddPass<int>(
        "Last",
        [](::FrameGraph::Builder& builder, int&)
        {
            builder.read(FrameGraphResource{ 0 });
            builder.setSideEffect();
        },
        [](const int&, ::FrameGraphPassResources&, void*) {});

    ASSERT_TRUE(graph.Compile());
    const auto summary = graph.GetSummary();
    ASSERT_FALSE(summary.resources.empty());

    const auto found = std::find_if(
        summary.resources.begin(),
        summary.resources.end(),
        [](const RdgResourceLifetime& lifetime) { return lifetime.name == "Shared"; });
    ASSERT_NE(found, summary.resources.end()) << graph.ToDebugString();
    EXPECT_EQ(found->firstPass, 0u);
    EXPECT_EQ(found->lastPass, 2u)
        << "Lifetime must extend to the last consumer, not stop at the producer.";
    EXPECT_TRUE(found->written);
}

TEST(RenderDependencyGraphTests, ThrowingPassFailsFrameWithoutCrashing)
{
    RdgFixture fixture;
    auto execution = fixture.Execution();

    RenderDependencyGraph graph;
    graph.AddPass<int>(
        "Thrower",
        [](::FrameGraph::Builder& builder, int&) { builder.setSideEffect(); },
        [](const int&, ::FrameGraphPassResources&, void*)
        {
            throw std::runtime_error("pass body exploded");
        });

    ASSERT_TRUE(graph.Compile());
    const auto result = graph.Execute(execution);
    EXPECT_FALSE(result.succeeded);
    EXPECT_NE(result.diagnostic.find("pass body exploded"), std::string::npos)
        << result.diagnostic;
    EXPECT_NE(result.diagnostic.find("Thrower"), std::string::npos)
        << "The failure must name the offending pass.";
}
