#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "Jobs/BackgroundJobQueue.h"
#include "Jobs/JobBatchDispatcher.h"
#include "Jobs/JobDiagnostics.h"
#include "Jobs/JobSystem.h"
#include "Profiling/Profiler.h"

// The Jobs API lives in NLS::Base, and this file names it as Base:: -- a relative name that
// only resolves with NLS in scope. Without this the file reads as a pile of undeclared identifiers.
using namespace NLS;

namespace
{
    class JobSystemBackgroundTests : public ::testing::Test
    {
    protected:
        void TearDown() override
        {
            NLS::Base::ShutdownJobSystem();
#if defined(NLS_ENABLE_TEST_HOOKS)
            NLS::Base::ResetJobSystemForTesting();
#endif
        }
    };

    struct AtomicCounterData
    {
        std::atomic<int>* counter = nullptr;
    };

    void IncrementCounter(void* userData)
    {
        auto* data = static_cast<AtomicCounterData*>(userData);
        data->counter->fetch_add(1, std::memory_order_acq_rel);
    }

    struct BackgroundOrderData
    {
        std::mutex* mutex = nullptr;
        std::vector<int>* order = nullptr;
        int value = 0;
    };

    void RecordBackgroundOrder(void* userData)
    {
        auto* data = static_cast<BackgroundOrderData*>(userData);
        std::lock_guard lock(*data->mutex);
        data->order->push_back(data->value);
    }

    void ThrowingJob(void*)
    {
        throw std::runtime_error("expected cross-queue dependency failure");
    }

    struct ContinuationData
    {
        std::vector<int>* events = nullptr;
        int value = 0;
    };

    void RecordContinuation(void* userData)
    {
        auto* data = static_cast<ContinuationData*>(userData);
        data->events->push_back(data->value);
    }

    struct BlockingJobData
    {
        std::atomic<int>* started = nullptr;
        std::atomic<int>* finished = nullptr;
        std::atomic<bool>* release = nullptr;
    };

    void BlockingBackgroundJob(void* userData)
    {
        auto* data = static_cast<BlockingJobData*>(userData);
        data->started->fetch_add(1, std::memory_order_acq_rel);
        while (!data->release->load(std::memory_order_acquire))
            std::this_thread::yield();
        data->finished->fetch_add(1, std::memory_order_acq_rel);
    }

    void BlockingBackgroundCancel(void* userData)
    {
        auto* data = static_cast<BlockingJobData*>(userData);
        data->started->fetch_add(1, std::memory_order_acq_rel);
        while (!data->release->load(std::memory_order_acquire))
            std::this_thread::yield();
        data->finished->fetch_add(1, std::memory_order_acq_rel);
    }

    struct FlagJobData
    {
        std::atomic<bool>* source = nullptr;
        std::atomic<bool>* observed = nullptr;
    };

    void SetFlagAfterRelease(void* userData)
    {
        auto* data = static_cast<BlockingJobData*>(userData);
        data->started->fetch_add(1, std::memory_order_acq_rel);
        while (!data->release->load(std::memory_order_acquire))
            std::this_thread::yield();
        data->finished->fetch_add(1, std::memory_order_acq_rel);
    }

    void ObserveFlag(void* userData)
    {
        auto* data = static_cast<FlagJobData*>(userData);
        data->observed->store(data->source->load(std::memory_order_acquire), std::memory_order_release);
    }

    struct ReleaseFlagData
    {
        std::atomic<bool>* release = nullptr;
        std::atomic<bool>* flag = nullptr;
    };

    void SetFlagAfterReleaseJob(void* userData)
    {
        auto* data = static_cast<ReleaseFlagData*>(userData);
        while (!data->release->load(std::memory_order_acquire))
            std::this_thread::yield();
        data->flag->store(true, std::memory_order_release);
    }

    void CountCancel(void* userData)
    {
        auto* counter = static_cast<std::atomic<int>*>(userData);
        counter->fetch_add(1, std::memory_order_acq_rel);
    }

    void ThrowingCancel(void*)
    {
        throw std::runtime_error("expected cancel failure");
    }

    void ThrowingBackgroundJob(void*)
    {
        throw std::runtime_error("expected background failure");
    }

    struct BlockingThrowingBackgroundData
    {
        std::atomic<int>* started = nullptr;
        std::atomic<bool>* release = nullptr;
    };

    void ThrowingBackgroundJobAfterRelease(void* userData)
    {
        auto* data = static_cast<BlockingThrowingBackgroundData*>(userData);
        data->started->fetch_add(1, std::memory_order_acq_rel);
        while (!data->release->load(std::memory_order_acquire))
            std::this_thread::yield();
        throw std::runtime_error("expected background failure");
    }

    void ThrowingContinuation(void*)
    {
        throw std::runtime_error("expected continuation failure");
    }

    struct CompleteBackgroundFromCancelData
    {
        NLS::Base::JobHandle* background = nullptr;
        std::atomic<bool>* returned = nullptr;
    };

    void CompleteBackgroundFromCancel(void* userData)
    {
        auto* data = static_cast<CompleteBackgroundFromCancelData*>(userData);
        NLS::Base::CompleteNoClear(*data->background);
        data->returned->store(true, std::memory_order_release);
    }

    struct RecordedProfilerScope
    {
        std::string phase;
        std::string name;
    };

    class RecordingProfilerDestination final : public NLS::Base::IProfilerDestination
    {
    public:
        void BeginScope(const NLS::Base::ProfilerScopeEvent& event) override
        {
            std::lock_guard lock(mutex);
            events.push_back({"begin", event.name});
        }

        void EndScope(const NLS::Base::ProfilerScopeEvent& event) override
        {
            std::lock_guard lock(mutex);
            events.push_back({"end", event.name});
        }

        NLS::Base::ProfilerDestinationState GetState() const override
        {
            return {
                NLS::Base::ProfilerDestinationId::Test,
                true,
                NLS::Base::ProfilerAvailability::Available,
                NLS::Base::ProfilerCapability_CPUScopes,
                ""
            };
        }

        std::mutex mutex;
        std::vector<RecordedProfilerScope> events;
    };

    struct CompleteForegroundFromBackgroundData
    {
        NLS::Base::JobHandle* foreground = nullptr;
        std::atomic<bool>* returned = nullptr;
    };

    void CompleteForegroundFromBackground(void* userData)
    {
        auto* data = static_cast<CompleteForegroundFromBackgroundData*>(userData);
        NLS::Base::CompleteNoClear(*data->foreground);
        data->returned->store(true, std::memory_order_release);
    }

    struct CompleteBackgroundFromForegroundData
    {
        NLS::Base::JobHandle* background = nullptr;
        std::atomic<bool>* backgroundReady = nullptr;
        std::atomic<bool>* returned = nullptr;
    };

    void CompleteBackgroundFromForeground(void* userData)
    {
        auto* data = static_cast<CompleteBackgroundFromForegroundData*>(userData);
        while (!data->backgroundReady->load(std::memory_order_acquire))
            std::this_thread::yield();

        NLS::Base::CompleteNoClear(*data->background);
        data->returned->store(true, std::memory_order_release);
    }

    struct CompleteBackgroundFromHelpedForegroundData
    {
        NLS::Base::JobHandle* background = nullptr;
        std::atomic<bool>* returned = nullptr;
    };

    void CompleteBackgroundFromHelpedForeground(void* userData)
    {
        auto* data = static_cast<CompleteBackgroundFromHelpedForegroundData*>(userData);
        NLS::Base::CompleteNoClear(*data->background);
        data->returned->store(true, std::memory_order_release);
    }

    struct CompleteBackgroundFromBackgroundData
    {
        NLS::Base::JobHandle* background = nullptr;
        std::atomic<bool>* ready = nullptr;
        std::atomic<bool>* returned = nullptr;
    };

    void CompleteBackgroundFromBackground(void* userData)
    {
        auto* data = static_cast<CompleteBackgroundFromBackgroundData*>(userData);
        while (!data->ready->load(std::memory_order_acquire))
            std::this_thread::yield();

        NLS::Base::CompleteNoClear(*data->background);
        data->returned->store(true, std::memory_order_release);
    }
}

TEST_F(JobSystemBackgroundTests, BackgroundJobExecutesAndCompletesThroughHandle)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    AtomicCounterData data{&counter};

    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;

    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    const auto completedHandle = handle;
    NLS::Base::Complete(handle);

    EXPECT_EQ(counter.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::HasBeenSynced(completedHandle));
}

