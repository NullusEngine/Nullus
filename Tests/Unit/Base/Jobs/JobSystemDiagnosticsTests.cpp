#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <type_traits>

#include "Jobs/BackgroundJobQueue.h"
#include "Jobs/JobDiagnostics.h"
#include "Jobs/JobSafety.h"
#include "Jobs/JobSystem.h"

namespace
{
    class JobSystemDiagnosticsTests : public ::testing::Test
    {
    protected:
        void TearDown() override
        {
            NLS::Base::ShutdownJobSystem();
            NLS::Base::ResetJobDiagnosticsForTesting();
#if defined(NLS_ENABLE_TEST_HOOKS)
            NLS::Base::ResetJobSystemForTesting();
#endif
        }
    };

    struct CounterData
    {
        std::atomic<int>* counter = nullptr;
    };

    struct BlockingData
    {
        std::atomic<int>* started = nullptr;
        std::atomic<bool>* release = nullptr;
    };

    struct CompleteOtherHandleData
    {
        NLS::Base::JobHandle* handle = nullptr;
        std::atomic<bool>* returned = nullptr;
    };

    void IncrementCounter(void* userData)
    {
        auto* data = static_cast<CounterData*>(userData);
        data->counter->fetch_add(1, std::memory_order_acq_rel);
    }

    void BlockingJob(void* userData)
    {
        auto* data = static_cast<BlockingData*>(userData);
        data->started->store(1, std::memory_order_release);
        while (!data->release->load(std::memory_order_acquire))
            std::this_thread::yield();
    }

    void CompleteOtherHandle(void* userData)
    {
        auto* data = static_cast<CompleteOtherHandleData*>(userData);
        NLS::Base::CompleteNoClear(*data->handle);
        data->returned->store(true, std::memory_order_release);
    }

    void NoOpForEach(void*, uint32_t)
    {
    }

    void ThrowingJob(void*)
    {
        throw std::runtime_error("expected diagnostics failure");
    }

    bool HasViolation(
        const NLS::Base::JobDiagnosticSnapshot& snapshot,
        const NLS::Base::JobViolationKind kind)
    {
        return std::any_of(
            snapshot.recentViolations.begin(),
            snapshot.recentViolations.end(),
            [kind](const NLS::Base::JobViolationRecord& record)
            {
                return record.kind == kind;
        });
    }

    bool HasJobState(
        const NLS::Base::JobDiagnosticSnapshot& snapshot,
        const char* debugName,
        const NLS::Base::JobLifecycleState state)
    {
        return std::any_of(
            snapshot.recentJobs.begin(),
            snapshot.recentJobs.end(),
            [debugName, state](const NLS::Base::JobDiagnosticRecord& record)
            {
                return record.debugName == debugName && record.state == state;
            });
    }
}

TEST_F(JobSystemDiagnosticsTests, SnapshotTracksLifecycleCountsAndRecentJobNames)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    CounterData data{&counter};

    NLS::Base::JobScheduleDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    desc.debugName = "DiagnosticsJob";

    auto handle = NLS::Base::ScheduleJob(desc);
    NLS::Base::Complete(handle);

    auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(snapshot.initialized);
    EXPECT_EQ(snapshot.workerCount, 0u);
    EXPECT_GE(snapshot.completedJobCount, 1u);
    ASSERT_FALSE(snapshot.recentJobs.empty());
    EXPECT_TRUE(std::any_of(
        snapshot.recentJobs.begin(),
        snapshot.recentJobs.end(),
        [](const NLS::Base::JobDiagnosticRecord& record)
        {
            return record.debugName == "DiagnosticsJob" &&
                record.state == NLS::Base::JobLifecycleState::Completed;
        }));
}

TEST_F(JobSystemDiagnosticsTests, DisallowedSyncWaitRecordsViolation)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    CounterData data{&counter};

    NLS::Base::JobScheduleDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;

    auto handle = NLS::Base::ScheduleJob(desc);
    {
        NLS::Base::DisallowJobSyncWaitScope disallow;
        EXPECT_TRUE(NLS::Base::IsJobSyncWaitDisallowedForCurrentThread());
        NLS::Base::Complete(handle);
    }

    EXPECT_FALSE(NLS::Base::IsJobSyncWaitDisallowedForCurrentThread());
    EXPECT_TRUE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::SyncWaitDisallowed));
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
}

