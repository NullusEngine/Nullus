#include <gtest/gtest.h>

#if defined(_WIN32)
#include <chrono>
#include <vector>

#include "Profiling/Profiler.h"
#include <wrl/client.h>
#include <d3d12.h>
#include "Rendering/RHI/Backends/RHIDeviceFactory.h"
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

    void BeginGpuScope(const ProfilerGpuScopeEvent& event) override
    {
        started.push_back(event.name);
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

    std::vector<std::string> started;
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
}

struct Dx12Fixture
{
    std::shared_ptr<NLS::Render::RHIDevice> device;
    std::shared_ptr<NLS::Render::RHIQueue> queue;
    std::shared_ptr<NLS::Render::RHICommandPool> pool;
    std::shared_ptr<NLS::Render::RHIBuffer> source;
    std::shared_ptr<NLS::Render::RHIBuffer> destination;
    std::shared_ptr<NLS::Render::RHIFence> fence;
};

Dx12Fixture MakeDx12Fixture()
{
    Dx12Fixture fixture;
    NLS::Render::DriverSettings settings;
    settings.graphicsBackend = NLS::Render::EGraphicsBackend::DX12;
    settings.debugMode = true;
    fixture.device = NLS::Render::CreateRhiDevice(settings);
    if (fixture.device == nullptr || !fixture.device->IsBackendReady())
        return {};
    fixture.queue = fixture.device->GetQueue(NLS::Render::QueueType::Graphics);
    fixture.pool = fixture.device->CreateCommandPool(NLS::Render::QueueType::Graphics, "ResolvedGpuSpanTest");
    if (fixture.queue == nullptr || fixture.pool == nullptr)
        return {};

    NLS::Render::RHIBufferDesc bufferDesc;
    bufferDesc.size = 64u * 1024u;
    bufferDesc.usage = NLS::Render::BufferUsageFlags::CopySrc | NLS::Render::BufferUsageFlags::CopyDst;
    bufferDesc.memoryUsage = NLS::Render::MemoryUsage::GPUOnly;
    bufferDesc.debugName = "ResolvedGpuSpanTestBuffer";
    fixture.source = fixture.device->CreateBuffer(bufferDesc);
    fixture.destination = fixture.device->CreateBuffer(bufferDesc);
    fixture.fence = fixture.device->CreateFence("ResolvedGpuSpanTestFence");
    if (fixture.source == nullptr || fixture.destination == nullptr || fixture.fence == nullptr)
        return {};
    return fixture;
}

std::string DrainDx12Messages(Dx12Fixture& fixture)
{
    std::string text;
    auto* device = static_cast<ID3D12Device*>(fixture.device->GetNativeDeviceInfo().device);
    if (device == nullptr)
        return text;
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> infoQueue;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&infoQueue))))
        return text;
    const UINT64 count = infoQueue->GetNumStoredMessages();
    for (UINT64 index = 0u; index < count; ++index)
    {
        SIZE_T length = 0u;
        infoQueue->GetMessage(static_cast<UINT>(index), nullptr, &length);
        if (length == 0u)
            continue;
        std::vector<char> buffer(length);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(buffer.data());
        if (SUCCEEDED(infoQueue->GetMessage(static_cast<UINT>(index), message, &length)) && message->pDescription != nullptr &&
            message->Severity == D3D12_MESSAGE_SEVERITY_ERROR)
            text += std::string(message->pDescription) + "\n";
    }
    infoQueue->ClearStoredMessages();
    return text;
}

bool SubmitAndWait(Dx12Fixture& fixture, const std::shared_ptr<NLS::Render::RHICommandBuffer>& commandBuffer)
{
    NLS::Render::RHISubmitDesc submit;
    submit.commandBuffers = {commandBuffer};
    submit.signalFence = fixture.fence;
    fixture.queue->Submit(submit);
    const bool waited = fixture.fence->Wait(10ull * 1000ull * 1000ull * 1000ull);
    fixture.fence->Reset();
    return waited;
}

TEST(DX12ResolvedGpuSpan, EmptyScopeClosesAndSubmits)
{
    auto fixture = MakeDx12Fixture();
    ASSERT_TRUE(fixture.device != nullptr);
    Profiler::SetEnabled(true);

    auto commandBuffer = fixture.pool->CreateCommandBuffer("EmptyScopeFrame");
    ASSERT_TRUE(commandBuffer != nullptr);
    commandBuffer->Begin();
    commandBuffer->BeginGpuProfileScope("EmptyPass", __FUNCTION__);
    commandBuffer->EndGpuProfileScope();
    commandBuffer->End();
    EXPECT_TRUE(SubmitAndWait(fixture, commandBuffer));
    Profiler::ResetForTesting();
}

