#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Core/ResourceManagement/TextureManager.h"
#include "Core/TransientPoolCounters.h"
#include "Jobs/JobSystem.h"
#include "Object/Object.h"
#include "Profiling/AllocationTracker.h"
#include "Profiling/CrtAllocHook.h"
#include "Profiling/ProfilerCallStack.h"
#include "Profiling/UnifiedMemory.h"
#include "Rendering/RHI/Utils/DescriptorAllocator/DescriptorAllocator.h"
#include "TaskGraph/TaskGraph.h"
#include "Panels/ProfilerModuleRegistry.h"
#include "Rendering/FrameGraph/TransientResourcePool.h"
#include "Panels/ProfilerPanel.h"
#include <UI/Controls/Label.h>
#include "Profiling/Profiler.h"
#include "Profiling/ProfilerFrameAnalysis.h"
#include "Profiling/ProfilerScope.h"

namespace
{
using namespace NLS::Base;

struct RecordedBegin
{
    std::string name;
    int64_t timestampUs = 0;
    ProfilerThreadRole role = ProfilerThreadRole::Unknown;
};

class ProbeDestination final : public IProfilerDestination
{
public:
    explicit ProbeDestination(const ProfilerCapabilityFlags capabilities)
        : m_capabilities(capabilities)
    {
    }

    void BeginScope(const ProfilerScopeEvent& event) override
    {
        // Job workers and the main thread dispatch scopes concurrently.
        std::lock_guard lock(m_mutex);
        begins.push_back({event.name, event.timestampUs, event.threadRole});
        stacks.push_back(event.callStack);
    }

    void EndScope(const ProfilerScopeEvent&) override
    {
    }

    void OnCounters(const std::vector<ProfilerCounterSample>& counters) override
    {
        std::lock_guard lock(m_mutex);
        received.insert(received.end(), counters.begin(), counters.end());
    }

    void OnResolvedGpuSpan(const ProfilerResolvedGpuSpan& span) override
    {
        std::lock_guard lock(m_mutex);
        resolved.push_back(span);
    }

    void OnFlowEvent(const ProfilerFlowSample& flow) override
    {
        std::lock_guard lock(m_mutex);
        flows.push_back(flow);
    }

    ProfilerDestinationState GetState() const override
    {
        ProfilerDestinationState state;
        state.id = ProfilerDestinationId::Test;
        state.enabled = true;
        state.availability = ProfilerAvailability::Available;
        state.capabilities = m_capabilities;
        return state;
    }

    std::vector<RecordedBegin> begins;
    std::vector<std::vector<ProfilerStackFrame>> stacks;
    std::vector<ProfilerCounterSample> received;
    std::vector<ProfilerResolvedGpuSpan> resolved;
    std::vector<ProfilerFlowSample> flows;

private:
    ProfilerCapabilityFlags m_capabilities;
    std::mutex m_mutex;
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

class ProfilerCounterTest : public testing::Test
{
protected:
    void SetUp() override
    {
        Profiler::ResetForTesting();
    }

    void TearDown() override
    {
        Profiler::ResetForTesting();
    }
};
}

TEST_F(ProfilerCounterTest, ScopeEventCarriesFacadeTimestampAndDeclaredRole)
{
    ProbeDestination destination(ProfilerCapability_CPUScopes);
    Registration registration(destination);
    Profiler::SetEnabled(true);
    Profiler::RegisterThread("Main Thread", ProfilerThreadRole::Main);

    {
        ProfilerScope scope("Timed Block", __FUNCTION__);
    }

    ASSERT_EQ(destination.begins.size(), 1u);
    EXPECT_GT(destination.begins[0].timestampUs, 0);
    EXPECT_EQ(destination.begins[0].role, ProfilerThreadRole::Main);
}

TEST_F(ProfilerCounterTest, UnregisteredThreadRoleStaysUnknownAndTimestampIsMonotonic)
{
    ProbeDestination destination(ProfilerCapability_CPUScopes);
    Registration registration(destination);
    Profiler::SetEnabled(true);

    {
        ProfilerScope scope("First", __FUNCTION__);
    }
    {
        ProfilerScope scope("Second", __FUNCTION__);
    }

    ASSERT_EQ(destination.begins.size(), 2u);
    EXPECT_GT(destination.begins[1].timestampUs, destination.begins[0].timestampUs);
}

TEST_F(ProfilerCounterTest, CountersOnlyReachDestinationsDeclaringTheCapability)
{
    ProbeDestination withoutCounters(ProfilerCapability_CPUScopes);
    ProbeDestination withCounters(ProfilerCapability_CPUScopes | ProfilerCapability_Counters);
    Registration first(withoutCounters);
    Registration second(withCounters);
    Profiler::SetEnabled(true);

    Profiler::SubmitCounter("Batches Count", "Render", 42.0);

    EXPECT_TRUE(withoutCounters.received.empty());
    ASSERT_EQ(withCounters.received.size(), 1u);
    EXPECT_EQ(withCounters.received[0].name, "Batches Count");
    EXPECT_EQ(withCounters.received[0].category, "Render");
    EXPECT_DOUBLE_EQ(withCounters.received[0].value, 42.0);
}

TEST_F(ProfilerCounterTest, CounterWithoutAcceptingDestinationCountsAsDropped)
{
    Profiler::SetEnabled(true);
    const uint64_t droppedBefore = Profiler::GetSessionStats().droppedEventCount;

    Profiler::SubmitCounter("Orphan", "", 1.0);

    EXPECT_EQ(Profiler::GetSessionStats().droppedEventCount, droppedBefore + 1u);
}

TEST_F(ProfilerCounterTest, ThreadRoleClassificationFallsBackToNameHeuristics)
{
    EXPECT_EQ(ClassifyProfilerThreadRole("Main Thread"), ProfilerThreadRole::Main);
    EXPECT_EQ(ClassifyProfilerThreadRole("Render Thread"), ProfilerThreadRole::Render);
    EXPECT_EQ(ClassifyProfilerThreadRole("RHI Thread"), ProfilerThreadRole::Render);
    EXPECT_EQ(ClassifyProfilerThreadRole("Job Worker 3"), ProfilerThreadRole::Job);
    EXPECT_EQ(ClassifyProfilerThreadRole("Model Import Worker 1"), ProfilerThreadRole::Loading);
    EXPECT_EQ(ClassifyProfilerThreadRole("Thread 12345"), ProfilerThreadRole::Unknown);
    EXPECT_EQ(ClassifyProfilerThreadRole(""), ProfilerThreadRole::Unknown);
    EXPECT_STREQ(ProfilerThreadRoleName(ProfilerThreadRole::Render), "Render Thread");
}

TEST(ProfilerPanelCounterTest, PanelSealsCountersIntoTheSelectedFrame)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);

    panel.OnCounters({{"Batches Count", "Render", 42.0}, {"Triangles Count", "Render", 1000.0}});
    panel.OnCounters({{"Batches Count", "Render", 43.0}});

    NLS::Base::ProfilerScopeEvent event;
    event.name = "Outer";
    event.sourceFunction = "Outer";
    event.threadName = "Main Thread";
    event.threadRole = NLS::Base::ProfilerThreadRole::Main;
    event.timestampUs = 1000;
    event.active = true;
    panel.BeginScope(event);
    panel.EndScope(event);
    panel.BeginProfilerFrame();

    ASSERT_EQ(panel.GetRetainedFrameCount(), 1u);
    const auto counters = panel.GetSelectedFrameCounters();
    ASSERT_EQ(counters.size(), 2u);
    // A repeated counter in the same frame replaces the earlier value.
    EXPECT_DOUBLE_EQ(counters[0].value, 43.0);
    EXPECT_DOUBLE_EQ(counters[1].value, 1000.0);

    EXPECT_NE(panel.GetState().capabilities & NLS::Base::ProfilerCapability_Counters, 0u);
}