TEST_F(JobSystemBackgroundTests, BackgroundJobDebugNameIsOwnedAfterScheduleReturns)
{
    NLS::Base::Profiler::ResetForTesting();
    RecordingProfilerDestination destination;
    NLS::Base::Profiler::RegisterDestination(destination);
    NLS::Base::Profiler::SetEnabled(true);

    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    AtomicCounterData data{&counter};
    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    std::string debugName = "OwnedBackgroundDebugName";
    desc.debugName = debugName.c_str();
    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    ASSERT_NE(handle.id, 0u);
    debugName.assign(debugName.size(), 'x');

    NLS::Base::Complete(handle);

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(std::any_of(
        snapshot.recentJobs.begin(),
        snapshot.recentJobs.end(),
        [](const NLS::Base::JobDiagnosticRecord& record)
        {
            return record.debugName == "OwnedBackgroundDebugName";
        }));

    {
        std::lock_guard lock(destination.mutex);
        EXPECT_TRUE(std::any_of(
            destination.events.begin(),
            destination.events.end(),
            [](const RecordedProfilerScope& event)
            {
                return event.phase == "begin" && event.name == "OwnedBackgroundDebugName";
            }));
    }
    EXPECT_EQ(counter.load(std::memory_order_acquire), 1);
    NLS::Base::Profiler::ResetForTesting();
}