TEST(DX12ResolvedGpuSpan, BundleLeavesTimestampResolutionToTheDirectList)
{
    auto fixture = MakeDx12Fixture();
    ASSERT_NE(fixture.device, nullptr);
    Profiler::ResetForTesting();
    Profiler::SetEnabled(true);
    ResolvedProbeDestination probe;
    Registration registration(probe);

    auto first = fixture.pool->CreateCommandBuffer("TimestampProducer");
    ASSERT_NE(first, nullptr);
    first->Begin();
    first->BeginGpuProfileScope("DirectPass", __FUNCTION__);
    first->EndGpuProfileScope();
    first->End();
    ASSERT_TRUE(SubmitAndWait(fixture, first));

    auto bundle = fixture.pool->CreateChildCommandBuffer("ChildBundle");
    ASSERT_NE(bundle, nullptr);
    ASSERT_TRUE(bundle->IsChildCommandBuffer());
    bundle->Begin();
    bundle->BeginGpuProfileScope("BundlePass", __FUNCTION__);
    bundle->EndGpuProfileScope();
    bundle->End();
    auto parent = fixture.pool->CreateCommandBuffer("Parent");
    ASSERT_NE(parent, nullptr);
    parent->Begin();
    parent->BeginGpuProfileScope("ParentPass", __FUNCTION__);
    ASSERT_TRUE(parent->ExecuteChildCommandBuffer(bundle).Succeeded());
    parent->EndGpuProfileScope();
    parent->End();
    ASSERT_TRUE(SubmitAndWait(fixture, parent));
    EXPECT_TRUE(DrainDx12Messages(fixture).empty());
    EXPECT_EQ(probe.started, (std::vector<std::string>{"DirectPass", "ParentPass"}));
    Profiler::ResetForTesting();
}

TEST(DX12ResolvedGpuSpan, CopiesWithoutScopeSubmit)
{
    auto fixture = MakeDx12Fixture();
    ASSERT_TRUE(fixture.device != nullptr);
    Profiler::SetEnabled(true);

    auto commandBuffer = fixture.pool->CreateCommandBuffer("CopyOnlyFrame");
    ASSERT_TRUE(commandBuffer != nullptr);
    commandBuffer->Begin();
    const NLS::Render::RHIBufferCopyRegion copyRegion{0u, 0u, 64u * 1024u};
    for (int copyIndex = 0; copyIndex < 200; ++copyIndex)
        commandBuffer->CopyBuffer(fixture.source, fixture.destination, copyRegion);
    commandBuffer->End();
    EXPECT_TRUE(SubmitAndWait(fixture, commandBuffer));
    Profiler::ResetForTesting();
}

TEST(DX12ResolvedGpuSpan, RealDeviceResolvesBracketedScopeDurations)
{
    Profiler::ResetForTesting();
    Profiler::SetEnabled(true);
    Profiler::RegisterThread("Render Thread", ProfilerThreadRole::Render);
    ResolvedProbeDestination probe;
    Registration registration(probe);

    auto fixture = MakeDx12Fixture();
    ASSERT_TRUE(fixture.device != nullptr);

    const NLS::Render::RHIBufferCopyRegion copyRegion{0u, 0u, 64u * 1024u};

    // The resolver is a two-submission pipeline: frame N brackets queries,
    // frame N+1 records ResolveQueryData + fence signal, frame N+2 reads.
    for (int frame = 0; frame < 5; ++frame)
    {
        auto commandBuffer = fixture.pool->CreateCommandBuffer("ResolvedGpuSpanTestFrame");
        ASSERT_TRUE(commandBuffer != nullptr);
        commandBuffer->Begin();
        commandBuffer->BeginGpuProfileScope("ResolvedTestPass", __FUNCTION__);
        for (int copyIndex = 0; copyIndex < 200; ++copyIndex)
            commandBuffer->CopyBuffer(fixture.source, fixture.destination, copyRegion);
        commandBuffer->EndGpuProfileScope();
        commandBuffer->End();
        const std::string dx12Messages = DrainDx12Messages(fixture);
        ASSERT_TRUE(dx12Messages.empty()) << dx12Messages;

        ASSERT_TRUE(SubmitAndWait(fixture, commandBuffer));
    }

    Profiler::UnregisterDestination(probe);
    Profiler::ResetForTesting();

    ASSERT_FALSE(probe.resolved.empty());
    int64_t totalDurationUs = 0;
    bool sawPositiveDuration = false;
    for (const auto& span : probe.resolved)
    {
        EXPECT_EQ(span.name, "ResolvedTestPass");
        EXPECT_GE(span.endUs, span.startUs);
        totalDurationUs += span.endUs - span.startUs;
        sawPositiveDuration = sawPositiveDuration || span.endUs > span.startUs;
    }
    EXPECT_TRUE(sawPositiveDuration);
    EXPECT_GT(totalDurationUs, 0);
}
#else
TEST(DX12ResolvedGpuSpan, RealDeviceResolvesBracketedScopeDurations)
{
    GTEST_SKIP() << "DX12 acceptance runs on Windows";
}
#endif
