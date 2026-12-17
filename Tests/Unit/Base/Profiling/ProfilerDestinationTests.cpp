#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Profiling/Profiler.h"
#include "Profiling/TracyProfiler.h"

#if NLS_ENABLE_TRACY && !defined(NLS_TRACY_UNAVAILABLE) && defined(_WIN32)
    #include <Windows.h>
#endif

namespace
{
using BaseProfiler = NLS::Base::Profiler;

struct RecordedEvent
{
    std::string phase;
    std::string name;
    std::string threadName;
};

class RecordingProfilerDestination final : public NLS::Base::IProfilerDestination
{
public:
    explicit RecordingProfilerDestination(
        NLS::Base::ProfilerDestinationId id = NLS::Base::ProfilerDestinationId::Timeline)
        : m_state{id, true, NLS::Base::ProfilerAvailability::Available, NLS::Base::ProfilerCapability_CPUScopes, ""}
    {
    }

    void BeginScope(const NLS::Base::ProfilerScopeEvent& event) override
    {
        events.push_back({"begin", event.name, event.threadName});
    }

    void EndScope(const NLS::Base::ProfilerScopeEvent& event) override
    {
        events.push_back({"end", event.name, event.threadName});
    }

    void BeginGpuScope(const NLS::Base::ProfilerGpuScopeEvent& event) override
    {
        lastGpuCommandQueue = event.nativeCommandQueue;
        events.push_back({"gpu-begin", event.name, event.threadName});
    }

    void EndGpuScope(const NLS::Base::ProfilerGpuScopeEvent& event) override
    {
        events.push_back({"gpu-end", event.name, event.threadName});
    }

    void InitializeGpuContext(const NLS::Base::ProfilerGpuContextEvent& event) override
    {
        ++gpuContextInitializeCalls;
        lastGpuContextQueueCount = event.nativeCommandQueues.size();
    }

    void ClearGpuContext(void* nativeDevice) override
    {
        ++clearGpuContextCalls;
        lastClearedGpuDevice = nativeDevice;
    }

    NLS::Base::ProfilerDestinationState GetState() const override
    {
        return m_state;
    }

    NLS::Base::ProfilerDestinationState m_state;
    std::vector<RecordedEvent> events;
    int gpuContextInitializeCalls = 0;
    size_t lastGpuContextQueueCount = 0u;
    int clearGpuContextCalls = 0;
    void* lastGpuCommandQueue = nullptr;
    void* lastClearedGpuDevice = nullptr;
};

class UnavailableProfilerDestination final : public NLS::Base::IProfilerDestination
{
public:
    void BeginScope(const NLS::Base::ProfilerScopeEvent&) override
    {
        ++beginCalls;
    }

    void EndScope(const NLS::Base::ProfilerScopeEvent&) override
    {
        ++endCalls;
    }

    void BeginGpuScope(const NLS::Base::ProfilerGpuScopeEvent&) override
    {
        ++beginCalls;
    }

    void EndGpuScope(const NLS::Base::ProfilerGpuScopeEvent&) override
    {
        ++endCalls;
    }

    NLS::Base::ProfilerDestinationState GetState() const override
    {
        return {
            NLS::Base::ProfilerDestinationId::Tracy,
            true,
            NLS::Base::ProfilerAvailability::Unavailable,
            NLS::Base::ProfilerCapability_CPUScopes,
            "Unavailable for test"};
    }

    int beginCalls = 0;
    int endCalls = 0;
};

class SelfUnregisteringProfilerDestination final : public NLS::Base::IProfilerDestination
{
public:
    void BeginScope(const NLS::Base::ProfilerScopeEvent&) override
    {
        ++beginCalls;
        NLS::Base::Profiler::UnregisterDestination(*this);
        ++unregisterReturnCount;
    }

    void EndScope(const NLS::Base::ProfilerScopeEvent&) override
    {
        ++endCalls;
    }