TEST(ProfilerPanelCounterTest, GpuScopesAreSealedIntoTheSelectedFrame)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);

    NLS::Base::ProfilerGpuScopeEvent event;
    event.name = "ScenePass";
    event.sourceFunction = "ScenePass";
    event.threadName = "Render Thread";
    event.threadRole = NLS::Base::ProfilerThreadRole::Render;
    event.timestampUs = 5000;
    event.active = true;
    panel.BeginGpuScope(event);
    panel.EndGpuScope(event);
    panel.BeginProfilerFrame();

    EXPECT_EQ(panel.GetRetainedFrameCount(), 1u);
    EXPECT_EQ(panel.GetSelectedFrameGpuSpanCount(), 1u);
    EXPECT_NE(panel.GetState().capabilities & NLS::Base::ProfilerCapability_GPUScopes, 0u);
}

TEST_F(ProfilerCounterTest, ResolvedGpuSpanRequiresGpuCapability)
{
    ProbeDestination withoutGpu(ProfilerCapability_CPUScopes);
    ProbeDestination withGpu(ProfilerCapability_GPUScopes);
    Registration first(withoutGpu);
    Registration second(withGpu);
    Profiler::SetEnabled(true);

    ProfilerResolvedGpuSpan span;
    span.name = "ScenePass";
    span.threadName = "Render Thread";
    span.startUs = 1000;
    span.endUs = 4500;
    Profiler::SubmitResolvedGpuSpan(span);

    EXPECT_TRUE(withoutGpu.resolved.empty());
    ASSERT_EQ(withGpu.resolved.size(), 1u);
    EXPECT_EQ(withGpu.resolved[0].name, "ScenePass");
    EXPECT_EQ(withGpu.resolved[0].endUs - withGpu.resolved[0].startUs, 3500);
}

TEST(ProfilerPanelCounterTest, ResolvedGpuSpansSealIntoSelectedFrame)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);

    NLS::Base::ProfilerResolvedGpuSpan span;
    span.name = "ShadowPass";
    span.threadName = "Render Thread";
    span.startUs = 2000;
    span.endUs = 9000;
    panel.OnResolvedGpuSpan(span);
    panel.BeginProfilerFrame();

    EXPECT_EQ(panel.GetRetainedFrameCount(), 1u);
    EXPECT_EQ(panel.GetSelectedFrameResolvedGpuSpanCount(), 1u);
    EXPECT_EQ(panel.GetSelectedFrameGpuSpanCount(), 0u);
}

TEST(ProfilerPanelCounterTest, DisabledGpuModuleShowsDisabledView)
{
    auto& registry = NLS::Editor::ProfilerModuleRegistry::Instance();
    registry.ResetForTesting();
    registry.SetEnabled("gpu", false);

    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    NLS::Base::ProfilerScopeEvent event;
    event.name = "Outer";
    event.sourceFunction = "Outer";
    event.threadName = "Main Thread";
    event.active = true;
    panel.BeginScope(event);
    panel.EndScope(event);
    panel.BeginProfilerFrame();
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::GpuUsage);

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> texts;
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        if (const auto* label = dynamic_cast<const NLS::UI::Label*>(&element))
            texts.push_back(label->GetText());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "module-disabled"), names.end());

    registry.ResetForTesting();
}

TEST(ProfilerPanelCounterTest, DynamicRenderingModuleChartsCounters)
{
    NLS::Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"Batches Count", "Render", 42.0}, {"Triangles Count", "Render", 1000.0}});
    NLS::Base::ProfilerScopeEvent event;
    event.name = "Outer";
    event.sourceFunction = "Outer";
    event.threadName = "Main Thread";
    event.active = true;
    panel.BeginScope(event);
    panel.EndScope(event);
    panel.BeginProfilerFrame();

    panel.ActivateModule("rendering");
    EXPECT_EQ(panel.GetViewMode(), NLS::Editor::ProfilerPanel::ViewMode::DynamicCounters);

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> texts;
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "dynamic-chart"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "dynamic/counter/Batches Count"), names.end());
}

TEST(ProfilerPanelCounterTest, MemoryModuleChartsMemoryCounters)
{
    NLS::Editor::ProfilerModuleRegistry::Instance().ResetForTesting();
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"Working Set", "Memory", 104857600.0}, {"Private Bytes", "Memory", 52428800.0}});
    NLS::Base::ProfilerScopeEvent event;
    event.name = "Outer";
    event.sourceFunction = "Outer";
    event.threadName = "Main Thread";
    event.active = true;
    panel.BeginScope(event);
    panel.EndScope(event);
    panel.BeginProfilerFrame();

    panel.ActivateModule("memory");
    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "dynamic-chart"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "dynamic/counter/Working Set"), names.end());
}

TEST_F(ProfilerCounterTest, FlowDispatchRequiresCpuCapabilityAndStampsTime)
{
    ProbeDestination withoutCpu(ProfilerCapability_Counters);
    ProbeDestination withCpu(ProfilerCapability_CPUScopes);
    Registration first(withoutCpu);
    Registration second(withCpu);
    Profiler::SetEnabled(true);
    Profiler::RegisterThread("Job Worker 1", ProfilerThreadRole::Job);

    EXPECT_EQ(Profiler::CurrentThreadName(), "Job Worker 1");
    Profiler::SubmitFlowEvent("JobComplete", "Job Worker 1", "Main Thread");

    EXPECT_TRUE(withoutCpu.flows.empty());
    ASSERT_EQ(withCpu.flows.size(), 1u);
    EXPECT_EQ(withCpu.flows[0].name, "JobComplete");
    EXPECT_EQ(withCpu.flows[0].fromThread, "Job Worker 1");
    EXPECT_EQ(withCpu.flows[0].toThread, "Main Thread");
    EXPECT_GT(withCpu.flows[0].timestampUs, 0);
}