TEST_F(JobSystemDiagnosticsTests, DisallowJobSyncWaitScopeIsMoveAndCopyProof)
{
    static_assert(!std::is_copy_constructible_v<NLS::Base::DisallowJobSyncWaitScope>);
    static_assert(!std::is_copy_assignable_v<NLS::Base::DisallowJobSyncWaitScope>);
    static_assert(!std::is_move_constructible_v<NLS::Base::DisallowJobSyncWaitScope>);
    static_assert(!std::is_move_assignable_v<NLS::Base::DisallowJobSyncWaitScope>);
}

TEST_F(JobSystemDiagnosticsTests, CompletedHandleDoesNotRecordNoSyncWaitViolation)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    CounterData data{&counter};
    NLS::Base::JobScheduleDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    auto handle = NLS::Base::ScheduleJob(desc);
    NLS::Base::CompleteNoClear(handle);

    {
        NLS::Base::DisallowJobSyncWaitScope disallow;
        NLS::Base::CompleteNoClear(handle);
    }

    EXPECT_FALSE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::SyncWaitDisallowed));
}

TEST_F(JobSystemDiagnosticsTests, ThrowingForegroundJobRecordsCallbackExceptionViolation)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobScheduleDesc desc;
    desc.function = ThrowingJob;
    auto handle = NLS::Base::ScheduleJob(desc);
    NLS::Base::CompleteNoClear(handle);

    EXPECT_TRUE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::CallbackException));
}

TEST_F(JobSystemDiagnosticsTests, ThrowingBackgroundJobRecordsCallbackExceptionViolation)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::BackgroundJobDesc desc;
    desc.function = ThrowingJob;
    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    NLS::Base::CompleteNoClear(handle);

    EXPECT_TRUE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::CallbackException));
}

TEST_F(JobSystemDiagnosticsTests, GuaranteedNoSyncWaitJobCannotSynchronouslyCompleteAnotherHandle)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> targetCounter = 0;
    CounterData targetData{&targetCounter};
    NLS::Base::JobScheduleDesc targetDesc;
    targetDesc.function = IncrementCounter;
    targetDesc.userData = &targetData;
    auto target = NLS::Base::ScheduleJob(targetDesc);

    std::atomic<bool> waiterReturned = false;
    CompleteOtherHandleData waiterData{&target, &waiterReturned};
    NLS::Base::JobScheduleDesc waiterDesc;
    waiterDesc.function = CompleteOtherHandle;
    waiterDesc.userData = &waiterData;
    waiterDesc.priority = NLS::Base::JobPriority::High;
    waiterDesc.safetyPolicy = NLS::Base::JobSafetyPolicy::GuaranteedNoSyncWait;
    auto waiter = NLS::Base::ScheduleJob(waiterDesc);

    NLS::Base::Complete(waiter);

    EXPECT_TRUE(waiterReturned.load(std::memory_order_acquire));
    EXPECT_EQ(targetCounter.load(std::memory_order_acquire), 0);
    EXPECT_FALSE(NLS::Base::IsCompleted(target));
    EXPECT_TRUE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::SyncWaitDisallowed));
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
}

TEST_F(JobSystemDiagnosticsTests, GuaranteedNoSyncWaitCombineCannotSynchronouslyCompleteAnotherHandle)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> targetCounter = 0;
    CounterData targetData{&targetCounter};
    NLS::Base::JobScheduleDesc targetDesc;
    targetDesc.function = IncrementCounter;
    targetDesc.userData = &targetData;
    auto target = NLS::Base::ScheduleJob(targetDesc);

    std::atomic<bool> combineReturned = false;
    CompleteOtherHandleData combineData{&target, &combineReturned};
    NLS::Base::JobForEachDesc forEachDesc;
    forEachDesc.function = NoOpForEach;
    forEachDesc.userData = &combineData;
    forEachDesc.iterationCount = 1u;
    forEachDesc.combineFunction = CompleteOtherHandle;
    forEachDesc.priority = NLS::Base::JobPriority::High;
    forEachDesc.safetyPolicy = NLS::Base::JobSafetyPolicy::GuaranteedNoSyncWait;
    auto combine = NLS::Base::ScheduleJobForEach(forEachDesc);

    NLS::Base::Complete(combine);

    EXPECT_TRUE(combineReturned.load(std::memory_order_acquire));
    EXPECT_EQ(targetCounter.load(std::memory_order_acquire), 0);
    EXPECT_FALSE(NLS::Base::IsCompleted(target));
    EXPECT_TRUE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::SyncWaitDisallowed));
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
}