    NLS::Base::ProfilerDestinationState GetState() const override
    {
        return {
            NLS::Base::ProfilerDestinationId::Test,
            true,
            NLS::Base::ProfilerAvailability::Available,
            NLS::Base::ProfilerCapability_CPUScopes,
            ""};
    }

    int beginCalls = 0;
    int endCalls = 0;
    int unregisterReturnCount = 0;
};

class BlockingEndProfilerDestination final : public NLS::Base::IProfilerDestination
{
public:
    void BeginScope(const NLS::Base::ProfilerScopeEvent&) override
    {
        if (!m_unregisterOnBegin.load(std::memory_order_acquire))
            return;

        m_selfUnregisterEntered.store(true, std::memory_order_release);
        NLS::Base::Profiler::UnregisterDestination(*this);
        m_selfUnregisterReturned.store(true, std::memory_order_release);
    }

    void EndScope(const NLS::Base::ProfilerScopeEvent&) override
    {
        std::unique_lock lock(m_mutex);
        m_endEntered = true;
        m_condition.notify_all();
        m_condition.wait(lock, [&]()
                         { return m_allowEndToReturn; });
        m_endExited.store(true, std::memory_order_release);
    }

    NLS::Base::ProfilerDestinationState GetState() const override
    {
        return {
            NLS::Base::ProfilerDestinationId::Test,
            true,
            NLS::Base::ProfilerAvailability::Available,
            NLS::Base::ProfilerCapability_CPUScopes,
            ""};
    }

    void WaitForEndToEnter()
    {
        std::unique_lock lock(m_mutex);
        m_condition.wait(lock, [&]()
                         { return m_endEntered; });
    }

    void AllowEndToReturn()
    {
        {
            std::lock_guard lock(m_mutex);
            m_allowEndToReturn = true;
        }
        m_condition.notify_all();
    }

    bool HasEndExited() const
    {
        return m_endExited.load(std::memory_order_acquire);
    }

    void UnregisterOnNextBegin()
    {
        m_unregisterOnBegin.store(true, std::memory_order_release);
    }

    bool HasSelfUnregisterEntered() const
    {
        return m_selfUnregisterEntered.load(std::memory_order_acquire);
    }

    bool HasSelfUnregisterReturned() const
    {
        return m_selfUnregisterReturned.load(std::memory_order_acquire);
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_condition;
    bool m_endEntered = false;
    bool m_allowEndToReturn = false;
    std::atomic_bool m_endExited = false;
    std::atomic_bool m_unregisterOnBegin = false;
    std::atomic_bool m_selfUnregisterEntered = false;
    std::atomic_bool m_selfUnregisterReturned = false;
};

class ProfilerDestinationTest : public testing::Test
{
protected:
    void SetUp() override
    {
        NLS::Base::Profiler::ResetForTesting();
    }

    void TearDown() override
    {
        NLS::Base::Profiler::ResetForTesting();
    }
};

class ScopedProfilerDestinationRegistration final
{
public:
    explicit ScopedProfilerDestinationRegistration(NLS::Base::IProfilerDestination& destination)
        : m_destination(destination)
    {
        NLS::Base::Profiler::RegisterDestination(m_destination);
    }

    ~ScopedProfilerDestinationRegistration()
    {
        NLS::Base::Profiler::UnregisterDestination(m_destination);
    }

    ScopedProfilerDestinationRegistration(const ScopedProfilerDestinationRegistration&) = delete;
    ScopedProfilerDestinationRegistration& operator=(const ScopedProfilerDestinationRegistration&) = delete;

private:
    NLS::Base::IProfilerDestination& m_destination;
};
} // namespace

TEST_F(ProfilerDestinationTest, RegistersAndRoutesScopeToAvailableDestination)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginScope("Destination Scope", __FUNCTION__);
    BaseProfiler::EndScope(scope);

    ASSERT_EQ(destination.events.size(), 2u);
    EXPECT_EQ(destination.events[0].phase, "begin");
    EXPECT_EQ(destination.events[0].name, "Destination Scope");
    EXPECT_EQ(destination.events[1].phase, "end");
    EXPECT_EQ(destination.events[1].name, "Destination Scope");