TEST_F(ProfilerCounterTest, TransientPoolCountersSubmitRenderingSeries)
{
    ProbeDestination destination(ProfilerCapability_Counters);
    Registration registration(destination);
    Profiler::SetEnabled(true);

    NLS::Render::TransientResourcePoolStats stats;
    stats.cachedTextureBytes = 4096u;
    stats.cachedBufferBytes = 2048u;
    stats.createdTextureCount = 10u;
    stats.reuseTextureCount = 30u;
    stats.createdBufferCount = 12u;
    stats.reuseBufferCount = 4u;

    NLS::Editor::SubmitTransientPoolCounters(stats);

    ASSERT_EQ(destination.received.size(), 6u);
    const auto valueOf = [&destination](const std::string& name) {
        for (const auto& sample : destination.received)
        {
            EXPECT_EQ(sample.category, "Rendering");
            if (sample.name == name)
                return sample.value;
        }
        return -1.0;
    };
    EXPECT_EQ(valueOf("Transient Cached Texture Bytes"), 4096.0);
    EXPECT_EQ(valueOf("Transient Cached Buffer Bytes"), 2048.0);
    EXPECT_EQ(valueOf("Transient Texture Reuses"), 30.0);
    EXPECT_EQ(valueOf("Transient Buffer Reuses"), 4.0);
    EXPECT_DOUBLE_EQ(valueOf("Transient Texture Reuse Ratio"), 0.75);
    EXPECT_DOUBLE_EQ(valueOf("Transient Buffer Reuse Ratio"), 0.25);
}

TEST_F(ProfilerCounterTest, AllocationTrackerManualSnapshotAndDiff)
{
    AllocationTracker::ResetForTesting();
    void* first = ::operator new(128);
    void* second = ::operator new(256);
    AllocationTracker::TrackAllocation(first, 128, AllocationCategory::Engine, "manual-a");
    AllocationTracker::TrackAllocation(second, 256, AllocationCategory::Rendering, "manual-b");

    const auto before = AllocationTracker::CaptureSnapshot();
    EXPECT_EQ(before.liveBytes, 384u);
    EXPECT_EQ(before.liveAllocations, 2u);
    EXPECT_EQ(before.categoryBytes[static_cast<size_t>(AllocationCategory::Engine)], 128u);
    EXPECT_EQ(before.categoryBytes[static_cast<size_t>(AllocationCategory::Rendering)], 256u);
    ASSERT_EQ(before.records.size(), 2u);

    AllocationTracker::TrackDeallocation(first);
    AllocationTracker::TrackDeallocation(second);
    void* third = ::operator new(64);
    AllocationTracker::TrackAllocation(third, 64, AllocationCategory::Engine, "manual-c");
    const auto after = AllocationTracker::CaptureSnapshot();

    const auto diff = AllocationTracker::DiffSnapshots(before, after);
    EXPECT_EQ(diff.liveBytesDelta, 64 - 384);
    EXPECT_EQ(diff.newBytes, 64u);
    EXPECT_EQ(diff.freedBytes, 384u);
    ASSERT_EQ(diff.newRecords.size(), 1u);
    EXPECT_EQ(diff.newRecords[0].tag, "manual-c");
    ASSERT_EQ(diff.freedRecords.size(), 2u);
    // Freed records are sorted by size descending.
    EXPECT_EQ(diff.freedRecords[0].tag, "manual-b");
    EXPECT_EQ(diff.freedRecords[1].tag, "manual-a");
    ASSERT_EQ(diff.categories.size(), 2u);

    AllocationTracker::TrackDeallocation(third);
    ::operator delete(first);
    ::operator delete(second);
    ::operator delete(third);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, TrackingAllocatorVectorReportsCategoryBytes)
{
    AllocationTracker::ResetForTesting();
    const auto baseline = AllocationTracker::CaptureSnapshot().liveBytes;
    {
        std::vector<int, TrackingAllocator<int, AllocationCategory::Engine>> values(64);
        const auto during = AllocationTracker::CaptureSnapshot();
        EXPECT_GE(during.liveBytes, baseline + 64u * sizeof(int));
        EXPECT_GT(during.categoryBytes[static_cast<size_t>(AllocationCategory::Engine)], 0u);
        bool sawIntTag = false;
        for (const auto& record : during.records)
        {
            if (record.category == AllocationCategory::Engine &&
                record.tag.find("int") != std::string::npos)
                sawIntTag = true;
        }
        EXPECT_TRUE(sawIntTag);
    }
    EXPECT_EQ(AllocationTracker::CaptureSnapshot().liveBytes, baseline);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, UnifiedAllocFreeStatsAndTracker)
{
    AllocationTracker::ResetForTesting();
    UnifiedMemory::ResetStatsForTesting();

    void* block = UnifiedMemory::Allocate(100, AllocationCategory::Engine, "unified-probe");
    ASSERT_NE(block, nullptr);
    const auto during = UnifiedMemory::GetStats(AllocationCategory::Engine);
    EXPECT_EQ(during.liveBytes, 100u);
    EXPECT_EQ(during.liveAllocations, 1u);
    EXPECT_GE(during.peakBytes, 100u);

    const auto snapshot = AllocationTracker::CaptureSnapshot();
    EXPECT_EQ(snapshot.categoryBytes[static_cast<size_t>(AllocationCategory::Engine)], 100u);
    bool sawTag = false;
    for (const auto& record : snapshot.records)
        sawTag = sawTag || record.tag == "unified-probe";
    EXPECT_TRUE(sawTag);

    UnifiedMemory::Deallocate(block);
    const auto after = UnifiedMemory::GetStats(AllocationCategory::Engine);
    EXPECT_EQ(after.liveBytes, 0u);
    EXPECT_EQ(after.liveAllocations, 0u);
    EXPECT_EQ(after.totalFrees, 1u);
    EXPECT_EQ(AllocationTracker::CaptureSnapshot().liveBytes, 0u);
    UnifiedMemory::ResetStatsForTesting();
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, UnifiedAlignedAllocAndRealloc)
{
    AllocationTracker::ResetForTesting();
    UnifiedMemory::ResetStatsForTesting();

    void* aligned = UnifiedMemory::Allocate(32, AllocationCategory::UI, "aligned", 64u);
    ASSERT_NE(aligned, nullptr);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(aligned) % 64u, 0u);
    UnifiedMemory::Deallocate(aligned);

    auto* bytes = static_cast<unsigned char*>(UnifiedMemory::Allocate(16, AllocationCategory::Physics, "grow"));
    ASSERT_NE(bytes, nullptr);
    for (int index = 0; index < 16; ++index)
        bytes[index] = static_cast<unsigned char>(index + 1);
    auto* grown = static_cast<unsigned char*>(UnifiedMemory::Reallocate(bytes, 64));
    ASSERT_NE(grown, nullptr);
    for (int index = 0; index < 16; ++index)
        EXPECT_EQ(grown[index], static_cast<unsigned char>(index + 1));
    EXPECT_EQ(UnifiedMemory::GetStats(AllocationCategory::Physics).liveBytes, 64u);
    UnifiedMemory::Deallocate(grown);
    UnifiedMemory::ResetStatsForTesting();
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, UnifiedMemoryPoolReusesFreedBlocks)
{
    UnifiedMemory::ResetStatsForTesting();
    void* first = UnifiedMemory::Allocate(48, AllocationCategory::Engine, "pool-probe");
    ASSERT_NE(first, nullptr);
    UnifiedMemory::Deallocate(first);

    void* second = UnifiedMemory::Allocate(48, AllocationCategory::Engine, "pool-probe");
    EXPECT_EQ(second, first);

    void* third = UnifiedMemory::Allocate(128, AllocationCategory::Engine, "pool-probe");
    EXPECT_NE(third, first);
    UnifiedMemory::Deallocate(second);
    UnifiedMemory::Deallocate(third);
    UnifiedMemory::ResetStatsForTesting();
}