TEST_F(JobSystemDiagnosticsTests, ClearWithoutSyncRecordsOwnershipHandoffViolation)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    CounterData data{&counter};

    NLS::Base::JobScheduleDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;

    auto handle = NLS::Base::ScheduleJob(desc);
    NLS::Base::ClearWithoutSync(handle);

    EXPECT_TRUE(NLS::Base::HasBeenSynced(handle));
    EXPECT_TRUE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::ClearedWithoutSync));

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
}

TEST_F(JobSystemDiagnosticsTests, RejectedSchedulePathsRecordStructuredViolations)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::JobScheduleDesc nullDesc;
    auto nullHandle = NLS::Base::ScheduleJob(nullDesc);
    EXPECT_EQ(nullHandle.id, 0u);

    std::atomic<int> counter = 0;
    CounterData data{&counter};
    NLS::Base::JobScheduleDesc validDesc;
    validDesc.function = IncrementCounter;
    validDesc.userData = &data;
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
    auto rejectedHandle = NLS::Base::ScheduleJob(validDesc);
    EXPECT_EQ(rejectedHandle.id, 0u);

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(HasViolation(snapshot, NLS::Base::JobViolationKind::NullCallback));
    EXPECT_TRUE(HasViolation(snapshot, NLS::Base::JobViolationKind::ShutdownSchedulingRejected));
}

TEST_F(JobSystemDiagnosticsTests, WaitingDependencyStateIsRecorded)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    CounterData data{&counter};
    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = IncrementCounter;
    dependencyDesc.userData = &data;
    const auto dependency = NLS::Base::ScheduleJob(dependencyDesc);

    NLS::Base::JobScheduleDesc dependentDesc;
    dependentDesc.function = IncrementCounter;
    dependentDesc.userData = &data;
    dependentDesc.dependency = dependency;
    dependentDesc.debugName = "WaitingDiagnosticsJob";
    const auto dependent = NLS::Base::ScheduleJob(dependentDesc);
    ASSERT_NE(dependent.id, 0u);

    EXPECT_TRUE(HasJobState(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        "WaitingDiagnosticsJob",
        NLS::Base::JobLifecycleState::WaitingForDependencies));

    auto handleToComplete = dependent;
    NLS::Base::Complete(handleToComplete);
}

TEST_F(JobSystemDiagnosticsTests, WaitingDependencyCancellationDoesNotDecrementUnrelatedQueuedCount)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> queuedCounter = 0;
    CounterData queuedData{&queuedCounter};
    NLS::Base::JobScheduleDesc queuedDesc;
    queuedDesc.function = IncrementCounter;
    queuedDesc.userData = &queuedData;
    queuedDesc.debugName = "StillQueuedDiagnosticsJob";
    auto queued = NLS::Base::ScheduleJob(queuedDesc);
    ASSERT_NE(queued.id, 0u);

    NLS::Base::JobScheduleDesc dependencyDesc;
    dependencyDesc.function = ThrowingJob;
    dependencyDesc.debugName = "FailingDiagnosticsDependency";
    auto dependency = NLS::Base::ScheduleJob(dependencyDesc);
    ASSERT_NE(dependency.id, 0u);

    std::atomic<int> dependentCounter = 0;
    CounterData dependentData{&dependentCounter};
    NLS::Base::JobScheduleDesc dependentDesc;
    dependentDesc.function = IncrementCounter;
    dependentDesc.userData = &dependentData;
    dependentDesc.dependency = dependency;
    dependentDesc.debugName = "CancelledWaitingDiagnosticsJob";
    auto dependent = NLS::Base::ScheduleJob(dependentDesc);
    ASSERT_NE(dependent.id, 0u);

    NLS::Base::CompleteNoClear(dependency);

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_EQ(snapshot.queuedJobCount, 1u);
    EXPECT_EQ(snapshot.runningJobCount, 0u);
    EXPECT_EQ(dependentCounter.load(std::memory_order_acquire), 0);
    EXPECT_TRUE(HasJobState(
        snapshot,
        "CancelledWaitingDiagnosticsJob",
        NLS::Base::JobLifecycleState::Cancelled));

    NLS::Base::Complete(queued);
}