    const auto stats = BaseProfiler::GetSessionStats();
    EXPECT_EQ(stats.acceptedEventCount, 1u);
    EXPECT_EQ(stats.droppedEventCount, 0u);
}

TEST_F(ProfilerDestinationTest, RoutesScopeToEveryAvailableDestination)
{
    using namespace NLS::Base;

    RecordingProfilerDestination first(ProfilerDestinationId::Tracy);
    RecordingProfilerDestination second(ProfilerDestinationId::Timeline);
    ScopedProfilerDestinationRegistration firstRegistration(first);
    ScopedProfilerDestinationRegistration secondRegistration(second);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginScope("Shared Scope", __FUNCTION__);
    BaseProfiler::EndScope(scope);

    ASSERT_GE(first.events.size(), 2u);
    ASSERT_GE(second.events.size(), 2u);
    EXPECT_EQ(first.events[0].name, "Shared Scope");
    EXPECT_EQ(second.events[0].name, "Shared Scope");
    EXPECT_EQ(first.events.back().name, "Shared Scope");
    EXPECT_EQ(second.events.back().name, "Shared Scope");
}

TEST_F(ProfilerDestinationTest, UnregisteredDestinationStopsReceivingScopeEvents)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    EXPECT_EQ(BaseProfiler::GetDestinationCountForTesting(), 1u);

    BaseProfiler::UnregisterDestination(destination);

    EXPECT_EQ(BaseProfiler::GetDestinationCountForTesting(), 0u);

    const auto scope = BaseProfiler::BeginScope("After Unregister", __FUNCTION__);
    BaseProfiler::EndScope(scope);

    EXPECT_TRUE(destination.events.empty());
}

TEST_F(ProfilerDestinationTest, ScopeEndOnlyRoutesToDestinationsThatAcceptedBegin)
{
    using namespace NLS::Base;

    RecordingProfilerDestination earlyDestination;
    ScopedProfilerDestinationRegistration earlyRegistration(earlyDestination);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginScope("In Flight Scope", __FUNCTION__);

    RecordingProfilerDestination lateDestination;
    ScopedProfilerDestinationRegistration lateRegistration(lateDestination);

    BaseProfiler::EndScope(scope);

    ASSERT_EQ(earlyDestination.events.size(), 2u);
    EXPECT_EQ(earlyDestination.events[0].phase, "begin");
    EXPECT_EQ(earlyDestination.events[1].phase, "end");
    EXPECT_TRUE(lateDestination.events.empty());
}

TEST_F(ProfilerDestinationTest, UnregisterSkipsEndForAlreadyBegunCpuScope)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginScope("Retired CPU Scope", __FUNCTION__);
    ASSERT_EQ(destination.events.size(), 1u);
    EXPECT_EQ(destination.events[0].phase, "begin");

    BaseProfiler::UnregisterDestination(destination);
    BaseProfiler::EndScope(scope);

    ASSERT_EQ(destination.events.size(), 1u);
    EXPECT_EQ(destination.events[0].phase, "begin");
}

TEST_F(ProfilerDestinationTest, DestinationCanUnregisterItselfWithoutDeadlocking)
{
    using namespace NLS::Base;

    SelfUnregisteringProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginScope("Self Retiring Scope", __FUNCTION__);

    EXPECT_EQ(destination.beginCalls, 1);
    EXPECT_EQ(destination.unregisterReturnCount, 1);
    EXPECT_EQ(BaseProfiler::GetDestinationCountForTesting(), 0u);

    BaseProfiler::EndScope(scope);
    EXPECT_EQ(destination.endCalls, 0);
}