TEST_F(ProfilerCounterTest, WriteCoverageReportEmitsUnknownShareAndSites)
{
    AllocationTracker::ResetForTesting();
    void* block = ::operator new(2048);
    AllocationTracker::TrackAllocation(block, 2048, AllocationCategory::Unknown, "coverage-probe");

    const auto path = std::filesystem::temp_directory_path() / "nullus-coverage-report.txt";
    ASSERT_TRUE(AllocationTracker::WriteCoverageReport(path.string()));
    std::string content;
    {
        std::ifstream input(path);
        ASSERT_TRUE(input.good());
        content.assign(
            std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    EXPECT_NE(content.find("unknownSharePercent="), std::string::npos);
    EXPECT_NE(content.find("Unknown 2048"), std::string::npos);
    EXPECT_NE(content.find("coverage-probe"), std::string::npos);

    AllocationTracker::TrackDeallocation(block);
    ::operator delete(block);
    std::filesystem::remove(path);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, FrameArenaChunksTrackedAndReset)
{
    AllocationTracker::ResetForTesting();
    UnifiedMemory::ResetStatsForTesting();
    const size_t baselineBytes = AllocationTracker::CaptureSnapshot().liveBytes;
    {
        FrameArena arena(AllocationCategory::Rendering, "frame-arena");
        void* first = arena.Allocate(128);
        void* second = arena.Allocate(256, 64u);
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        EXPECT_EQ(reinterpret_cast<uintptr_t>(second) % 64u, 0u);
        EXPECT_GT(arena.UsedBytes(), 0u);
        EXPECT_EQ(arena.ChunkCount(), 1u);

        const auto during = AllocationTracker::CaptureSnapshot();
        EXPECT_GT(during.categoryBytes[static_cast<size_t>(AllocationCategory::Rendering)], 0u);

        arena.Reset();
        EXPECT_EQ(arena.UsedBytes(), 0u);
        EXPECT_EQ(arena.ChunkCount(), 1u);
        void* reused = arena.Allocate(64);
        EXPECT_EQ(reused, first);
    }
    EXPECT_EQ(AllocationTracker::CaptureSnapshot().liveBytes, baselineBytes);
    UnifiedMemory::ResetStatsForTesting();
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, JobGroupAllocationsAppearInTrackerSnapshot)
{
    AllocationTracker::ResetForTesting();
    JobSystemConfig config;
    config.workerCount = 1u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(InitializeJobSystem(config));
    struct JobSystemGuard
    {
        ~JobSystemGuard()
        {
            ShutdownJobSystem();
#if defined(NLS_ENABLE_TEST_HOOKS)
            ResetJobSystemForTesting();
#endif
        }
    } jobSystemGuard;

    struct BlockerData
    {
        std::atomic<int>* started = nullptr;
        std::atomic<bool>* release = nullptr;
    };
    const auto blockerJob = [](void* userData) {
        auto* data = static_cast<BlockerData*>(userData);
        data->started->fetch_add(1, std::memory_order_acq_rel);
        while (!data->release->load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    };
    const auto noopJob = [](void*) {};

    std::atomic<int> blockersStarted = 0;
    std::atomic<bool> blockersRelease = false;
    BlockerData blockerData{&blockersStarted, &blockersRelease};
    JobScheduleDesc blockerDesc;
    blockerDesc.function = blockerJob;
    blockerDesc.userData = &blockerData;
    blockerDesc.debugName = "TrackerBlocker";
    auto blocker = ScheduleJob(blockerDesc);
    ASSERT_NE(blocker.id, 0u);
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (blockersStarted.load(std::memory_order_acquire) < 1 &&
            std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_EQ(blockersStarted.load(std::memory_order_acquire), 1);

    // The group-internal jobs array lives in tracked memory while pending.
    std::vector<JobScheduleDesc> groupJobs(8);
    for (auto& job : groupJobs)
    {
        job.function = noopJob;
        job.debugName = "TrackerGroupJob";
    }
    JobHandle group = ScheduleDifferentJobsConcurrent(groupJobs.data(), groupJobs.size(), blocker);
    ASSERT_NE(group.id, 0u);

    const auto during = AllocationTracker::CaptureSnapshot();
    EXPECT_GT(during.categoryBytes[static_cast<size_t>(AllocationCategory::Jobs)], 0u);
    EXPECT_GT(during.categoryCounts[static_cast<size_t>(AllocationCategory::Jobs)], 0u);

    blockersRelease.store(true, std::memory_order_release);
    Complete(group);
    Complete(blocker);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, TaskGraphBatchAllocationsAppearInTrackerSnapshot)
{
    AllocationTracker::ResetForTesting();
    {
        TaskGraphBatch batch;
        TaskDesc first;
        first.function = [] {};
        first.debugName = "TrackerNodeA";
        TaskDesc second;
        second.function = [] {};
        second.debugName = "TrackerNodeB";
        const auto firstId = batch.Add(first);
        const auto secondId = batch.Add(second);
        ASSERT_TRUE(batch.DependsOn(secondId, firstId));

        const auto during = AllocationTracker::CaptureSnapshot();
        EXPECT_GT(during.categoryBytes[static_cast<size_t>(AllocationCategory::Jobs)], 0u);
    }
    EXPECT_EQ(
        AllocationTracker::CaptureSnapshot().categoryBytes[static_cast<size_t>(AllocationCategory::Jobs)],
        0u);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, DescriptorRangeAllocatorFreeRangesTracked)
{
    AllocationTracker::ResetForTesting();
    const auto rendering = static_cast<size_t>(AllocationCategory::Rendering);
    {
        NLS::Render::DescriptorRangeAllocatorDesc desc;
        desc.persistentCapacity = 1024u;
        desc.debugName = "TrackedDescriptorPool";
        NLS::Render::DescriptorRangeAllocator allocator(desc);

        NLS::Render::DescriptorAllocationRequest request;
        request.count = 16u;
        request.lifetime = NLS::Render::DescriptorAllocationLifetime::Persistent;
        const auto allocation = allocator.Allocate(request);
        ASSERT_TRUE(allocation.IsValid());
        const auto beforeRelease = AllocationTracker::GetLiveTotals();
        allocator.Release(allocation);
        const auto afterRelease = AllocationTracker::CaptureSnapshot();
        EXPECT_GT(afterRelease.categoryBytes[rendering], beforeRelease.categoryBytes[rendering]);
        EXPECT_EQ(AllocationTracker::GetLiveTotals().categoryBytes[rendering], afterRelease.categoryBytes[rendering]);
    }
    EXPECT_EQ(AllocationTracker::GetLiveTotals().categoryBytes[rendering], 0u);
    AllocationTracker::ResetForTesting();
}

#if defined(_DEBUG) && defined(_WIN32)
TEST_F(ProfilerCounterTest, CrtAllocHookRecordsSystemAllocations)
{
    AllocationTracker::ResetForTesting();
    ASSERT_TRUE(CrtAllocHook::Install());
    struct Guard
    {
        ~Guard() { CrtAllocHook::Uninstall(); }
    } guard;

    void* block = std::malloc(4919u);
    ASSERT_NE(block, nullptr);
    const auto during = AllocationTracker::CaptureSnapshot();
    bool found = false;
    for (const auto& record : during.records)
    {
        if (record.pointer == block && record.size == 4919u &&
            record.category == AllocationCategory::Unknown)
            found = true;
    }
    EXPECT_TRUE(found);

    std::free(block);
    const auto after = AllocationTracker::CaptureSnapshot();
    bool stillThere = false;
    for (const auto& record : after.records)
    {
        if (record.pointer == block && record.size == 4919u)
            stillThere = true;
    }
    EXPECT_FALSE(stillThere);
    AllocationTracker::ResetForTesting();
}
#endif

TEST_F(ProfilerCounterTest, TrackedObjectRegistrationRoundTrip)
{
    AllocationTracker::ResetForTesting();
    char storageA[32]{};
    char storageB[32]{};
    void* widgetA = storageA;
    void* widgetB = storageB;

    std::array<void*, 1u> references {widgetB};
    AllocationTracker::RegisterTrackedObject(
        widgetA, "Test::Widget", "widget-a", 123u, AllocationCategory::Rendering,
        references);

    const auto captured = AllocationTracker::CaptureTrackedObjects();
    ASSERT_EQ(captured.size(), 1u);
    EXPECT_EQ(captured[0].pointer, widgetA);
    EXPECT_EQ(captured[0].typeName, "Test::Widget");
    EXPECT_EQ(captured[0].name, "widget-a");
    EXPECT_EQ(captured[0].size, 123u);
    EXPECT_EQ(captured[0].category, AllocationCategory::Rendering);
    ASSERT_EQ(captured[0].references.size(), 1u);
    EXPECT_EQ(captured[0].references[0], widgetB);

    const std::vector<TrackedObjectRecord> empty;
    const auto added = AllocationTracker::DiffTrackedObjects(empty, captured);
    EXPECT_EQ(added.added.size(), 1u);
    EXPECT_TRUE(added.removed.empty());

    // Re-registering the same pointer replaces the record in place.
    AllocationTracker::RegisterTrackedObject(
        widgetA, "Test::Widget", "widget-a-renamed", 124u, AllocationCategory::Rendering);
    const auto replaced = AllocationTracker::CaptureTrackedObjects();
    ASSERT_EQ(replaced.size(), 1u);
    EXPECT_EQ(replaced[0].name, "widget-a-renamed");
    EXPECT_EQ(replaced[0].size, 124u);
    EXPECT_TRUE(replaced[0].references.empty());

    AllocationTracker::UnregisterTrackedObject(widgetA);
    EXPECT_TRUE(AllocationTracker::CaptureTrackedObjects().empty());
    const auto removed = AllocationTracker::DiffTrackedObjects(replaced, {});
    EXPECT_TRUE(removed.added.empty());
    ASSERT_EQ(removed.removed.size(), 1u);
    EXPECT_EQ(removed.removed[0].pointer, widgetA);

    // Unregistering twice / unknown pointers is a no-op.
    AllocationTracker::UnregisterTrackedObject(widgetA);
    AllocationTracker::UnregisterTrackedObject(nullptr);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, ObjectRegistryAdoptionTracksObjectsAndEngineMemory)
{
    AllocationTracker::ResetForTesting();
    const void* objectAddress = nullptr;
    {
        NLS::Object object;
        objectAddress = static_cast<const void*>(&object);
        const auto objects = AllocationTracker::CaptureTrackedObjects();
        bool found = false;
        for (const auto& record : objects)
        {
            if (record.pointer == objectAddress &&
                record.category == AllocationCategory::Engine)
                found = true;
        }
        EXPECT_TRUE(found);
        // Registry-internal containers route through the unified memory
        // system as Engine allocations while the object is alive.
        const auto snapshot = AllocationTracker::CaptureSnapshot();
        EXPECT_GT(
            snapshot.categoryBytes[static_cast<size_t>(AllocationCategory::Engine)], 0u);
    }
    const auto objects = AllocationTracker::CaptureTrackedObjects();
    bool stillThere = false;
    for (const auto& record : objects)
    {
        if (record.pointer == objectAddress)
            stillThere = true;
    }
    EXPECT_FALSE(stillThere);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, TextureManagerRegistrationAdoptsTrackedObjects)
{
    AllocationTracker::ResetForTesting();
    NLS::Core::TextureManager textureManager;
    auto texture = NLS::Render::Texture2D::WrapExternal(nullptr, 8u, 4u);
    void* texturePointer = texture.get();
    ASSERT_NE(texturePointer, nullptr);
    textureManager.RegisterResource("test/tracked.png", texture.release());

    const auto objects = AllocationTracker::CaptureTrackedObjects();
    bool found = false;
    for (const auto& record : objects)
    {
        if (record.pointer == texturePointer)
        {
            found = true;
            EXPECT_EQ(record.typeName, "Texture2D");
            EXPECT_EQ(record.name, "test/tracked.png");
            EXPECT_EQ(record.size, 128u); // 8x4 RGBA estimate (32 bpp fallback)
            EXPECT_EQ(record.category, AllocationCategory::Rendering);
        }
    }
    EXPECT_TRUE(found);

    textureManager.UnregisterResource("test/tracked.png");
    const auto after = AllocationTracker::CaptureTrackedObjects();
    bool stillThere = false;
    for (const auto& record : after)
    {
        if (record.pointer == texturePointer)
            stillThere = true;
    }
    EXPECT_FALSE(stillThere);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, SubmitAllocationCountersEmitsMemorySeries)
{
    AllocationTracker::ResetForTesting();
    ProbeDestination destination(ProfilerCapability_Counters);
    Registration registration(destination);
    Profiler::SetEnabled(true);

    void* block = ::operator new(512);
    AllocationTracker::TrackAllocation(block, 512, AllocationCategory::Physics, "counter-probe");
    AllocationTracker::SubmitAllocationCounters();

    bool sawLiveBytes = false;
    bool sawPhysics = false;
    for (const auto& sample : destination.received)
    {
        EXPECT_EQ(sample.category, "Memory");
        if (sample.name == "Tracked Live Bytes")
        {
            sawLiveBytes = true;
            EXPECT_EQ(sample.value, 512.0);
        }
        if (sample.name == "Tracked Physics Bytes")
        {
            sawPhysics = true;
            EXPECT_EQ(sample.value, 512.0);
        }
    }
    EXPECT_TRUE(sawLiveBytes);
    EXPECT_TRUE(sawPhysics);

    AllocationTracker::TrackDeallocation(block);
    ::operator delete(block);
    AllocationTracker::ResetForTesting();
}

TEST_F(ProfilerCounterTest, AllocationTotalsStayInSyncWhenARecordIsReplacedOrFreed)
{
    AllocationTracker::ResetForTesting();
    int block = 0;
    int untracked = 0;
    const auto physics = static_cast<size_t>(AllocationCategory::Physics);
    const auto rendering = static_cast<size_t>(AllocationCategory::Rendering);

    AllocationTracker::TrackAllocation(&block, 128, AllocationCategory::Physics, "initial");
    AllocationTracker::TrackAllocation(&block, 256, AllocationCategory::Rendering, "replacement");
    AllocationTracker::TrackDeallocation(&untracked);

    const auto totals = AllocationTracker::GetLiveTotals();
    EXPECT_EQ(totals.liveBytes, 256u);
    EXPECT_EQ(totals.liveAllocations, 1u);
    EXPECT_EQ(totals.categoryBytes[physics], 0u);
    EXPECT_EQ(totals.categoryCounts[physics], 0u);
    EXPECT_EQ(totals.categoryBytes[rendering], 256u);
    EXPECT_EQ(totals.categoryCounts[rendering], 1u);

    const auto snapshot = AllocationTracker::CaptureSnapshot();
    EXPECT_EQ(snapshot.liveBytes, totals.liveBytes);
    EXPECT_EQ(snapshot.categoryCounts, totals.categoryCounts);
    EXPECT_EQ(snapshot.records.size(), 1u);

    AllocationTracker::TrackDeallocation(&block);
    AllocationTracker::TrackDeallocation(&block);
    const auto freed = AllocationTracker::GetLiveTotals();
    EXPECT_EQ(freed.liveBytes, 0u);
    EXPECT_EQ(freed.liveAllocations, 0u);
    EXPECT_EQ(freed.categoryBytes[rendering], 0u);
    EXPECT_EQ(freed.categoryCounts[rendering], 0u);
    EXPECT_EQ(AllocationTracker::CaptureSnapshot().totalFrees, 1u);
    AllocationTracker::ResetForTesting();
}

#if defined(_MSC_VER)
__declspec(noinline)
#endif
void DeepProfileScopeProducer()
{
    ProfilerScope scope("DeepProbe", __FUNCTION__);
}

TEST_F(ProfilerCounterTest, DeepProfileCapturesUserFramesWhenEnabled)
{
    ProbeDestination destination(ProfilerCapability_CPUScopes);
    Registration registration(destination);
    Profiler::SetEnabled(true);
    Profiler::RegisterThread("Main Thread", ProfilerThreadRole::Main);
    DeepProfileScopeProducer();
    ASSERT_EQ(destination.stacks.size(), 1u);
    EXPECT_TRUE(destination.stacks[0].empty());

    destination.stacks.clear();
    Profiler::SetDeepProfileEnabled(true);
    DeepProfileScopeProducer();
    Profiler::SetDeepProfileEnabled(false);

    ASSERT_EQ(destination.stacks.size(), 1u);
    const auto& frames = destination.stacks[0];
    ASSERT_GE(frames.size(), 3u);
    bool sawProducer = false;
    for (const auto& frame : frames)
    {
        EXPECT_NE(frame.address, 0u);
        if (frame.symbol.find("DeepProfileScopeProducer") != std::string::npos)
            sawProducer = true;
    }
    EXPECT_TRUE(sawProducer);
}

TEST_F(ProfilerCounterTest, CaptureProfilerCallStackSkipDropsFrames)
{
    const auto unskipped = CaptureProfilerCallStack(64u, 0u);
    const auto skipped = CaptureProfilerCallStack(64u, 1u);
    ASSERT_GE(unskipped.size(), 2u);
    ASSERT_GE(skipped.size(), 1u);
    EXPECT_EQ(skipped.front().address, unskipped[1].address);
}

TEST(ProfilerPanelCounterTest, MemorySnapshotDiffView)
{
    AllocationTracker::ResetForTesting();
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.CaptureMemorySnapshot();
    EXPECT_EQ(panel.GetMemorySnapshotCount(), 1u);

    void* block = ::operator new(1024);
    AllocationTracker::TrackAllocation(block, 1024, AllocationCategory::Engine, "panel-snapshot-probe");
    panel.CaptureMemorySnapshot();
    EXPECT_EQ(panel.GetMemorySnapshotCount(), 2u);

    const auto diff = panel.GetMemorySnapshotDiff();
    EXPECT_GE(diff.liveBytesDelta, 1024);
    EXPECT_GE(diff.newBytes, 1024u);
    bool sawProbe = false;
    for (const auto& record : diff.newRecords)
    {
        if (record.tag == "panel-snapshot-probe" && record.size == 1024u)
            sawProbe = true;
    }
    EXPECT_TRUE(sawProbe);

    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::MemorySnapshot);
    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-summary"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-category/Engine"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-new/0"), names.end());

    AllocationTracker::TrackDeallocation(block);
    ::operator delete(block);
    AllocationTracker::ResetForTesting();
}

TEST(ProfilerPanelCounterTest, MemoryObjectBrowserDiffAndReferences)
{
    AllocationTracker::ResetForTesting();
    char storageA[32]{};
    char storageB[32]{};
    char storageC[32]{};
    char storageD[32]{};
    void* widgetA = storageA;
    void* gadgetB = storageB;
    void* widgetC = storageC;
    void* widgetD = storageD;

    std::array<void*, 1u> references {gadgetB};
    AllocationTracker::RegisterTrackedObject(
        widgetA, "Test::Widget", "widget-a", 100u, AllocationCategory::Rendering, references);
    AllocationTracker::RegisterTrackedObject(
        gadgetB, "Test::Gadget", "gadget-b", 40u, AllocationCategory::Engine);
    AllocationTracker::RegisterTrackedObject(
        widgetC, "Test::Widget", "widget-c", 100u, AllocationCategory::Rendering);

    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.CaptureMemorySnapshot();
    EXPECT_EQ(panel.GetTrackedObjectCaptureCount(), 1u);
    EXPECT_EQ(panel.GetLatestTrackedObjects().size(), 3u);
    const auto firstDiff = panel.GetTrackedObjectDiff();
    EXPECT_EQ(firstDiff.added.size(), 3u);
    EXPECT_TRUE(firstDiff.removed.empty());

    AllocationTracker::UnregisterTrackedObject(widgetC);
    AllocationTracker::RegisterTrackedObject(
        widgetD, "Test::Widget", "widget-d", 100u, AllocationCategory::Rendering);
    panel.CaptureMemorySnapshot();
    EXPECT_EQ(panel.GetTrackedObjectCaptureCount(), 2u);
    const auto diff = panel.GetTrackedObjectDiff();
    ASSERT_EQ(diff.added.size(), 1u);
    EXPECT_EQ(diff.added[0].pointer, widgetD);
    ASSERT_EQ(diff.removed.size(), 1u);
    EXPECT_EQ(diff.removed[0].pointer, widgetC);

    panel.SelectTrackedObject(widgetA);
    EXPECT_EQ(panel.GetSelectedTrackedObject(), widgetA);
    const auto outgoing = panel.GetSelectedObjectReferences(true);
    ASSERT_EQ(outgoing.size(), 1u);
    EXPECT_EQ(outgoing[0].pointer, gadgetB);
    EXPECT_EQ(outgoing[0].typeName, "Test::Gadget");

    panel.SelectTrackedObject(gadgetB);
    const auto incoming = panel.GetSelectedObjectReferences(false);
    ASSERT_EQ(incoming.size(), 1u);
    EXPECT_EQ(incoming[0].pointer, widgetA);

    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::MemorySnapshot);
    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-coverage"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-objects-summary"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-objects-diff"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-object-group/0"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-object-selected"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "memory-object-in/0"), names.end());

    AllocationTracker::ResetForTesting();
}

TEST(ProfilerPanelCounterTest, CallStackDetailsRenderForSelectedSpan)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);

    const auto timedScope = [&panel](const char* name, const int64_t startUs, const int64_t endUs,
        std::vector<ProfilerStackFrame> stack) {
        ProfilerScopeEvent begin;
        begin.name = name;
        begin.sourceFunction = name;
        begin.threadName = "Main Thread";
        begin.timestampUs = startUs;
        begin.depth = 0u;
        begin.active = true;
        begin.callStack = std::move(stack);
        panel.BeginScope(begin);
        ProfilerScopeEvent end = begin;

        end.timestampUs = endUs;
        end.callStack.clear();
        panel.EndScope(end);
    };
    timedScope("StackProbe", 1000, 9000, {
        {static_cast<uintptr_t>(0x1000), "NullusUnitTests.exe", "StackProbeUserFunction", "Probe.cpp", 42u},
        {static_cast<uintptr_t>(0x2000), "NullusUnitTests.exe", "PanelTestHost", "Host.cpp", 7u}});
    panel.BeginProfilerFrame();
    panel.SetSearchText("StackProbe");
    ASSERT_TRUE(panel.FindNextSearchMatch());

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "callstack-title"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "callstack-0"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "callstack-1"), names.end());
}