TEST_F(JobSystemBackgroundTests, ResetForTestingReleasesBackgroundQueueStateBeforeNextInitialize)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    ASSERT_TRUE(NLS::Base::HasBackgroundJobQueueForTesting());

    std::atomic<int> dependencyCounter = 0;
    AtomicCounterData dependencyData{&dependencyCounter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &dependencyData;
    auto dependency = NLS::Base::ScheduleJob(dependencyDesc);
    ASSERT_NE(dependency.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &backgroundData;
    desc.dependency = dependency;

    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    ASSERT_NE(handle.id, 0u);
    EXPECT_TRUE(NLS::Base::IsKnownBackgroundJobHandle(handle));

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
    EXPECT_TRUE(NLS::Base::IsKnownBackgroundJobHandle(handle));

#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Base::ResetJobSystemForTesting();
#endif
    EXPECT_FALSE(NLS::Base::HasBackgroundJobQueueForTesting());
}

TEST_F(JobSystemBackgroundTests, BackgroundWorkerRejectsSynchronousWaitForBackgroundJob)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> dependencyCounter = 0;
    AtomicCounterData dependencyData{&dependencyCounter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &dependencyData;
    auto dependency = NLS::Base::ScheduleJob(dependencyDesc);
    ASSERT_NE(dependency.id, 0u);

    std::atomic<int> targetCounter = 0;
    AtomicCounterData targetData{&targetCounter};
    NLS::Base::BackgroundJobDesc targetDesc;
    targetDesc.function = IncrementCounter;
    targetDesc.userData = &targetData;
    targetDesc.dependency = dependency;
    auto target = NLS::Base::ScheduleBackgroundJob(targetDesc);
    ASSERT_NE(target.id, 0u);

    std::atomic<bool> ready = false;
    std::atomic<bool> returned = false;
    CompleteBackgroundFromBackgroundData waiterData{&target, &ready, &returned};
    NLS::Base::BackgroundJobDesc waiterDesc;
    waiterDesc.function = CompleteBackgroundFromBackground;
    waiterDesc.userData = &waiterData;
    auto waiter = NLS::Base::ScheduleBackgroundJob(waiterDesc);
    ASSERT_NE(waiter.id, 0u);

    ready.store(true, std::memory_order_release);
    for (int attempt = 0; attempt < 200 && !returned.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    EXPECT_TRUE(returned.load(std::memory_order_acquire));
    EXPECT_TRUE(NLS::Base::IsCompleted(waiter));
    EXPECT_FALSE(NLS::Base::IsCompleted(target));
    EXPECT_EQ(targetCounter.load(std::memory_order_acquire), 0);

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(std::any_of(
        snapshot.recentViolations.begin(),
        snapshot.recentViolations.end(),
        [](const NLS::Base::JobViolationRecord& record)
        {
            return record.kind == NLS::Base::JobViolationKind::SyncWaitDisallowed;
        }));

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
}

TEST_F(JobSystemBackgroundTests, BackgroundWorkerRejectsForegroundWaitWhenDependencyChainContainsPendingBackground)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 2u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> gateStarted = 0;
    std::atomic<int> gateFinished = 0;
    std::atomic<bool> releaseGate = false;
    BlockingJobData gateData{&gateStarted, &gateFinished, &releaseGate};
    NLS::Base::JobScheduleDesc gateDesc;
    gateDesc.function = BlockingBackgroundJob;
    gateDesc.userData = &gateData;
    auto gate = NLS::Base::ScheduleJob(gateDesc);
    ASSERT_NE(gate.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = gate;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    std::atomic<int> foregroundCounter = 0;
    AtomicCounterData foregroundData{&foregroundCounter};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = IncrementCounter;
    foregroundDesc.userData = &foregroundData;
    foregroundDesc.dependency = background;
    auto foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    std::atomic<bool> returned = false;
    CompleteForegroundFromBackgroundData waiterData{&foreground, &returned};
    NLS::Base::BackgroundJobDesc waiterDesc;
    waiterDesc.function = CompleteForegroundFromBackground;
    waiterDesc.userData = &waiterData;
    auto waiter = NLS::Base::ScheduleBackgroundJob(waiterDesc);
    ASSERT_NE(waiter.id, 0u);

    for (int attempt = 0; attempt < 200 && !returned.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    const bool returnedBeforeGateRelease = returned.load(std::memory_order_acquire);
    EXPECT_TRUE(returnedBeforeGateRelease);
    EXPECT_FALSE(NLS::Base::IsCompleted(foreground));
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(foregroundCounter.load(std::memory_order_acquire), 0);

    releaseGate.store(true, std::memory_order_release);
    NLS::Base::CompleteNoClear(gate);
    NLS::Base::CompleteNoClear(background);
    NLS::Base::CompleteNoClear(foreground);
    NLS::Base::CompleteNoClear(waiter);

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(std::any_of(
        snapshot.recentViolations.begin(),
        snapshot.recentViolations.end(),
        [](const NLS::Base::JobViolationRecord& record)
        {
            return record.kind == NLS::Base::JobViolationKind::SyncWaitDisallowed;
        }));
}

TEST_F(JobSystemBackgroundTests, BackgroundWorkerRejectsForegroundWaitWhenTransitiveDependencyContainsPendingBackground)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 2u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> gateStarted = 0;
    std::atomic<int> gateFinished = 0;
    std::atomic<bool> releaseGate = false;
    BlockingJobData gateData{&gateStarted, &gateFinished, &releaseGate};
    NLS::Base::JobScheduleDesc gateDesc;
    gateDesc.function = BlockingBackgroundJob;
    gateDesc.userData = &gateData;
    auto gate = NLS::Base::ScheduleJob(gateDesc);
    ASSERT_NE(gate.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = gate;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    std::atomic<int> middleCounter = 0;
    AtomicCounterData middleData{&middleCounter};
    NLS::Base::JobScheduleDesc middleDesc;
    middleDesc.function = IncrementCounter;
    middleDesc.userData = &middleData;
    middleDesc.dependency = background;
    auto middle = NLS::Base::ScheduleJob(middleDesc);
    ASSERT_NE(middle.id, 0u);

    std::atomic<int> targetCounter = 0;
    AtomicCounterData targetData{&targetCounter};
    NLS::Base::JobScheduleDesc targetDesc;
    targetDesc.function = IncrementCounter;
    targetDesc.userData = &targetData;
    targetDesc.dependency = middle;
    auto target = NLS::Base::ScheduleJob(targetDesc);
    ASSERT_NE(target.id, 0u);

    std::atomic<bool> returned = false;
    CompleteForegroundFromBackgroundData waiterData{&target, &returned};
    NLS::Base::BackgroundJobDesc waiterDesc;
    waiterDesc.function = CompleteForegroundFromBackground;
    waiterDesc.userData = &waiterData;
    auto waiter = NLS::Base::ScheduleBackgroundJob(waiterDesc);
    ASSERT_NE(waiter.id, 0u);

    for (int attempt = 0; attempt < 200 && !returned.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    const bool returnedBeforeGateRelease = returned.load(std::memory_order_acquire);
    EXPECT_TRUE(returnedBeforeGateRelease);
    EXPECT_FALSE(NLS::Base::IsCompleted(target));
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(middleCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(targetCounter.load(std::memory_order_acquire), 0);

    releaseGate.store(true, std::memory_order_release);
    NLS::Base::CompleteNoClear(gate);
    NLS::Base::CompleteNoClear(background);
    NLS::Base::CompleteNoClear(middle);
    NLS::Base::CompleteNoClear(target);
    NLS::Base::CompleteNoClear(waiter);

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(std::any_of(
        snapshot.recentViolations.begin(),
        snapshot.recentViolations.end(),
        [](const NLS::Base::JobViolationRecord& record)
        {
            return record.kind == NLS::Base::JobViolationKind::SyncWaitDisallowed;
        }));
}

TEST_F(JobSystemBackgroundTests, BackgroundJobFailureRunsCancelCleanupOnce)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> cancelCount = 0;
    NLS::Base::BackgroundJobDesc desc;
    desc.function = ThrowingJob;
    desc.cancelFunction = CountCancel;
    desc.cancelUserData = &cancelCount;

    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    NLS::Base::Complete(handle);

    EXPECT_TRUE(NLS::Base::IsCompleted(handle));
    EXPECT_EQ(cancelCount.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, BackgroundJobFailureKeepsHandlePendingUntilCancelCleanupReturns)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> cleanupStarted = 0;
    std::atomic<int> cleanupFinished = 0;
    std::atomic<bool> releaseCleanup = false;
    BlockingJobData cleanupData{&cleanupStarted, &cleanupFinished, &releaseCleanup};

    NLS::Base::BackgroundJobDesc desc;
    desc.function = ThrowingJob;
    desc.cancelFunction = BlockingBackgroundCancel;
    desc.cancelUserData = &cleanupData;

    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    ASSERT_NE(handle.id, 0u);

    std::atomic<bool> waitReturned = false;
    std::thread waiter(
        [&]
        {
            NLS::Base::CompleteNoClear(handle);
            waitReturned.store(true, std::memory_order_release);
        });

    for (int attempt = 0; attempt < 200 && cleanupStarted.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_EQ(cleanupStarted.load(std::memory_order_acquire), 1);

    EXPECT_FALSE(NLS::Base::IsCompleted(handle));
    EXPECT_FALSE(waitReturned.load(std::memory_order_acquire));
    EXPECT_EQ(cleanupFinished.load(std::memory_order_acquire), 0);

    releaseCleanup.store(true, std::memory_order_release);
    waiter.join();

    EXPECT_TRUE(NLS::Base::IsCompleted(handle));
    EXPECT_TRUE(waitReturned.load(std::memory_order_acquire));
    EXPECT_EQ(cleanupFinished.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, BackgroundFailureCancelCallbackRetainsBackgroundWorkerIdentity)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobBatchDispatcher gateDispatcher;
    std::atomic<int> gateCounter = 0;
    AtomicCounterData gateData{&gateCounter};
    NLS::Base::JobScheduleDesc gateDesc;
    gateDesc.function = IncrementCounter;
    gateDesc.userData = &gateData;
    auto gate = gateDispatcher.AddJob(gateDesc);
    ASSERT_NE(gate.id, 0u);

    std::atomic<int> blockedCounter = 0;
    AtomicCounterData blockedData{&blockedCounter};
    NLS::Base::BackgroundJobDesc blockedDesc;
    blockedDesc.function = IncrementCounter;
    blockedDesc.userData = &blockedData;
    blockedDesc.dependency = gate;
    auto blockedBackground = NLS::Base::ScheduleBackgroundJob(blockedDesc);
    ASSERT_NE(blockedBackground.id, 0u);

    std::atomic<bool> cancelReturned = false;
    CompleteBackgroundFromCancelData cancelData{&blockedBackground, &cancelReturned};
    NLS::Base::BackgroundJobDesc failingDesc;
    failingDesc.function = ThrowingBackgroundJob;
    failingDesc.cancelFunction = CompleteBackgroundFromCancel;
    failingDesc.cancelUserData = &cancelData;
    auto failing = NLS::Base::ScheduleBackgroundJob(failingDesc);
    ASSERT_NE(failing.id, 0u);

    for (int attempt = 0; attempt < 200 && !cancelReturned.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    ASSERT_TRUE(cancelReturned.load(std::memory_order_acquire));
    EXPECT_EQ(gateCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(blockedCounter.load(std::memory_order_acquire), 0);
    EXPECT_FALSE(NLS::Base::IsCompleted(blockedBackground));

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(std::any_of(
        snapshot.recentViolations.begin(),
        snapshot.recentViolations.end(),
        [](const NLS::Base::JobViolationRecord& record)
        {
            return record.kind == NLS::Base::JobViolationKind::SyncWaitDisallowed;
        }));

    NLS::Base::CompleteNoClear(failing);
    NLS::Base::CompleteNoClear(gate);
    NLS::Base::CompleteNoClear(blockedBackground);
}

TEST_F(JobSystemBackgroundTests, ImmediateShutdownKeepsQueuedBackgroundJobPendingUntilCancelCleanupReturns)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> dependencyCounter = 0;
    AtomicCounterData dependencyData{&dependencyCounter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &dependencyData;
    auto dependency = NLS::Base::ScheduleJob(dependencyDesc);
    ASSERT_NE(dependency.id, 0u);

    std::atomic<int> cleanupStarted = 0;
    std::atomic<int> cleanupFinished = 0;
    std::atomic<bool> releaseCleanup = false;
    BlockingJobData cleanupData{&cleanupStarted, &cleanupFinished, &releaseCleanup};
    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &dependencyData;
    desc.dependency = dependency;
    desc.cancelFunction = BlockingBackgroundCancel;
    desc.cancelUserData = &cleanupData;
    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    ASSERT_NE(handle.id, 0u);

    std::atomic<bool> shutdownReturned = false;
    std::thread shutdownThread(
        [&]
        {
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
            shutdownReturned.store(true, std::memory_order_release);
        });

    for (int attempt = 0; attempt < 200 && cleanupStarted.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_EQ(cleanupStarted.load(std::memory_order_acquire), 1);

    EXPECT_FALSE(NLS::Base::IsCompleted(handle));
    EXPECT_FALSE(shutdownReturned.load(std::memory_order_acquire));
    EXPECT_EQ(cleanupFinished.load(std::memory_order_acquire), 0);

    releaseCleanup.store(true, std::memory_order_release);
    shutdownThread.join();

    EXPECT_TRUE(shutdownReturned.load(std::memory_order_acquire));
    EXPECT_TRUE(NLS::Base::IsCompleted(handle));
    EXPECT_EQ(cleanupFinished.load(std::memory_order_acquire), 1);
    EXPECT_EQ(dependencyCounter.load(std::memory_order_acquire), 0);
}

TEST_F(JobSystemBackgroundTests, ForegroundCallbackRejectsTransitiveBackgroundSelfWait)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobHandle background;
    std::atomic<bool> backgroundReady = false;
    std::atomic<bool> foregroundReturned = false;
    CompleteBackgroundFromForegroundData completeData{&background, &backgroundReady, &foregroundReturned};

    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = CompleteBackgroundFromForeground;
    foregroundDesc.userData = &completeData;
    auto foreground = NLS::Base::ScheduleJob(foregroundDesc);

    std::atomic<int> foregroundDependencyCounter = 0;
    AtomicCounterData foregroundDependencyData{&foregroundDependencyCounter};
    NLS::Base::JobScheduleDesc foregroundDependencyDesc;
    foregroundDependencyDesc.function = IncrementCounter;
    foregroundDependencyDesc.userData = &foregroundDependencyData;
    foregroundDependencyDesc.dependency = foreground;
    auto foregroundDependency = NLS::Base::ScheduleJob(foregroundDependencyDesc);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = foregroundDependency;
    background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    backgroundReady.store(true, std::memory_order_release);
    std::thread runner([] { (void)NLS::Base::ExecuteOneJobQueueJob(); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    while (!foregroundReturned.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::yield();

    const bool returnedBeforeShutdown = foregroundReturned.load(std::memory_order_acquire);
    if (!returnedBeforeShutdown)
        NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
    runner.join();

    EXPECT_TRUE(returnedBeforeShutdown);
    EXPECT_EQ(foregroundDependencyCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 0);
    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(std::any_of(
        snapshot.recentViolations.begin(),
        snapshot.recentViolations.end(),
        [](const NLS::Base::JobViolationRecord& record)
        {
            return record.kind == NLS::Base::JobViolationKind::SyncWaitDisallowed;
        }));
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
}

TEST_F(JobSystemBackgroundTests, MainThreadContinuationRunsOnlyWhenDrained)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::vector<int> events;
    ContinuationData data{&events, 7};

    NLS::Base::MainThreadContinuationDesc desc;
    desc.function = RecordContinuation;
    desc.userData = &data;

    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(desc));
    EXPECT_TRUE(events.empty());

    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 1u);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0], 7);
}

TEST_F(JobSystemBackgroundTests, ContinuationWaitsForDependencyAndPreservesReadyOrder)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    AtomicCounterData jobData{&counter};
    NLS::Base::JobScheduleDesc jobDesc;
    jobDesc.function = IncrementCounter;
    jobDesc.userData = &jobData;
    auto dependency = NLS::Base::ScheduleJob(jobDesc);

    std::vector<int> events;
    ContinuationData dependent{&events, 2};
    ContinuationData ready{&events, 1};

    NLS::Base::MainThreadContinuationDesc dependentDesc;
    dependentDesc.function = RecordContinuation;
    dependentDesc.userData = &dependent;
    dependentDesc.dependency = dependency;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(dependentDesc));

    NLS::Base::MainThreadContinuationDesc readyDesc;
    readyDesc.function = RecordContinuation;
    readyDesc.userData = &ready;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(readyDesc));

    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 1u);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0], 1);

    NLS::Base::Complete(dependency);
    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 1u);
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[1], 2);
}