TEST_F(ProfilerDestinationTest, UnregisterWaitsForActiveEndCallback)
{
    using namespace NLS::Base;

    BlockingEndProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginScope("Blocking End Scope", __FUNCTION__);
    auto endFuture = std::async(std::launch::async, [scope]()
                                { BaseProfiler::EndScope(scope); });
    destination.WaitForEndToEnter();

    auto unregisterFuture = std::async(std::launch::async, [&destination]()
                                       { BaseProfiler::UnregisterDestination(destination); });

    const auto removalDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    while (BaseProfiler::GetDestinationCountForTesting() != 0u && std::chrono::steady_clock::now() < removalDeadline)
    {
        std::this_thread::yield();
    }

    EXPECT_EQ(BaseProfiler::GetDestinationCountForTesting(), 0u);
    EXPECT_EQ(
        unregisterFuture.wait_for(std::chrono::milliseconds(0)),
        std::future_status::timeout);

    destination.AllowEndToReturn();

    EXPECT_EQ(endFuture.wait_for(std::chrono::milliseconds(400)), std::future_status::ready);
    EXPECT_EQ(unregisterFuture.wait_for(std::chrono::milliseconds(400)), std::future_status::ready);
    endFuture.get();
    unregisterFuture.get();
    EXPECT_TRUE(destination.HasEndExited());
}

TEST_F(ProfilerDestinationTest, ConcurrentUnregisterCallersWaitForSameActiveCallback)
{
    using namespace NLS::Base;

    BlockingEndProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginScope("Shared Retirement Barrier", __FUNCTION__);
    auto endFuture = std::async(std::launch::async, [scope]()
                                { BaseProfiler::EndScope(scope); });
    destination.WaitForEndToEnter();

    auto firstUnregisterFuture = std::async(std::launch::async, [&destination]()
                                            { BaseProfiler::UnregisterDestination(destination); });

    const auto removalDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    while (BaseProfiler::GetDestinationCountForTesting() != 0u && std::chrono::steady_clock::now() < removalDeadline)
    {
        std::this_thread::yield();
    }
    EXPECT_EQ(BaseProfiler::GetDestinationCountForTesting(), 0u);

    auto secondUnregisterFuture = std::async(std::launch::async, [&destination]()
                                             { BaseProfiler::UnregisterDestination(destination); });

    EXPECT_EQ(
        firstUnregisterFuture.wait_for(std::chrono::milliseconds(20)),
        std::future_status::timeout);
    EXPECT_EQ(
        secondUnregisterFuture.wait_for(std::chrono::milliseconds(20)),
        std::future_status::timeout)
        << "Every concurrent unregister caller must observe the in-progress retirement barrier.";

    destination.AllowEndToReturn();

    EXPECT_EQ(endFuture.wait_for(std::chrono::milliseconds(400)), std::future_status::ready);
    EXPECT_EQ(firstUnregisterFuture.wait_for(std::chrono::milliseconds(400)), std::future_status::ready);
    EXPECT_EQ(secondUnregisterFuture.wait_for(std::chrono::milliseconds(400)), std::future_status::ready);
    endFuture.get();
    firstUnregisterFuture.get();
    secondUnregisterFuture.get();
    EXPECT_TRUE(destination.HasEndExited());
}