TEST(ProfilerPanelCounterTest, GpuEventListAndDetailDrillDown)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);

    const auto resolved = [&panel](const char* name, const uint32_t depth, const int64_t startUs, const int64_t endUs) {
        ProfilerResolvedGpuSpan span;
        span.name = name;
        span.threadName = "Render Thread";
        span.depth = depth;
        span.startUs = startUs;
        span.endUs = endUs;
        panel.OnResolvedGpuSpan(span);
    };
    resolved("OuterPass", 0u, 1000, 1100);
    resolved("InnerA", 1u, 1010, 1050);
    resolved("InnerB", 1u, 1060, 1090);
    panel.BeginProfilerFrame();
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::GpuUsage);

    const auto collectNames = [](const NLS::UI::UIElement& root) {
        std::vector<std::string> names;
        const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
            names.push_back(element.GetName());
            for (const auto& child : element.GetChildren())
                collect(*child);
        };
        collect(root);
        return names;
    };

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    auto names = collectNames(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-summary"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-events-title"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-event/0"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-event/1"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-event/2"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu/0"), names.end());

    // Display order 0 is the outermost event (earliest start); selecting it
    // shows its details and its two direct children.
    panel.SelectGpuEvent(0u);
    content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    names = collectNames(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-event-detail-title"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-event-detail-1"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-event-detail-2"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-event-child/0"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "gpu-event-child/1"), names.end());
    EXPECT_EQ(std::find(names.begin(), names.end(), "gpu-event-child/2"), names.end());
}

