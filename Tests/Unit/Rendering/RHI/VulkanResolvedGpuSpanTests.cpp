#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <vector>

#include "Tests/Support/GpuTestWindow.h"
#include "Profiling/Profiler.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHISwapchain.h"
#include "Rendering/RHI/Core/RHISync.h"
#include "Rendering/Settings/DriverSettings.h"

namespace
{
using namespace NLS::Base;

class ResolvedProbeDestination final : public IProfilerDestination
{
public:
    void BeginScope(const ProfilerScopeEvent&) override
    {
    }

    void EndScope(const ProfilerScopeEvent&) override
    {
    }

    void BeginGpuScope(const ProfilerGpuScopeEvent&) override
    {
    }

    void EndGpuScope(const ProfilerGpuScopeEvent&) override
    {
    }

    void OnResolvedGpuSpan(const ProfilerResolvedGpuSpan& span) override
    {
        resolved.push_back(span);
    }

    ProfilerDestinationState GetState() const override
    {
        ProfilerDestinationState state;
        state.id = ProfilerDestinationId::Test;
        state.enabled = true;
        state.availability = ProfilerAvailability::Available;
        state.capabilities = ProfilerCapability_GPUScopes;
        return state;
    }

    std::vector<ProfilerResolvedGpuSpan> resolved;
};

struct Registration final
{
    explicit Registration(IProfilerDestination& destination)
        : m_destination(destination)
    {
        Profiler::RegisterDestination(m_destination);
    }

    ~Registration()
    {
        Profiler::UnregisterDestination(m_destination);
    }

    Registration(const Registration&) = delete;
    Registration& operator=(const Registration&) = delete;

    IProfilerDestination& m_destination;
};

struct VulkanFixture
{
    // Declaration order matters: the window and driver must outlive the
    // device/queue handles derived from them (reverse destruction).
    NLS::Tests::GpuTestWindow window;
    std::unique_ptr<NLS::Render::Driver> driver;
    std::shared_ptr<NLS::Render::RHIDevice> device;
    std::shared_ptr<NLS::Render::RHIQueue> queue;
    std::shared_ptr<NLS::Render::RHICommandPool> pool;
    std::shared_ptr<NLS::Render::RHIBuffer> source;
    std::shared_ptr<NLS::Render::RHIBuffer> destination;
    std::shared_ptr<NLS::Render::RHIFence> fence;
};

std::unique_ptr<VulkanFixture> MakeVulkanFixture()
{
    auto fixtureStorage = std::make_unique<VulkanFixture>();
    VulkanFixture& fixture = *fixtureStorage;
    if (!fixture.window.Ensure("Vulkan resolved GPU span validation", 32u, 32u))
        return nullptr;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::VULKAN;
    settings.window = fixture.window.GetWindow();
    settings.debugMode = false;
    fixture.driver = std::make_unique<NLS::Render::Driver>(settings);
    NLS::Render::DriverTestAccess::PauseThreadedRenderingWorkers(*fixture.driver);
    fixture.device = NLS::Render::DriverRendererAccess::GetExplicitDevice(*fixture.driver);
    if (fixture.device == nullptr || !fixture.device->IsBackendReady())
        return nullptr;
    fixture.queue = fixture.device->GetQueue(NLS::Render::QueueType::Graphics);
    fixture.pool = fixture.device->CreateCommandPool(NLS::Render::QueueType::Graphics, "ResolvedVulkanSpanTest");
    if (fixture.queue == nullptr || fixture.pool == nullptr)
        return nullptr;

    NLS::Render::RHIBufferDesc bufferDesc;
    bufferDesc.size = 64u * 1024u;
    bufferDesc.usage = NLS::Render::BufferUsageFlags::CopySrc | NLS::Render::BufferUsageFlags::CopyDst;
    bufferDesc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
    bufferDesc.debugName = "ResolvedVulkanSpanTestBuffer";
    fixture.source = fixture.device->CreateBuffer(bufferDesc);
    fixture.destination = fixture.device->CreateBuffer(bufferDesc);
    fixture.fence = fixture.device->CreateFence("ResolvedVulkanSpanTestFence");
    if (fixture.source == nullptr || fixture.destination == nullptr || fixture.fence == nullptr)
        return nullptr;
    return fixtureStorage;
}

bool SubmitAndWait(VulkanFixture& fixture, const std::shared_ptr<NLS::Render::RHICommandBuffer>& commandBuffer)
{
    NLS::Render::RHISubmitDesc submit;
    submit.commandBuffers = {commandBuffer};
    submit.signalFence = fixture.fence;
    fixture.queue->Submit(submit);
    const bool waited = fixture.fence->Wait(10ull * 1000ull * 1000ull * 1000ull);
    fixture.fence->Reset();
    return waited;
}
}

TEST(VulkanResolvedGpuSpan, RealDeviceResolvesBracketedScopeDurations)
{
    auto fixtureStorage = MakeVulkanFixture();
    if (fixtureStorage == nullptr || fixtureStorage->device == nullptr)
        GTEST_SKIP() << "Vulkan device unavailable on this machine";

    Profiler::ResetForTesting();
    Profiler::SetEnabled(true);
    Profiler::RegisterThread("Render Thread", ProfilerThreadRole::Render);
    ResolvedProbeDestination probe;
    Registration registration(probe);

    const NLS::Render::RHIBufferCopyRegion copyRegion{0u, 0u, 64u * 1024u};

    // Availability-based pump: each frame fences before the next Begin, so
    // the previous frame's timestamp batch resolves at the next Begin.
    for (int frame = 0; frame < 5; ++frame)
    {
        auto commandBuffer = fixtureStorage->pool->CreateCommandBuffer("ResolvedVulkanSpanTestFrame");
        ASSERT_TRUE(commandBuffer != nullptr);
        commandBuffer->Begin();
        commandBuffer->BeginGpuProfileScope("ResolvedVulkanTestPass", __FUNCTION__);
        for (int copyIndex = 0; copyIndex < 200; ++copyIndex)
            commandBuffer->CopyBuffer(fixtureStorage->source, fixtureStorage->destination, copyRegion);
        commandBuffer->EndGpuProfileScope();
        commandBuffer->End();

        ASSERT_TRUE(SubmitAndWait(*fixtureStorage, commandBuffer));
    }

    Profiler::UnregisterDestination(probe);
    Profiler::ResetForTesting();

    std::vector<NLS::Base::ProfilerResolvedGpuSpan> mine;
    for (const auto& span : probe.resolved)
    {
        if (span.name == "ResolvedVulkanTestPass")
            mine.push_back(span);
    }
    ASSERT_FALSE(mine.empty());
    int64_t totalDurationUs = 0;
    bool sawPositiveDuration = false;
    for (const auto& span : mine)
    {
        EXPECT_GE(span.endUs, span.startUs);
        totalDurationUs += span.endUs - span.startUs;
        sawPositiveDuration = sawPositiveDuration || span.endUs > span.startUs;
    }
    EXPECT_TRUE(sawPositiveDuration);
    EXPECT_GT(totalDurationUs, 0);
}