TEST_F(ProfilerDestinationTest, CallbackUnregisterRevokesWithoutWaitingAndExternalCallProvidesBarrier)
{
    using namespace NLS::Base;

    BlockingEndProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    const auto blockingScope = BaseProfiler::BeginScope("Concurrent Blocking End", __FUNCTION__);
    auto endFuture = std::async(std::launch::async, [blockingScope]()
                                { BaseProfiler::EndScope(blockingScope); });
    destination.WaitForEndToEnter();

    destination.UnregisterOnNextBegin();
    auto selfUnregisterFuture = std::async(std::launch::async, []()
                                           { return BaseProfiler::BeginScope("Concurrent Self Unregister", __FUNCTION__); });

    const auto removalDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    while (BaseProfiler::GetDestinationCountForTesting() != 0u && std::chrono::steady_clock::now() < removalDeadline)
    {
        std::this_thread::yield();
    }

    EXPECT_TRUE(destination.HasSelfUnregisterEntered());
    EXPECT_EQ(BaseProfiler::GetDestinationCountForTesting(), 0u);
    EXPECT_EQ(
        selfUnregisterFuture.wait_for(std::chrono::milliseconds(400)),
        std::future_status::ready);
    const auto selfUnregisterScope = selfUnregisterFuture.get();
    EXPECT_TRUE(destination.HasSelfUnregisterReturned());

    auto externalBarrierFuture = std::async(std::launch::async, [&destination]()
                                            { BaseProfiler::UnregisterDestination(destination); });
    EXPECT_EQ(
        externalBarrierFuture.wait_for(std::chrono::milliseconds(20)),
        std::future_status::timeout)
        << "Only an unregister call made outside destination callbacks is a destruction barrier.";

    destination.AllowEndToReturn();

    EXPECT_EQ(endFuture.wait_for(std::chrono::milliseconds(400)), std::future_status::ready);
    EXPECT_EQ(externalBarrierFuture.wait_for(std::chrono::milliseconds(400)), std::future_status::ready);
    endFuture.get();
    externalBarrierFuture.get();

    EXPECT_TRUE(destination.HasEndExited());
    EXPECT_TRUE(destination.HasSelfUnregisterReturned());
    BaseProfiler::EndScope(selfUnregisterScope);
}

TEST_F(ProfilerDestinationTest, RegisterThreadLabelsSubsequentScopeEvents)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);
    BaseProfiler::RegisterThread("Render Thread");

    const auto scope = BaseProfiler::BeginScope("Threaded Scope", __FUNCTION__);
    BaseProfiler::EndScope(scope);

    ASSERT_EQ(destination.events.size(), 2u);
    EXPECT_EQ(destination.events[0].threadName, "Render Thread");
    EXPECT_EQ(destination.events[1].threadName, "Render Thread");
}

#if NLS_ENABLE_TRACY && !defined(NLS_TRACY_UNAVAILABLE) && defined(_WIN32)
TEST_F(ProfilerDestinationTest, ThreadNameReachesNativeThreadBeforeProfilingIsEnabled)
{
    using GetDescription = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    const auto getDescription = reinterpret_cast<GetDescription>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
    if (getDescription == nullptr)
        GTEST_SKIP() << "Native thread descriptions are unavailable.";

    EXPECT_FALSE(BaseProfiler::IsEnabled());
    EXPECT_EQ(BaseProfiler::GetDestinationCountForTesting(), 0u);
    auto registeredName = std::async(std::launch::async, [getDescription]
                                     {
        const std::string storage = "Tracy Named Worker suffix";
        BaseProfiler::RegisterThread(std::string_view(storage).substr(0u, 18u));
        BaseProfiler::RegisterThread({});
        PWSTR description = nullptr;
        const auto result = getDescription(GetCurrentThread(), &description);
        const std::wstring name = SUCCEEDED(result) && description != nullptr
            ? description : L"";
        LocalFree(description);
        return name; });
    EXPECT_EQ(registeredName.get(), L"Tracy Named Worker");
}
#endif

TEST_F(ProfilerDestinationTest, UnregisteredWorkerScopesHaveAStableNonemptyThreadName)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination;
    destination.m_state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_GPUScopes;
    ScopedProfilerDestinationRegistration registration(destination);
    BaseProfiler::SetEnabled(true);
    std::thread worker([]
                       {
        const auto cpuScope = BaseProfiler::BeginScope("Unnamed Worker CPU", __FUNCTION__);
        BaseProfiler::EndScope(cpuScope);
        const auto gpuScope = BaseProfiler::BeginGpuScope(nullptr, "Unnamed Worker GPU", __FUNCTION__);
        BaseProfiler::EndGpuScope(gpuScope); });
    worker.join();

    ASSERT_EQ(destination.events.size(), 4u);
    EXPECT_FALSE(destination.events.front().threadName.empty());
    for (const auto& event : destination.events)
        EXPECT_EQ(event.threadName, destination.events.front().threadName);
}