TEST_F(ProfilerCounterTest, JobQueueDependencyEmitsCrossThreadFlow)
{
    // Deterministic handoff: both workers are parked on blocker jobs, the
    // producer runs inline on this (main) thread, then the blockers release
    // and the dependent consumer must run on a worker thread. The consumer's
    // first ExecuteJob therefore observes a cross-thread dependency and must
    // emit a flow event from the main thread to the worker thread.
    JobSystemConfig config;
    config.workerCount = 2u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(InitializeJobSystem(config));
    struct JobSystemGuard
    {
        ~JobSystemGuard()
        {
            ShutdownJobSystem();
#if defined(NLS_ENABLE_TEST_HOOKS)
            ResetJobSystemForTesting();
#endif
        }
    } jobSystemGuard;

    ProbeDestination destination(ProfilerCapability_CPUScopes);
    Registration registration(destination);
    Profiler::SetEnabled(true);
    Profiler::RegisterThread("Main Thread", ProfilerThreadRole::Main);

    struct BlockerData
    {
        std::atomic<int>* started = nullptr;
        std::atomic<bool>* release = nullptr;
    };
    const auto blockerJob = [](void* userData) {
        auto* data = static_cast<BlockerData*>(userData);
        data->started->fetch_add(1, std::memory_order_acq_rel);
        while (!data->release->load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    };

    std::atomic<int> blockersStarted = 0;
    std::atomic<bool> blockersRelease = false;
    BlockerData blockerData{&blockersStarted, &blockersRelease};
    for (int i = 0; i < 2; ++i)
    {
        JobScheduleDesc desc;
        desc.function = blockerJob;
        desc.userData = &blockerData;
        desc.debugName = "FlowBlocker";
        ASSERT_NE(ScheduleJob(desc).id, 0u);
    }
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (blockersStarted.load(std::memory_order_acquire) < 2 &&
            std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_EQ(blockersStarted.load(std::memory_order_acquire), 2);

    std::atomic<bool> producerRan = false;
    std::atomic<bool> consumerRan = false;
    const auto setFlagJob = [](void* userData) {
        static_cast<std::atomic<bool>*>(userData)->store(true, std::memory_order_release);
    };

    JobScheduleDesc producerDesc;
    producerDesc.function = setFlagJob;
    producerDesc.userData = &producerRan;
    producerDesc.debugName = "FlowProducer";
    const auto producer = ScheduleJob(producerDesc);
    ASSERT_NE(producer.id, 0u);

    JobScheduleDesc consumerDesc;
    consumerDesc.function = setFlagJob;
    consumerDesc.userData = &consumerRan;
    consumerDesc.debugName = "FlowConsumer";
    const auto consumer = ScheduleJobDepends(consumerDesc, producer);
    ASSERT_NE(consumer.id, 0u);

    // Both workers are parked, so the only executable job is the producer;
    // run it inline on this thread.
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!producerRan.load(std::memory_order_acquire) &&
            std::chrono::steady_clock::now() < deadline)
        {
            if (!ExecuteOneJobQueueJob())
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    ASSERT_TRUE(producerRan.load(std::memory_order_acquire));

    // Release the workers. This thread never pumps jobs again, so the
    // consumer can only execute on a worker thread.
    blockersRelease.store(true, std::memory_order_release);
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!consumerRan.load(std::memory_order_acquire) &&
            std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(consumerRan.load(std::memory_order_acquire));

    const auto hasExpectedFlow = [&destination]() {
        return std::any_of(destination.flows.begin(), destination.flows.end(), [](const ProfilerFlowSample& flow) {
            return flow.name == "FlowProducer" && flow.fromThread == "Main Thread" &&
                !flow.toThread.empty() && flow.toThread != "Main Thread";
        });
    };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!hasExpectedFlow() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    ASSERT_TRUE(hasExpectedFlow()) << "expected a FlowProducer flow from Main Thread to a job worker";
}

TEST(ProfilerPanelCounterTest, FlowEventsSealAndRenderInTimeline)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);

    const auto timedScope = [&panel](const char* name, const char* thread, const int64_t startUs, const int64_t endUs) {
        NLS::Base::ProfilerScopeEvent begin;
        begin.name = name;
        begin.sourceFunction = name;
        begin.threadName = thread;
        begin.timestampUs = startUs;
        begin.active = true;
        panel.BeginScope(begin);
        NLS::Base::ProfilerScopeEvent end = begin;
        end.timestampUs = endUs;
        panel.EndScope(end);
    };
    timedScope("Outer", "Main Thread", 1000, 9000);
    timedScope("WorkerTick", "Worker", 2000, 3000);
    panel.OnFlowEvent({"WorkerTick", "Worker", "Main Thread", 8500});
    panel.BeginProfilerFrame();

    EXPECT_EQ(panel.GetRetainedFrameCount(), 1u);
    EXPECT_EQ(panel.GetSelectedFrameFlowCount(), 1u);

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "flow-line/0"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "flow-dot-from/0"), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "flow-dot-to/0"), names.end());
}