TEST_F(JobSystemBackgroundTests, ContinuationWithFailedForegroundDependencyDoesNotBlockLaterReadyContinuation)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobScheduleDesc failedDesc;
    failedDesc.function = ThrowingJob;
    auto failedDependency = NLS::Base::ScheduleJob(failedDesc);
    ASSERT_NE(failedDependency.id, 0u);
    NLS::Base::CompleteNoClear(failedDependency);

    std::vector<int> events;
    ContinuationData blocked{&events, 9};
    ContinuationData ready{&events, 4};

    NLS::Base::MainThreadContinuationDesc blockedDesc;
    blockedDesc.function = RecordContinuation;
    blockedDesc.userData = &blocked;
    blockedDesc.dependency = failedDependency;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(blockedDesc));

    NLS::Base::MainThreadContinuationDesc readyDesc;
    readyDesc.function = RecordContinuation;
    readyDesc.userData = &ready;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(readyDesc));

    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 1u);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0], 4);
}

TEST_F(JobSystemBackgroundTests, FailedForegroundDependencyContinuationIsRetiredAndReleasesRetainedStatus)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobScheduleDesc failedDesc;
    failedDesc.function = ThrowingJob;
    auto failedDependency = NLS::Base::ScheduleJob(failedDesc);
    ASSERT_NE(failedDependency.id, 0u);
    NLS::Base::CompleteNoClear(failedDependency);

    std::vector<int> events;
    ContinuationData blocked{&events, 9};
    NLS::Base::MainThreadContinuationDesc blockedDesc;
    blockedDesc.function = RecordContinuation;
    blockedDesc.userData = &blocked;
    blockedDesc.dependency = failedDependency;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(blockedDesc));

    std::atomic<int> churnCounter = 0;
    AtomicCounterData churnData{&churnCounter};
    NLS::Base::JobScheduleDesc churnDesc;
    churnDesc.function = IncrementCounter;
    churnDesc.userData = &churnData;
    for (int index = 0; index < 5000; ++index)
    {
        auto churn = NLS::Base::ScheduleJob(churnDesc);
        NLS::Base::Complete(churn);
    }

    ASSERT_EQ(
        NLS::Base::GetJobCompletionStatus(failedDependency),
        NLS::Base::JobCompletionStatus::Failed);
    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 0u);
    EXPECT_TRUE(events.empty());
    EXPECT_EQ(
        NLS::Base::GetJobCompletionStatus(failedDependency),
        NLS::Base::JobCompletionStatus::Unknown);
}

TEST_F(JobSystemBackgroundTests, ContinuationRetainsForegroundDependencyStatusAfterRetiredHistoryPrune)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> dependencyCounter = 0;
    AtomicCounterData dependencyData{&dependencyCounter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &dependencyData;
    auto dependency = NLS::Base::ScheduleJob(dependencyDesc);
    ASSERT_NE(dependency.id, 0u);

    std::vector<int> events;
    ContinuationData continuationData{&events, 11};
    NLS::Base::MainThreadContinuationDesc continuationDesc;
    continuationDesc.function = RecordContinuation;
    continuationDesc.userData = &continuationData;
    continuationDesc.dependency = dependency;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(continuationDesc));

    NLS::Base::CompleteNoClear(dependency);
    ASSERT_TRUE(NLS::Base::IsCompleted(dependency));

    std::atomic<int> churnCounter = 0;
    AtomicCounterData churnData{&churnCounter};
    NLS::Base::JobScheduleDesc churnDesc;
    churnDesc.function = IncrementCounter;
    churnDesc.userData = &churnData;
    for (int index = 0; index < 5000; ++index)
    {
        auto churn = NLS::Base::ScheduleJob(churnDesc);
        NLS::Base::Complete(churn);
    }

    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 1u);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0], 11);
}

TEST_F(JobSystemBackgroundTests, ShutdownDrainWaitsForAcceptedBackgroundJobs)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> started = 0;
    std::atomic<int> finished = 0;
    std::atomic<bool> release = false;
    BlockingJobData data{&started, &finished, &release};

    NLS::Base::BackgroundJobDesc desc;
    desc.function = BlockingBackgroundJob;
    desc.userData = &data;
    auto handle = NLS::Base::ScheduleBackgroundJob(desc);

    for (int attempt = 0; attempt < 200 && started.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    ASSERT_EQ(started.load(std::memory_order_acquire), 1);

    std::thread shutdownThread(
        []
        {
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
        });

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_EQ(finished.load(std::memory_order_acquire), 0);

    release.store(true, std::memory_order_release);
    shutdownThread.join();

    EXPECT_EQ(finished.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::IsCompleted(handle));
}

TEST_F(JobSystemBackgroundTests, ShutdownImmediateRunsCancelForQueuedBackgroundJobs)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    AtomicCounterData data{&counter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &data;
    const auto dependency = NLS::Base::ScheduleJob(dependencyDesc);

    std::atomic<int> cancelled = 0;
    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    desc.cancelFunction = CountCancel;
    desc.cancelUserData = &cancelled;
    desc.dependency = dependency;
    const auto background = NLS::Base::ScheduleBackgroundJob(desc);
    ASSERT_NE(background.id, 0u);

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);

    EXPECT_EQ(counter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(cancelled.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::IsCompleted(background));
}

TEST_F(JobSystemBackgroundTests, ImmediateShutdownReleasesRetainedBackgroundDependencyForCancelledForegroundJob)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    const auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);
    NLS::Base::CompleteNoClear(background);
    ASSERT_EQ(backgroundCounter.load(std::memory_order_acquire), 1);

    std::atomic<int> foregroundCounter = 0;
    AtomicCounterData foregroundData{&foregroundCounter};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = IncrementCounter;
    foregroundDesc.userData = &foregroundData;
    foregroundDesc.dependency = background;
    const auto foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);

    EXPECT_EQ(foregroundCounter.load(std::memory_order_acquire), 0);
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    EXPECT_EQ(
        NLS::Base::GetJobCompletionStatus(background),
        NLS::Base::JobCompletionStatus::Unknown);
}

TEST_F(JobSystemBackgroundTests, ImmediateShutdownDoesNotReportRunningBackgroundJobCompleteBeforeItReturns)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> started = 0;
    std::atomic<int> finished = 0;
    std::atomic<bool> release = false;
    BlockingJobData data{&started, &finished, &release};

    NLS::Base::BackgroundJobDesc desc;
    desc.function = BlockingBackgroundJob;
    desc.userData = &data;
    const auto background = NLS::Base::ScheduleBackgroundJob(desc);
    ASSERT_NE(background.id, 0u);

    for (int attempt = 0; attempt < 200 && started.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_EQ(started.load(std::memory_order_acquire), 1);

    std::thread shutdownThread(
        []
        {
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
        });

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_FALSE(NLS::Base::IsCompleted(background));

    release.store(true, std::memory_order_release);
    shutdownThread.join();

    EXPECT_EQ(finished.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::IsCompleted(background));
}

TEST_F(JobSystemBackgroundTests, CompletingBackgroundJobRunsZeroWorkerShortDependency)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> shortCounter = 0;
    AtomicCounterData shortData{&shortCounter};
    NLS::Base::JobScheduleDesc shortDesc;
    shortDesc.function = IncrementCounter;
    shortDesc.userData = &shortData;
    auto dependency = NLS::Base::ScheduleJob(shortDesc);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = dependency;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);

    NLS::Base::Complete(background);

    EXPECT_EQ(shortCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::IsCompleted(dependency));
}

TEST_F(JobSystemBackgroundTests, ShutdownDrainPreservesForegroundDependencyForBackgroundJob)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 1u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<bool> release = false;
    std::atomic<bool> flag = false;
    ReleaseFlagData foregroundData{&release, &flag};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = SetFlagAfterReleaseJob;
    foregroundDesc.userData = &foregroundData;
    const auto foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    std::atomic<bool> observed = false;
    FlagJobData backgroundData{&flag, &observed};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = ObserveFlag;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = foreground;
    const auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    std::thread shutdownThread(
        []
        {
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
        });

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_FALSE(observed.load(std::memory_order_acquire));

    release.store(true, std::memory_order_release);
    shutdownThread.join();

    EXPECT_TRUE(flag.load(std::memory_order_acquire));
    EXPECT_TRUE(observed.load(std::memory_order_acquire));
    EXPECT_TRUE(NLS::Base::IsCompleted(foreground));
    EXPECT_TRUE(NLS::Base::IsCompleted(background));
}