TEST_F(ProfilerDestinationTest, GpuScopeRoutesOnlyToGpuCapableDestinations)
{
    using namespace NLS::Base;

    RecordingProfilerDestination cpuOnly(ProfilerDestinationId::Tracy);
    RecordingProfilerDestination gpuCapable(ProfilerDestinationId::Timeline);
    gpuCapable.m_state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_GPUScopes;

    ScopedProfilerDestinationRegistration cpuOnlyRegistration(cpuOnly);
    ScopedProfilerDestinationRegistration gpuCapableRegistration(gpuCapable);
    BaseProfiler::SetEnabled(true);
    BaseProfiler::RegisterThread("RHI Thread");

    const auto scope = BaseProfiler::BeginGpuScope(nullptr, "GPU Pass", __FUNCTION__);
    BaseProfiler::EndGpuScope(scope);

    EXPECT_TRUE(cpuOnly.events.empty());
    ASSERT_EQ(gpuCapable.events.size(), 2u);
    EXPECT_EQ(gpuCapable.events[0].phase, "gpu-begin");
    EXPECT_EQ(gpuCapable.events[0].name, "GPU Pass");
    EXPECT_EQ(gpuCapable.events[0].threadName, "RHI Thread");
    EXPECT_EQ(gpuCapable.events[1].phase, "gpu-end");
    EXPECT_EQ(BaseProfiler::GetSessionStats().acceptedEventCount, 1u);
    EXPECT_EQ(BaseProfiler::GetSessionStats().droppedEventCount, 1u);
}

TEST_F(ProfilerDestinationTest, GpuScopeCarriesNativeCommandQueue)
{
    using namespace NLS::Base;

    int commandBuffer = 0;
    int commandQueue = 0;
    RecordingProfilerDestination destination;
    destination.m_state.capabilities = ProfilerCapability_GPUScopes;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginGpuScope(
        &commandBuffer,
        &commandQueue,
        "Queued GPU Pass",
        __FUNCTION__);
    BaseProfiler::EndGpuScope(scope);

    ASSERT_EQ(destination.events.size(), 2u);
    EXPECT_EQ(destination.lastGpuCommandQueue, &commandQueue);
}

TEST_F(ProfilerDestinationTest, UnregisterSkipsEndForAlreadyBegunGpuScope)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination;
    destination.m_state.capabilities = ProfilerCapability_GPUScopes;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    const auto scope = BaseProfiler::BeginGpuScope(nullptr, "Retired GPU Scope", __FUNCTION__);
    ASSERT_EQ(destination.events.size(), 1u);
    EXPECT_EQ(destination.events[0].phase, "gpu-begin");

    BaseProfiler::UnregisterDestination(destination);
    BaseProfiler::EndGpuScope(scope);

    ASSERT_EQ(destination.events.size(), 1u);
    EXPECT_EQ(destination.events[0].phase, "gpu-begin");
}

TEST_F(ProfilerDestinationTest, LateRegisteredTimelineDestinationReceivesLastGpuContext)
{
    using namespace NLS::Base;

    int fakeDevice = 0;
    int fakeQueue = 0;
    ProfilerGpuContextEvent context;
    context.nativeDevice = &fakeDevice;
    context.nativeCommandQueues.push_back(&fakeQueue);
    context.frameLatency = 2u;

    BaseProfiler::SetEnabled(true);
    BaseProfiler::InitializeGpuContext(context);

    RecordingProfilerDestination timeline(ProfilerDestinationId::Timeline);
    timeline.m_state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_EditorTimeline;
    ScopedProfilerDestinationRegistration timelineRegistration(timeline);

    EXPECT_EQ(timeline.gpuContextInitializeCalls, 1);
    EXPECT_EQ(timeline.lastGpuContextQueueCount, 1u);
}