TEST(ProfilerPanelCounterTest, OutOfRangeResolvedSpansAreDroppedAtSeal)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);

    NLS::Base::ProfilerScopeEvent event;
    event.name = "Outer";
    event.sourceFunction = "Outer";
    event.threadName = "Main Thread";
    event.timestampUs = 1000;
    event.active = true;
    panel.BeginScope(event);
    panel.EndScope(event);

    NLS::Base::ProfilerResolvedGpuSpan valid;
    valid.name = "GoodPass";
    valid.threadName = "Render Thread";
    valid.startUs = 2000;
    valid.endUs = 3000;
    panel.OnResolvedGpuSpan(valid);

    NLS::Base::ProfilerResolvedGpuSpan stale = valid;
    stale.name = "StalePass";
    stale.startUs = static_cast<int64_t>(4e15);
    stale.endUs = stale.startUs + 1000;
    panel.OnResolvedGpuSpan(stale);

    panel.BeginProfilerFrame();
    EXPECT_EQ(panel.GetSelectedFrameResolvedGpuSpanCount(), 1u);
}

TEST(ProfilerPanelCounterTest, ScreenshotRequestIsOneShot)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    EXPECT_FALSE(panel.TakeScreenshotRequest());
    panel.RequestScreenshot();
    EXPECT_TRUE(panel.TakeScreenshotRequest());
    EXPECT_FALSE(panel.TakeScreenshotRequest());
}