TEST_F(JobSystemBackgroundTests, ShutdownDrainKicksPendingForegroundDependencyForBackgroundJob)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> foregroundCounter = 0;
    AtomicCounterData foregroundData{&foregroundCounter};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = IncrementCounter;
    foregroundDesc.userData = &foregroundData;

    NLS::Base::JobBatchDispatcher dispatcher;
    const auto foreground = dispatcher.AddJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = foreground;
    const auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    std::atomic<bool> shutdownFinished = false;
    std::thread shutdownThread(
        [&shutdownFinished]
        {
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
            shutdownFinished.store(true, std::memory_order_release);
        });

    for (int attempt = 0; attempt < 200 && !shutdownFinished.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    const bool finishedWithoutExternalKick = shutdownFinished.load(std::memory_order_acquire);
    if (!finishedWithoutExternalKick)
        dispatcher.Kick();

    shutdownThread.join();

    EXPECT_TRUE(finishedWithoutExternalKick);
    EXPECT_EQ(foregroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::IsCompleted(foreground));
    EXPECT_TRUE(NLS::Base::IsCompleted(background));
}

TEST_F(JobSystemBackgroundTests, ForegroundJobWaitsForBackgroundDependency)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> started = 0;
    std::atomic<int> finished = 0;
    std::atomic<bool> release = false;
    BlockingJobData backgroundData{&started, &finished, &release};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = SetFlagAfterRelease;
    backgroundDesc.userData = &backgroundData;
    const auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);

    for (int attempt = 0; attempt < 200 && started.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_EQ(started.load(std::memory_order_acquire), 1);

    std::atomic<bool> observed = false;
    FlagJobData foregroundData{&release, &observed};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = ObserveFlag;
    foregroundDesc.userData = &foregroundData;
    foregroundDesc.dependency = background;
    auto foreground = NLS::Base::ScheduleJob(foregroundDesc);

    EXPECT_FALSE(NLS::Base::ExecuteOneJobQueueJob());
    EXPECT_FALSE(observed.load(std::memory_order_acquire));

    release.store(true, std::memory_order_release);
    NLS::Base::Complete(foreground);

    EXPECT_EQ(finished.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(observed.load(std::memory_order_acquire));
}

TEST_F(JobSystemBackgroundTests, ForegroundFanInWaitsForBackgroundDependencyAfterLocalDependency)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 1u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> localCounter = 0;
    AtomicCounterData localData{&localCounter};
    NLS::Base::JobScheduleDesc localDesc;
    localDesc.function = IncrementCounter;
    localDesc.userData = &localData;
    const auto local = NLS::Base::ScheduleJob(localDesc);
    ASSERT_NE(local.id, 0u);

    std::atomic<int> finished = 0;
    AtomicCounterData backgroundData{&finished};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    const auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    const NLS::Base::JobHandle dependencies[] = {local, background};
    NLS::Base::JobBatchDispatcher dispatcher;
    const auto fanIn = NLS::Base::ScheduleMultiDependencyJob(
        dispatcher,
        dependencies,
        std::size(dependencies));
    ASSERT_NE(fanIn.id, 0u);

    NLS::Base::CompleteNoClear(fanIn);

    EXPECT_EQ(localCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(finished.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::IsCompleted(fanIn));
}

TEST_F(JobSystemBackgroundTests, ShutdownDrainPreservesBackgroundDependencyForForegroundJob)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<bool> release = false;
    std::atomic<int> started = 0;
    std::atomic<int> finished = 0;
    BlockingJobData backgroundData{&started, &finished, &release};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = BlockingBackgroundJob;
    backgroundDesc.userData = &backgroundData;
    const auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    for (int attempt = 0; attempt < 200 && started.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_EQ(started.load(std::memory_order_acquire), 1);

    std::atomic<int> foregroundCounter = 0;
    AtomicCounterData foregroundData{&foregroundCounter};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = IncrementCounter;
    foregroundDesc.userData = &foregroundData;
    foregroundDesc.dependency = background;
    const auto foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    std::thread shutdownThread(
        []
        {
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
        });

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_EQ(foregroundCounter.load(std::memory_order_acquire), 0);

    release.store(true, std::memory_order_release);
    shutdownThread.join();

    EXPECT_EQ(finished.load(std::memory_order_acquire), 1);
    EXPECT_EQ(foregroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::IsCompleted(background));
    EXPECT_TRUE(NLS::Base::IsCompleted(foreground));
}

TEST_F(JobSystemBackgroundTests, ShutdownDrainDoesNotRunMainThreadContinuations)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::vector<int> events;
    ContinuationData data{&events, 17};
    NLS::Base::MainThreadContinuationDesc desc;
    desc.function = RecordContinuation;
    desc.userData = &data;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(desc));

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);

    EXPECT_TRUE(events.empty());
}