TEST_F(ProfilerDestinationTest, RegisteredTimelineDestinationReceivesGpuContextBeforeGpuScopesAreAvailable)
{
    using namespace NLS::Base;

    RecordingProfilerDestination timeline(ProfilerDestinationId::Timeline);
    timeline.m_state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_EditorTimeline;
    ScopedProfilerDestinationRegistration timelineRegistration(timeline);
    BaseProfiler::SetEnabled(true);

    int fakeDevice = 0;
    int fakeQueue = 0;
    ProfilerGpuContextEvent context;
    context.nativeDevice = &fakeDevice;
    context.nativeCommandQueues.push_back(&fakeQueue);
    context.frameLatency = 2u;

    BaseProfiler::InitializeGpuContext(context);

    EXPECT_EQ(timeline.gpuContextInitializeCalls, 1);
    EXPECT_EQ(timeline.lastGpuContextQueueCount, 1u);
}

TEST_F(ProfilerDestinationTest, ReplaysGpuContextWhenDestinationBecomesAvailableAfterRegistration)
{
    using namespace NLS::Base;

    RecordingProfilerDestination timeline(ProfilerDestinationId::Timeline);
    timeline.m_state.enabled = false;
    timeline.m_state.availability = ProfilerAvailability::Disabled;
    timeline.m_state.capabilities = ProfilerCapability_None;
    ScopedProfilerDestinationRegistration timelineRegistration(timeline);
    BaseProfiler::SetEnabled(true);

    int fakeDevice = 0;
    int fakeQueue = 0;
    ProfilerGpuContextEvent context;
    context.nativeDevice = &fakeDevice;
    context.nativeCommandQueues.push_back(&fakeQueue);
    context.frameLatency = 2u;
    BaseProfiler::InitializeGpuContext(context);

    EXPECT_EQ(timeline.gpuContextInitializeCalls, 0);

    timeline.m_state.enabled = true;
    timeline.m_state.availability = ProfilerAvailability::Available;
    timeline.m_state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_EditorTimeline;
    BaseProfiler::ReplayGpuContextIfAvailable(timeline);

    EXPECT_EQ(timeline.gpuContextInitializeCalls, 1);
    EXPECT_EQ(timeline.lastGpuContextQueueCount, 1u);
}

TEST_F(ProfilerDestinationTest, AcceptsGpuContextCapabilityEnablesLateInitialization)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination(ProfilerDestinationId::Tracy);
    destination.m_state.enabled = false;
    destination.m_state.availability = ProfilerAvailability::Disabled;
    destination.m_state.capabilities = ProfilerCapability_None;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);

    int fakeDevice = 0;
    int fakeQueue = 0;
    ProfilerGpuContextEvent context;
    context.nativeDevice = &fakeDevice;
    context.nativeCommandQueues.push_back(&fakeQueue);
    context.frameLatency = 2u;
    BaseProfiler::InitializeGpuContext(context);
    EXPECT_EQ(destination.gpuContextInitializeCalls, 0);

    destination.m_state.enabled = true;
    destination.m_state.availability = ProfilerAvailability::Available;
    destination.m_state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_AcceptsGpuContext;
    BaseProfiler::ReplayGpuContextIfAvailable(destination);

    EXPECT_EQ(destination.gpuContextInitializeCalls, 1);
    EXPECT_EQ(destination.lastGpuContextQueueCount, 1u);
}