TEST(ProfilerPanelCounterTest, ScreenshotsViewListsPngFilesInCaptureDirectory)
{
    namespace fs = std::filesystem;
    const auto directory = fs::temp_directory_path() / "nls_profiler_screenshots_test";
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory);
    {
        std::ofstream shot(directory / "shot-a.png", std::ios::binary);
        shot << "not-a-real-png";
    }
    {
        std::ofstream other(directory / "notes.txt");
        other << "ignore me";
    }

    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetCaptureDirectory(directory);
    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::Screenshots);

    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);
    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "screenshot/shot-a.png"), names.end());
    EXPECT_EQ(std::find(names.begin(), names.end(), "screenshot/notes.txt"), names.end());

    fs::remove_all(directory, ec);
}

TEST(ProfilerPanelCounterTest, FileIoCountersSurfaceInFileIoView)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"ImportModel", "FileIO", 12.5}, {"Batches Count", "Render", 42.0}});

    NLS::Base::ProfilerScopeEvent event;
    event.name = "Outer";
    event.sourceFunction = "Outer";
    event.threadName = "Main Thread";
    event.active = true;
    panel.BeginScope(event);
    panel.EndScope(event);
    panel.BeginProfilerFrame();

    panel.SetViewMode(NLS::Editor::ProfilerPanel::ViewMode::FileIo);
    auto content = panel.BuildContent(1200.0f, 800.0f);
    ASSERT_NE(content, nullptr);

    std::vector<std::string> names;
    const std::function<void(const NLS::UI::UIElement&)> collect = [&](const NLS::UI::UIElement& element) {
        names.push_back(element.GetName());
        for (const auto& child : element.GetChildren())
            collect(*child);
    };
    collect(*content);
    EXPECT_NE(std::find(names.begin(), names.end(), "fileio/ImportModel"), names.end());
    EXPECT_EQ(std::find(names.begin(), names.end(), "fileio/Batches Count"), names.end());
}

TEST(ProfilerPanelCounterTest, CountersAloneSealAFrameAndAreIgnoredWhileNotRecording)
{
    NLS::Editor::ProfilerPanel panel("Profiler", false);
    panel.OnCounters({{"Ignored", "", 1.0}});
    panel.BeginProfilerFrame();
    EXPECT_EQ(panel.GetRetainedFrameCount(), 0u);

    panel.SetRecordingEnabled(true);
    panel.OnCounters({{"Kept", "", 2.0}});
    panel.BeginProfilerFrame();
    EXPECT_EQ(panel.GetRetainedFrameCount(), 1u);
    ASSERT_EQ(panel.GetSelectedFrameCounters().size(), 1u);
    EXPECT_DOUBLE_EQ(panel.GetSelectedFrameCounters()[0].value, 2.0);
}