TEST_F(JobSystemDiagnosticsTests, RunningJobCancelledByImmediateShutdownDoesNotLeaveRunningCount)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> started = 0;
    std::atomic<bool> release = false;
    BlockingData data{&started, &release};
    NLS::Base::JobScheduleDesc desc;
    desc.function = BlockingJob;
    desc.userData = &data;
    desc.debugName = "RunningCancelDiagnosticsJob";
    auto handle = NLS::Base::ScheduleJob(desc);
    ASSERT_NE(handle.id, 0u);

    const auto startDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (started.load(std::memory_order_acquire) == 0 &&
        std::chrono::steady_clock::now() < startDeadline)
    {
        std::this_thread::yield();
    }
    ASSERT_EQ(started.load(std::memory_order_acquire), 1);

    std::thread shutdownThread(
        []
        {
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
        });

    NLS::Base::JobDiagnosticSnapshot snapshot;
    const auto cancelDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    do
    {
        snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
        if (HasJobState(
                snapshot,
                "RunningCancelDiagnosticsJob",
                NLS::Base::JobLifecycleState::Cancelled))
        {
            break;
        }
        std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < cancelDeadline);

    EXPECT_TRUE(HasJobState(
        snapshot,
        "RunningCancelDiagnosticsJob",
        NLS::Base::JobLifecycleState::Cancelled));
    EXPECT_EQ(snapshot.runningJobCount, 0u);

    release.store(true, std::memory_order_release);
    shutdownThread.join();
}

TEST_F(JobSystemDiagnosticsTests, RejectedBackgroundSchedulePathsRecordStructuredViolations)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    NLS::Base::BackgroundJobDesc nullJobDesc;
    auto nullBackgroundHandle = NLS::Base::ScheduleBackgroundJob(nullJobDesc);
    EXPECT_EQ(nullBackgroundHandle.id, 0u);

    NLS::Base::MainThreadContinuationDesc nullContinuationDesc;
    EXPECT_FALSE(NLS::Base::ScheduleMainThreadContinuation(nullContinuationDesc));

    std::atomic<int> counter = 0;
    CounterData data{&counter};
    NLS::Base::BackgroundJobDesc validBackgroundDesc;
    validBackgroundDesc.function = IncrementCounter;
    validBackgroundDesc.userData = &data;
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);

    auto rejectedBackgroundHandle = NLS::Base::ScheduleBackgroundJob(validBackgroundDesc);
    EXPECT_EQ(rejectedBackgroundHandle.id, 0u);

    NLS::Base::MainThreadContinuationDesc validContinuationDesc;
    validContinuationDesc.function = [](void*) {};
    EXPECT_FALSE(NLS::Base::ScheduleMainThreadContinuation(validContinuationDesc));

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(HasViolation(snapshot, NLS::Base::JobViolationKind::NullCallback));
    EXPECT_TRUE(HasViolation(snapshot, NLS::Base::JobViolationKind::ShutdownSchedulingRejected));
}

TEST_F(JobSystemDiagnosticsTests, StaleHandleQueriesRecordStructuredViolation)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    CounterData data{&counter};
    NLS::Base::JobScheduleDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    const auto staleHandle = NLS::Base::ScheduleJob(desc);
    ASSERT_NE(staleHandle.id, 0u);

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    EXPECT_FALSE(NLS::Base::IsKnownJobHandle(staleHandle));
    NLS::Base::CompleteNoClear(staleHandle);

    EXPECT_TRUE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::StaleHandle));
}

TEST_F(JobSystemDiagnosticsTests, StaleBackgroundHandleQueriesRecordStructuredViolation)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    CounterData data{&counter};
    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    const auto staleHandle = NLS::Base::ScheduleBackgroundJob(desc);
    ASSERT_NE(staleHandle.id, 0u);

    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    EXPECT_FALSE(NLS::Base::IsKnownJobHandle(staleHandle));
    (void)NLS::Base::IsCompleted(staleHandle);

    EXPECT_TRUE(HasViolation(
        NLS::Base::CopyJobDiagnosticSnapshot(),
        NLS::Base::JobViolationKind::StaleHandle));
}

TEST_F(JobSystemDiagnosticsTests, ProfilerThreadNameSourcesAreRecordedForBackgroundJobs)
{
    NLS::Base::JobSystemConfig config;
    config.workerCount = 0u;
    config.backgroundWorkerCount = 1u;
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));

    std::atomic<int> counter = 0;
    CounterData data{&counter};

    NLS::Base::BackgroundJobDesc desc;
    desc.function = IncrementCounter;
    desc.userData = &data;
    desc.debugName = "BackgroundDiagnosticsJob";

    auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    NLS::Base::Complete(handle);

    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    EXPECT_TRUE(std::any_of(
        snapshot.recentJobs.begin(),
        snapshot.recentJobs.end(),
        [](const NLS::Base::JobDiagnosticRecord& record)
        {
            return record.debugName == "BackgroundDiagnosticsJob" &&
                record.workerName.find("Background Job Worker") != std::string::npos;
        }));
}