TEST_F(ProfilerDestinationTest, ClearingGpuContextOnlyRemovesMatchingNativeDevice)
{
    using namespace NLS::Base;

    int oldDevice = 0;
    int oldQueue = 0;
    ProfilerGpuContextEvent oldContext;
    oldContext.nativeDevice = &oldDevice;
    oldContext.nativeCommandQueues.push_back(&oldQueue);
    oldContext.frameLatency = 2u;

    int newDevice = 0;
    int newQueue = 0;
    ProfilerGpuContextEvent newContext;
    newContext.nativeDevice = &newDevice;
    newContext.nativeCommandQueues.push_back(&newQueue);
    newContext.frameLatency = 2u;

    BaseProfiler::SetEnabled(true);
    BaseProfiler::InitializeGpuContext(oldContext);
    BaseProfiler::InitializeGpuContext(newContext);
    BaseProfiler::ClearGpuContext(&oldDevice);

    RecordingProfilerDestination timeline(ProfilerDestinationId::Timeline);
    timeline.m_state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_EditorTimeline;
    ScopedProfilerDestinationRegistration timelineRegistration(timeline);

    EXPECT_EQ(timeline.gpuContextInitializeCalls, 1);
    EXPECT_EQ(timeline.lastGpuContextQueueCount, 1u);

    BaseProfiler::ClearGpuContext(&newDevice);

    RecordingProfilerDestination lateTimeline(ProfilerDestinationId::Timeline);
    lateTimeline.m_state.capabilities = ProfilerCapability_CPUScopes | ProfilerCapability_EditorTimeline;
    ScopedProfilerDestinationRegistration lateTimelineRegistration(lateTimeline);

    EXPECT_EQ(lateTimeline.gpuContextInitializeCalls, 0);
}

TEST_F(ProfilerDestinationTest, ResetForTestingClearsDestinationsAndCounters)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(true);
    const auto scope = BaseProfiler::BeginScope("Before Reset", __FUNCTION__);
    BaseProfiler::EndScope(scope);

    BaseProfiler::ResetForTesting();
    EXPECT_FALSE(BaseProfiler::IsEnabled());
    EXPECT_EQ(destination.clearGpuContextCalls, 1);
    EXPECT_EQ(BaseProfiler::GetDestinationCountForTesting(), 0u);
    EXPECT_EQ(BaseProfiler::GetSessionStats().acceptedEventCount, 0u);
    EXPECT_EQ(BaseProfiler::GetSessionStats().droppedEventCount, 0u);
}

TEST_F(ProfilerDestinationTest, ClearGpuContextForwardsNativeDeviceToDestinations)
{
    using namespace NLS::Base;

    int fakeDevice = 0;
    RecordingProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);

    BaseProfiler::ClearGpuContext(&fakeDevice);

    EXPECT_EQ(destination.clearGpuContextCalls, 1);
    EXPECT_EQ(destination.lastClearedGpuDevice, &fakeDevice);
}

TEST_F(ProfilerDestinationTest, DisabledProfilerDoesNotCallDestinations)
{
    using namespace NLS::Base;

    RecordingProfilerDestination destination;
    ScopedProfilerDestinationRegistration destinationRegistration(destination);
    BaseProfiler::SetEnabled(false);

    const auto scope = BaseProfiler::BeginScope("Disabled Scope", __FUNCTION__);
    BaseProfiler::EndScope(scope);

    EXPECT_TRUE(destination.events.empty());
    EXPECT_EQ(BaseProfiler::GetSessionStats().acceptedEventCount, 0u);
    EXPECT_EQ(BaseProfiler::GetSessionStats().droppedEventCount, 0u);
}

TEST_F(ProfilerDestinationTest, TracyProfilerReportsUnavailableWhenThirdPartyIsNotEnabled)
{
    using namespace NLS::Base;

    TracyProfiler tracy;
    const auto state = tracy.GetState();

    EXPECT_EQ(state.id, ProfilerDestinationId::Tracy);
#if NLS_ENABLE_TRACY && !defined(NLS_TRACY_UNAVAILABLE)
    if (TracyProfiler::IsConnected())
    {
        EXPECT_EQ(state.availability, ProfilerAvailability::Available);
        EXPECT_TRUE(state.enabled);
        EXPECT_NE(state.capabilities & ProfilerCapability_CPUScopes, 0u);
    }
    else
    {
        EXPECT_EQ(state.availability, ProfilerAvailability::Disabled);
        EXPECT_FALSE(state.enabled);
        EXPECT_NE(state.lastError.find("not connected"), std::string::npos);
    }
#else
    EXPECT_EQ(state.availability, ProfilerAvailability::Unavailable);
    EXPECT_FALSE(state.enabled);
    EXPECT_NE(state.lastError.find("Tracy"), std::string::npos);
#endif
}