TEST_F(JobSystemBackgroundTests, ForegroundCompleteHelpsForegroundDependencyOfBackgroundDependency)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> dependencyCounter = 0;
    AtomicCounterData dependencyData{&dependencyCounter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &dependencyData;
    auto foregroundDependency = NLS::Base::ScheduleJob(dependencyDesc);
    ASSERT_NE(foregroundDependency.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = foregroundDependency;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    std::atomic<int> targetCounter = 0;
    AtomicCounterData targetData{&targetCounter};
    NLS::Base::JobScheduleDesc targetDesc;
    targetDesc.function = IncrementCounter;
    targetDesc.userData = &targetData;
    targetDesc.dependency = background;
    auto target = NLS::Base::ScheduleJob(targetDesc);
    ASSERT_NE(target.id, 0u);

    std::atomic<bool> completeReturned = false;
    std::thread waiter(
        [&]
        {
            NLS::Base::CompleteNoClear(target);
            completeReturned.store(true, std::memory_order_release);
        });

    for (int attempt = 0; attempt < 200 && !completeReturned.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    const bool returnedWithoutExternalHelp = completeReturned.load(std::memory_order_acquire);
    if (!returnedWithoutExternalHelp)
    {
        while (!completeReturned.load(std::memory_order_acquire))
        {
            (void)NLS::Base::ExecuteOneJobQueueJob();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    waiter.join();

    EXPECT_TRUE(returnedWithoutExternalHelp);
    EXPECT_EQ(dependencyCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(targetCounter.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, BackgroundCompleteHelpsAllForegroundFanInDependencies)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> firstCounter = 0;
    std::atomic<int> secondCounter = 0;
    AtomicCounterData firstData{&firstCounter};
    AtomicCounterData secondData{&secondCounter};
    NLS::Base::JobScheduleDesc firstDesc;
    firstDesc.function = IncrementCounter;
    firstDesc.userData = &firstData;
    auto first = NLS::Base::ScheduleJob(firstDesc);
    NLS::Base::JobScheduleDesc secondDesc;
    secondDesc.function = IncrementCounter;
    secondDesc.userData = &secondData;
    auto second = NLS::Base::ScheduleJob(secondDesc);

    NLS::Base::JobBatchDispatcher dispatcher;
    const NLS::Base::JobHandle dependencies[] = {first, second};
    auto fanIn = NLS::Base::ScheduleMultiDependencyJob(dispatcher, dependencies, std::size(dependencies));
    ASSERT_NE(fanIn.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = fanIn;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    NLS::Base::Complete(background);

    EXPECT_EQ(firstCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(secondCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(NLS::Base::IsCompleted(fanIn));
}

TEST_F(JobSystemBackgroundTests, BackgroundWorkerCountZeroStillRunsBackgroundJobs)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 0u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    AtomicCounterData data{&counter};
    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    ASSERT_NE(handle.id, 0u);

    NLS::Base::Complete(handle);

    EXPECT_EQ(counter.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, ThrowingCancelAndContinuationCallbacksDoNotEscapeShutdown)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> dependencyCounter = 0;
    AtomicCounterData dependencyData{&dependencyCounter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &dependencyData;
    auto dependency = NLS::Base::ScheduleJob(dependencyDesc);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.cancelFunction = ThrowingCancel;
    backgroundDesc.dependency = dependency;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    NLS::Base::MainThreadContinuationDesc continuationDesc;
    continuationDesc.function = ThrowingContinuation;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(continuationDesc));

    EXPECT_NO_THROW(NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate));
    EXPECT_TRUE(NLS::Base::IsCompleted(background));
}

TEST_F(JobSystemBackgroundTests, ForegroundDependentDoesNotRunAfterBackgroundDependencyFails)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = ThrowingJob;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    std::atomic<int> foregroundCounter = 0;
    AtomicCounterData foregroundData{&foregroundCounter};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = IncrementCounter;
    foregroundDesc.userData = &foregroundData;
    foregroundDesc.dependency = background;
    auto foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    NLS::Base::Complete(foreground);

    EXPECT_TRUE(NLS::Base::IsCompleted(background));
    EXPECT_EQ(foregroundCounter.load(std::memory_order_acquire), 0);
}

TEST_F(JobSystemBackgroundTests, BackgroundDependentDoesNotRunAfterForegroundDependencyFails)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = ThrowingJob;
    auto foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    std::atomic<int> cancelled = 0;
    backgroundDesc.cancelFunction = CountCancel;
    backgroundDesc.cancelUserData = &cancelled;
    backgroundDesc.dependency = foreground;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    NLS::Base::Complete(background);

    EXPECT_TRUE(NLS::Base::IsCompleted(foreground));
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(cancelled.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, BackgroundJobWithAlreadyFailedDependencyCancelsWithoutRunning)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = ThrowingJob;
    auto foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);
    NLS::Base::CompleteNoClear(foreground);

    std::atomic<int> backgroundCounter = 0;
    std::atomic<int> cancelled = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.cancelFunction = CountCancel;
    backgroundDesc.cancelUserData = &cancelled;
    backgroundDesc.dependency = foreground;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    NLS::Base::Complete(background);

    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(cancelled.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, BackgroundJobRejectsUnknownDependencyHandle)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    AtomicCounterData data{&counter};
    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    desc.dependency = {0x1234u, 77u};

    const auto handle = NLS::Base::ScheduleBackgroundJob(desc);

    EXPECT_EQ(handle.id, 0u);
    EXPECT_EQ(counter.load(std::memory_order_acquire), 0);
}

TEST_F(JobSystemBackgroundTests, MainThreadContinuationRejectsUnknownDependencyHandle)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::vector<int> events;
    ContinuationData data{&events, 3};
    NLS::Base::MainThreadContinuationDesc desc;
    desc.function = RecordContinuation;
    desc.userData = &data;
    desc.dependency = {0x1234u, 77u};

    EXPECT_FALSE(NLS::Base::ScheduleMainThreadContinuation(desc));
    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 0u);
    EXPECT_TRUE(events.empty());
}

TEST_F(JobSystemBackgroundTests, StaleHandleFromPreviousInitializationDoesNotAliasNewBackgroundJob)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> oldCounter = 0;
    AtomicCounterData oldData{&oldCounter};
    NLS::Base::BackgroundJobDesc oldDesc;
    oldDesc.function = IncrementCounter;
    oldDesc.userData = &oldData;
    const auto staleHandle = NLS::Base::ScheduleBackgroundJob(oldDesc);
    ASSERT_NE(staleHandle.id, 0u);

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);

    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> newCounter = 0;
    AtomicCounterData newData{&newCounter};
    NLS::Base::BackgroundJobDesc newDesc;
    newDesc.function = IncrementCounter;
    newDesc.userData = &newData;
    const auto newHandle = NLS::Base::ScheduleBackgroundJob(newDesc);
    ASSERT_NE(newHandle.id, 0u);

    EXPECT_NE(staleHandle.generation, newHandle.generation);
    EXPECT_FALSE(NLS::Base::IsKnownJobHandle(staleHandle));
    EXPECT_TRUE(NLS::Base::IsKnownJobHandle(newHandle));

    auto handleToComplete = newHandle;
    NLS::Base::Complete(handleToComplete);
    EXPECT_EQ(newCounter.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, BackgroundCallbackDoesNotDeadlockCompletingForegroundJobThatDependsOnIt)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobHandle foreground;
    std::atomic<bool> backgroundReturned = false;
    CompleteForegroundFromBackgroundData backgroundData{&foreground, &backgroundReturned};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = CompleteForegroundFromBackground;
    backgroundDesc.userData = &backgroundData;
    const auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    std::atomic<int> foregroundCounter = 0;
    AtomicCounterData foregroundData{&foregroundCounter};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = IncrementCounter;
    foregroundDesc.userData = &foregroundData;
    foregroundDesc.dependency = background;
    foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    for (int attempt = 0; attempt < 200 && !backgroundReturned.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    EXPECT_TRUE(backgroundReturned.load(std::memory_order_acquire));
    NLS::Base::Complete(foreground);
    EXPECT_EQ(foregroundCounter.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, CompletingBackgroundJobDoesNotRunUnrelatedForegroundWork)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> unrelatedCounter = 0;
    AtomicCounterData unrelatedData{&unrelatedCounter};
    NLS::Base::JobScheduleDesc unrelatedDesc;
    unrelatedDesc.function = IncrementCounter;
    unrelatedDesc.userData = &unrelatedData;
    auto unrelated = NLS::Base::ScheduleJob(unrelatedDesc);
    ASSERT_NE(unrelated.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    NLS::Base::Complete(background);

    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(unrelatedCounter.load(std::memory_order_acquire), 0);

    NLS::Base::Complete(unrelated);
    EXPECT_EQ(unrelatedCounter.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, CompletingBackgroundJobDoesNotRunUnrelatedGuaranteedNoSyncForegroundWork)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> unrelatedCounter = 0;
    AtomicCounterData unrelatedData{&unrelatedCounter};
    NLS::Base::JobScheduleDesc unrelatedDesc;
    unrelatedDesc.function = IncrementCounter;
    unrelatedDesc.userData = &unrelatedData;
    unrelatedDesc.priority = NLS::Base::JobPriority::High;
    unrelatedDesc.safetyPolicy = NLS::Base::JobSafetyPolicy::GuaranteedNoSyncWait;
    auto unrelated = NLS::Base::ScheduleJob(unrelatedDesc);
    ASSERT_NE(unrelated.id, 0u);

    std::atomic<int> dependencyCounter = 0;
    AtomicCounterData dependencyData{&dependencyCounter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &dependencyData;
    auto dependency = NLS::Base::ScheduleJob(dependencyDesc);
    ASSERT_NE(dependency.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = dependency;
    auto background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);

    NLS::Base::Complete(background);

    EXPECT_EQ(dependencyCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(unrelatedCounter.load(std::memory_order_acquire), 0);
    EXPECT_FALSE(NLS::Base::IsCompleted(unrelated));

    NLS::Base::Complete(unrelated);
    EXPECT_EQ(unrelatedCounter.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, CompletingBackgroundJobDoesNotHelpUnrelatedBackgroundForegroundDependency)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> targetDependencyCounter = 0;
    AtomicCounterData targetDependencyData{&targetDependencyCounter};
    NLS::Base::JobScheduleDesc targetDependencyDesc;
    targetDependencyDesc.function = IncrementCounter;
    targetDependencyDesc.userData = &targetDependencyData;
    auto targetDependency = NLS::Base::ScheduleJob(targetDependencyDesc);
    ASSERT_NE(targetDependency.id, 0u);

    std::atomic<int> targetBackgroundCounter = 0;
    AtomicCounterData targetBackgroundData{&targetBackgroundCounter};
    NLS::Base::BackgroundJobDesc targetBackgroundDesc;
    targetBackgroundDesc.function = IncrementCounter;
    targetBackgroundDesc.userData = &targetBackgroundData;
    targetBackgroundDesc.dependency = targetDependency;
    auto targetBackground = NLS::Base::ScheduleBackgroundJob(targetBackgroundDesc);
    ASSERT_NE(targetBackground.id, 0u);

    std::atomic<int> unrelatedDependencyCounter = 0;
    AtomicCounterData unrelatedDependencyData{&unrelatedDependencyCounter};
    NLS::Base::JobScheduleDesc unrelatedDependencyDesc;
    unrelatedDependencyDesc.function = IncrementCounter;
    unrelatedDependencyDesc.userData = &unrelatedDependencyData;
    auto unrelatedDependency = NLS::Base::ScheduleJob(unrelatedDependencyDesc);
    ASSERT_NE(unrelatedDependency.id, 0u);

    std::atomic<int> unrelatedBackgroundCounter = 0;
    AtomicCounterData unrelatedBackgroundData{&unrelatedBackgroundCounter};
    NLS::Base::BackgroundJobDesc unrelatedBackgroundDesc;
    unrelatedBackgroundDesc.function = IncrementCounter;
    unrelatedBackgroundDesc.userData = &unrelatedBackgroundData;
    unrelatedBackgroundDesc.dependency = unrelatedDependency;
    auto unrelatedBackground = NLS::Base::ScheduleBackgroundJob(unrelatedBackgroundDesc);
    ASSERT_NE(unrelatedBackground.id, 0u);

    NLS::Base::Complete(targetBackground);

    EXPECT_EQ(targetDependencyCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(targetBackgroundCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(unrelatedDependencyCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(unrelatedBackgroundCounter.load(std::memory_order_acquire), 0);
    EXPECT_FALSE(NLS::Base::IsCompleted(unrelatedBackground));

    NLS::Base::CompleteNoClear(unrelatedDependency);
    NLS::Base::CompleteNoClear(unrelatedBackground);
}

TEST_F(JobSystemBackgroundTests, CompletingBackgroundJobDoesNotRunUnrelatedBackgroundCancelCleanup)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> blockerStarted = 0;
    std::atomic<int> blockerFinished = 0;
    std::atomic<bool> releaseBlocker = false;
    BlockingJobData blockerData{&blockerStarted, &blockerFinished, &releaseBlocker};
    NLS::Base::BackgroundJobDesc blockerDesc;
    blockerDesc.function = BlockingBackgroundJob;
    blockerDesc.userData = &blockerData;
    auto blocker = NLS::Base::ScheduleBackgroundJob(blockerDesc);
    ASSERT_NE(blocker.id, 0u);
    for (int attempt = 0; attempt < 200 && blockerStarted.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_EQ(blockerStarted.load(std::memory_order_acquire), 1);

    std::atomic<int> targetDependencyCounter = 0;
    AtomicCounterData targetDependencyData{&targetDependencyCounter};
    NLS::Base::JobScheduleDesc targetDependencyDesc;
    targetDependencyDesc.function = IncrementCounter;
    targetDependencyDesc.userData = &targetDependencyData;
    auto targetDependency = NLS::Base::ScheduleJob(targetDependencyDesc);
    ASSERT_NE(targetDependency.id, 0u);

    std::atomic<int> targetCounter = 0;
    AtomicCounterData targetData{&targetCounter};
    NLS::Base::BackgroundJobDesc targetDesc;
    targetDesc.function = IncrementCounter;
    targetDesc.userData = &targetData;
    targetDesc.dependency = targetDependency;
    auto targetBackground = NLS::Base::ScheduleBackgroundJob(targetDesc);
    ASSERT_NE(targetBackground.id, 0u);

    NLS::Base::JobScheduleDesc failingDependencyDesc;
    failingDependencyDesc.function = ThrowingJob;
    auto failingDependency = NLS::Base::ScheduleJob(failingDependencyDesc);
    ASSERT_NE(failingDependency.id, 0u);

    std::atomic<int> cancelStarted = 0;
    NLS::Base::BackgroundJobDesc unrelatedDesc;
    unrelatedDesc.function = IncrementCounter;
    unrelatedDesc.userData = &targetData;
    unrelatedDesc.cancelFunction = CountCancel;
    unrelatedDesc.cancelUserData = &cancelStarted;
    unrelatedDesc.dependency = failingDependency;
    auto unrelatedBackground = NLS::Base::ScheduleBackgroundJob(unrelatedDesc);
    ASSERT_NE(unrelatedBackground.id, 0u);
    NLS::Base::CompleteNoClear(failingDependency);

    std::atomic<bool> targetCompleteReturned = false;
    std::thread targetWaiter(
        [&]
        {
            NLS::Base::Complete(targetBackground);
            targetCompleteReturned.store(true, std::memory_order_release);
        });

    for (int attempt = 0; attempt < 200 && targetDependencyCounter.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_EQ(targetDependencyCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(cancelStarted.load(std::memory_order_acquire), 0);

    releaseBlocker.store(true, std::memory_order_release);
    targetWaiter.join();

    EXPECT_EQ(targetCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(blockerFinished.load(std::memory_order_acquire), 1);
    EXPECT_TRUE(targetCompleteReturned.load(std::memory_order_acquire));

    NLS::Base::CompleteNoClear(unrelatedBackground);
}

TEST_F(JobSystemBackgroundTests, CompletingBackgroundJobDoesNotRunUnrelatedForegroundExternalCancelCleanup)
{
    constexpr auto kBackgroundStartTimeout = std::chrono::seconds(5);
    auto waitUntil = [](auto&& predicate, const std::chrono::steady_clock::duration timeout)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!predicate())
        {
            if (std::chrono::steady_clock::now() >= deadline)
                return false;
            std::this_thread::yield();
        }

        return true;
    };

    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> failingBackgroundStarted = 0;
    std::atomic<bool> releaseFailingBackground = false;
    BlockingThrowingBackgroundData failingBackgroundData{&failingBackgroundStarted, &releaseFailingBackground};
    NLS::Base::BackgroundJobDesc failingBackgroundDesc;
    failingBackgroundDesc.function = ThrowingBackgroundJobAfterRelease;
    failingBackgroundDesc.userData = &failingBackgroundData;
    auto failingBackground = NLS::Base::ScheduleBackgroundJob(failingBackgroundDesc);
    ASSERT_NE(failingBackground.id, 0u);
    if (!waitUntil(
            [&failingBackgroundStarted]
            {
                return failingBackgroundStarted.load(std::memory_order_acquire) == 1;
            },
            kBackgroundStartTimeout))
    {
        releaseFailingBackground.store(true, std::memory_order_release);
        NLS::Base::CompleteNoClear(failingBackground);
        FAIL() << "Expected unrelated failing background dependency to start before scheduling its foreground waiter.";
    }

    std::atomic<int> unrelatedForegroundRuns = 0;
    std::atomic<int> unrelatedForegroundCancelCount = 0;
    AtomicCounterData unrelatedForegroundData{&unrelatedForegroundRuns};
    NLS::Base::JobScheduleDesc unrelatedForegroundDesc;
    unrelatedForegroundDesc.function = IncrementCounter;
    unrelatedForegroundDesc.userData = &unrelatedForegroundData;
    unrelatedForegroundDesc.cancelFunction = CountCancel;
    unrelatedForegroundDesc.cancelUserData = &unrelatedForegroundCancelCount;
    unrelatedForegroundDesc.dependency = failingBackground;
    auto unrelatedForeground = NLS::Base::ScheduleJob(unrelatedForegroundDesc);
    if (unrelatedForeground.id == 0u)
    {
        releaseFailingBackground.store(true, std::memory_order_release);
        NLS::Base::CompleteNoClear(failingBackground);
        FAIL() << "Expected unrelated foreground waiter to be scheduled before releasing its failing dependency.";
    }

    releaseFailingBackground.store(true, std::memory_order_release);
    NLS::Base::CompleteNoClear(failingBackground);
    EXPECT_EQ(unrelatedForegroundCancelCount.load(std::memory_order_acquire), 0);

    std::atomic<int> targetDependencyCounter = 0;
    AtomicCounterData targetDependencyData{&targetDependencyCounter};
    NLS::Base::JobScheduleDesc targetDependencyDesc;
    targetDependencyDesc.function = IncrementCounter;
    targetDependencyDesc.userData = &targetDependencyData;
    auto targetDependency = NLS::Base::ScheduleJob(targetDependencyDesc);
    ASSERT_NE(targetDependency.id, 0u);

    std::atomic<int> targetCounter = 0;
    AtomicCounterData targetData{&targetCounter};
    NLS::Base::BackgroundJobDesc targetBackgroundDesc;
    targetBackgroundDesc.function = IncrementCounter;
    targetBackgroundDesc.userData = &targetData;
    targetBackgroundDesc.dependency = targetDependency;
    auto targetBackground = NLS::Base::ScheduleBackgroundJob(targetBackgroundDesc);
    ASSERT_NE(targetBackground.id, 0u);

    NLS::Base::Complete(targetBackground);

    EXPECT_EQ(targetDependencyCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(targetCounter.load(std::memory_order_acquire), 1);
    EXPECT_EQ(unrelatedForegroundRuns.load(std::memory_order_acquire), 0);
    EXPECT_EQ(unrelatedForegroundCancelCount.load(std::memory_order_acquire), 0);

    NLS::Base::CompleteNoClear(unrelatedForeground);
    EXPECT_EQ(unrelatedForegroundCancelCount.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, HelpedForegroundCallbackOnBackgroundWorkerRejectsBackgroundWait)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> gateCounter = 0;
    AtomicCounterData gateData{&gateCounter};
    NLS::Base::JobScheduleDesc gateDesc;
    gateDesc.function = IncrementCounter;
    gateDesc.userData = &gateData;
    NLS::Base::JobBatchDispatcher gateDispatcher;
    auto gate = gateDispatcher.AddJob(gateDesc);
    ASSERT_NE(gate.id, 0u);

    std::atomic<int> blockedCounter = 0;
    AtomicCounterData blockedData{&blockedCounter};
    NLS::Base::BackgroundJobDesc blockedDesc;
    blockedDesc.function = IncrementCounter;
    blockedDesc.userData = &blockedData;
    blockedDesc.dependency = gate;
    auto blockedBackground = NLS::Base::ScheduleBackgroundJob(blockedDesc);
    ASSERT_NE(blockedBackground.id, 0u);

    std::atomic<bool> foregroundReturned = false;
    CompleteBackgroundFromHelpedForegroundData foregroundData{&blockedBackground, &foregroundReturned};
    NLS::Base::JobScheduleDesc foregroundDependencyDesc;
    foregroundDependencyDesc.function = CompleteBackgroundFromHelpedForeground;
    foregroundDependencyDesc.userData = &foregroundData;
    auto foregroundDependency = NLS::Base::ScheduleJob(foregroundDependencyDesc);
    ASSERT_NE(foregroundDependency.id, 0u);

    std::atomic<bool> helperReturned = false;
    NLS::Base::BackgroundJobDesc helperDesc;
    helperDesc.function = [](void* userData)
    {
        auto* returned = static_cast<std::atomic<bool>*>(userData);
        (void)NLS::Base::ExecuteOneJobQueueJob();
        returned->store(true, std::memory_order_release);
    };
    helperDesc.userData = &helperReturned;
    auto helper = NLS::Base::ScheduleBackgroundJob(helperDesc);
    ASSERT_NE(helper.id, 0u);

    for (int attempt = 0; attempt < 5000 && !foregroundReturned.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_TRUE(foregroundReturned.load(std::memory_order_acquire));
    EXPECT_TRUE(helperReturned.load(std::memory_order_acquire));

    EXPECT_EQ(gateCounter.load(std::memory_order_acquire), 0);
    EXPECT_EQ(blockedCounter.load(std::memory_order_acquire), 0);
    EXPECT_FALSE(NLS::Base::IsCompleted(blockedBackground));

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(std::any_of(
        snapshot.recentViolations.begin(),
        snapshot.recentViolations.end(),
        [](const NLS::Base::JobViolationRecord& record)
        {
            return record.kind == NLS::Base::JobViolationKind::SyncWaitDisallowed;
        }));

    NLS::Base::CompleteNoClear(helper);
    NLS::Base::CompleteNoClear(gate);
    NLS::Base::CompleteNoClear(blockedBackground);
}

TEST_F(JobSystemBackgroundTests, ForegroundCallbackDoesNotDeadlockCompletingBackgroundJobThatDependsOnIt)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 1u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobHandle background;
    std::atomic<bool> backgroundReady = false;
    std::atomic<bool> foregroundReturned = false;
    CompleteBackgroundFromForegroundData foregroundData{&background, &backgroundReady, &foregroundReturned};
    NLS::Base::JobScheduleDesc foregroundDesc;
    foregroundDesc.function = CompleteBackgroundFromForeground;
    foregroundDesc.userData = &foregroundData;
    const auto foreground = NLS::Base::ScheduleJob(foregroundDesc);
    ASSERT_NE(foreground.id, 0u);

    std::atomic<int> backgroundCounter = 0;
    AtomicCounterData backgroundData{&backgroundCounter};
    NLS::Base::BackgroundJobDesc backgroundDesc;
    backgroundDesc.function = IncrementCounter;
    backgroundDesc.userData = &backgroundData;
    backgroundDesc.dependency = foreground;
    background = NLS::Base::ScheduleBackgroundJob(backgroundDesc);
    ASSERT_NE(background.id, 0u);
    backgroundReady.store(true, std::memory_order_release);

    for (int attempt = 0; attempt < 200 && !foregroundReturned.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    EXPECT_TRUE(foregroundReturned.load(std::memory_order_acquire));
    NLS::Base::Complete(background);
    EXPECT_EQ(backgroundCounter.load(std::memory_order_acquire), 1);
}

TEST_F(JobSystemBackgroundTests, HighPriorityBackgroundJobRunsBeforeEarlierNormalJob)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> blockerStarted = 0;
    std::atomic<int> blockerFinished = 0;
    std::atomic<bool> releaseBlocker = false;
    BlockingJobData blockerData{&blockerStarted, &blockerFinished, &releaseBlocker};
    NLS::Base::BackgroundJobDesc blockerDesc;
    blockerDesc.function = BlockingBackgroundJob;
    blockerDesc.userData = &blockerData;
    auto blocker = NLS::Base::ScheduleBackgroundJob(blockerDesc);
    ASSERT_NE(blocker.id, 0u);
    for (int attempt = 0; attempt < 200 && blockerStarted.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_EQ(blockerStarted.load(std::memory_order_acquire), 1);

    std::mutex orderMutex;
    std::vector<int> order;
    BackgroundOrderData normalData{&orderMutex, &order, 1};
    BackgroundOrderData highData{&orderMutex, &order, 2};
    BackgroundOrderData secondHighData{&orderMutex, &order, 3};

    NLS::Base::BackgroundJobDesc normalDesc;
    normalDesc.function = RecordBackgroundOrder;
    normalDesc.userData = &normalData;
    auto normal = NLS::Base::ScheduleBackgroundJob(normalDesc);
    ASSERT_NE(normal.id, 0u);

    NLS::Base::BackgroundJobDesc highDesc;
    highDesc.function = RecordBackgroundOrder;
    highDesc.userData = &highData;
    highDesc.priority = NLS::Base::JobPriority::High;
    auto high = NLS::Base::ScheduleBackgroundJob(highDesc);
    ASSERT_NE(high.id, 0u);

    NLS::Base::BackgroundJobDesc secondHighDesc;
    secondHighDesc.function = RecordBackgroundOrder;
    secondHighDesc.userData = &secondHighData;
    secondHighDesc.priority = NLS::Base::JobPriority::High;
    auto secondHigh = NLS::Base::ScheduleBackgroundJob(secondHighDesc);
    ASSERT_NE(secondHigh.id, 0u);

    releaseBlocker.store(true, std::memory_order_release);
    NLS::Base::CompleteNoClear(blocker);
    NLS::Base::CompleteNoClear(high);
    NLS::Base::CompleteNoClear(secondHigh);
    NLS::Base::CompleteNoClear(normal);

    ASSERT_EQ(order.size(), 3u);
    EXPECT_EQ(order[0], 2);
    EXPECT_EQ(order[1], 3);
    EXPECT_EQ(order[2], 1);
}

TEST_F(JobSystemBackgroundTests, HighPriorityBackgroundJobsYieldToAcceptedNormalWork)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> blockerStarted = 0;
    std::atomic<int> blockerFinished = 0;
    std::atomic<bool> releaseBlocker = false;
    BlockingJobData blockerData{&blockerStarted, &blockerFinished, &releaseBlocker};
    NLS::Base::BackgroundJobDesc blockerDesc;
    blockerDesc.function = BlockingBackgroundJob;
    blockerDesc.userData = &blockerData;
    auto blocker = NLS::Base::ScheduleBackgroundJob(blockerDesc);
    ASSERT_NE(blocker.id, 0u);
    for (int attempt = 0; attempt < 200 && blockerStarted.load(std::memory_order_acquire) == 0; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_EQ(blockerStarted.load(std::memory_order_acquire), 1);

    std::mutex orderMutex;
    std::vector<int> order;
    BackgroundOrderData normalData{&orderMutex, &order, 1};
    NLS::Base::BackgroundJobDesc normalDesc;
    normalDesc.function = RecordBackgroundOrder;
    normalDesc.userData = &normalData;
    auto normal = NLS::Base::ScheduleBackgroundJob(normalDesc);
    ASSERT_NE(normal.id, 0u);

    std::array<BackgroundOrderData, 12u> highData;
    std::array<NLS::Base::JobHandle, 12u> highHandles;
    for (size_t index = 0u; index < highData.size(); ++index)
    {
        highData[index] = {&orderMutex, &order, static_cast<int>(100u + index)};
        NLS::Base::BackgroundJobDesc highDesc;
        highDesc.function = RecordBackgroundOrder;
        highDesc.userData = &highData[index];
        highDesc.priority = NLS::Base::JobPriority::High;
        highHandles[index] = NLS::Base::ScheduleBackgroundJob(highDesc);
        ASSERT_NE(highHandles[index].id, 0u);
    }

    releaseBlocker.store(true, std::memory_order_release);
    NLS::Base::CompleteNoClear(blocker);
    for (auto& handle : highHandles)
        NLS::Base::CompleteNoClear(handle);
    NLS::Base::CompleteNoClear(normal);

    const auto normalPosition = std::find(order.begin(), order.end(), 1);
    ASSERT_NE(normalPosition, order.end());
    EXPECT_LE(static_cast<size_t>(std::distance(order.begin(), normalPosition)), 8u);
}
