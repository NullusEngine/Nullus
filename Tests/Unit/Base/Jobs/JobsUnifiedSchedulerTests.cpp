#include <gtest/gtest.h>

#include "Jobs/JobSystem.h"
#include "Jobs/JobDiagnostics.h"
#include "Jobs/BackgroundJobQueue.h"
#include "TaskGraph/TaskGraph.h"

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
    namespace Jobs = NLS::Base;  // Base is not a namespace: the Jobs API lives in NLS::Base
    using namespace std::chrono_literals;

    class JobsUnifiedSchedulerTests : public ::testing::Test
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

    NLS::Base::JobSystemConfig Config(uint32_t workers)
    {
        NLS::Base::JobSystemConfig config;
        config.workerCount = workers;
        config.backgroundWorkerCount = 1u;
        return config;
    }

    void Increment(void* userData)
    {
        static_cast<std::atomic<size_t>*>(userData)->fetch_add(1u, std::memory_order_relaxed);
    }

    bool WaitUntil(const std::function<bool()>& predicate)
    {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!predicate() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        return predicate();
    }
}

TEST_F(JobsUnifiedSchedulerTests, LeasesShareFirstConfigurationAndLastReleaseDrains)
{
    ASSERT_TRUE(NLS::Base::AcquireJobSystem(Config(1u)));
    ASSERT_TRUE(NLS::Base::AcquireJobSystem(Config(4u)));
    EXPECT_EQ(NLS::Base::GetJobWorkerCount(), 1u);
    std::atomic<size_t> completed{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    ASSERT_NE(NLS::Base::ScheduleJob(desc).id, 0u);
    NLS::Base::ReleaseJobSystem();
    EXPECT_TRUE(NLS::Base::IsJobSystemInitialized());
    NLS::Base::ReleaseJobSystem();
    EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
    EXPECT_EQ(completed.load(), 1u);
}

TEST_F(JobsUnifiedSchedulerTests, ExplicitOwnerCanClaimPoolCreatedByGraphLease)
{
    ASSERT_TRUE(NLS::Base::AcquireJobSystem(Config(1u)));
    EXPECT_TRUE(NLS::Base::TryInitializeJobSystem(Config(3u)));
    EXPECT_FALSE(NLS::Base::TryInitializeJobSystem(Config(3u)));
    EXPECT_EQ(NLS::Base::GetJobWorkerCount(), 1u);
    NLS::Base::ReleaseJobSystem();
    EXPECT_TRUE(NLS::Base::IsJobSystemInitialized());
    NLS::Base::ShutdownJobSystem();
    EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
}

TEST_F(JobsUnifiedSchedulerTests, ExplicitShutdownDefersUntilGraphLeaseReleases)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    ASSERT_TRUE(NLS::Base::AcquireJobSystem(Config(1u)));
    NLS::Base::ShutdownJobSystem();
    EXPECT_TRUE(NLS::Base::IsJobSystemInitialized());
    std::atomic<size_t> completed{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    ASSERT_NE(NLS::Base::ScheduleJob(desc).id, 0u);
    NLS::Base::ReleaseJobSystem();
    EXPECT_EQ(completed.load(), 1u);
    EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
}

TEST_F(JobsUnifiedSchedulerTests, WorkerOnlyHelpDoesNotExecuteJobsOnUnregisteredCaller)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    std::atomic<size_t> completed{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    auto handle = NLS::Base::ScheduleJob(desc);
    EXPECT_FALSE(NLS::Base::IsForegroundWorkerThread());
    EXPECT_FALSE(NLS::Base::ExecuteOneForegroundJobForWorker());
    EXPECT_EQ(completed.load(), 0u);
    NLS::Base::Complete(handle);
    EXPECT_EQ(completed.load(), 1u);
}

TEST_F(JobsUnifiedSchedulerTests, SingleWorkerCanHelpMaySyncWaitChild)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    struct Data
    {
        std::atomic<size_t> children{0u};
        std::atomic<bool> worker{false};
        std::promise<bool> result;
    } data;
    auto result = data.result.get_future();
    NLS::Base::JobScheduleDesc desc;
    desc.userData = &data;
    desc.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        data.worker.store(NLS::Base::IsForegroundWorkerThread());
        NLS::Base::JobScheduleDesc child;
        child.function = Increment;
        child.userData = &data.children;
        const auto handle = NLS::Base::ScheduleJob(child);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!NLS::Base::IsCompleted(handle) && std::chrono::steady_clock::now() < deadline)
        {
            if (!NLS::Base::ExecuteOneForegroundJobForWorker())
                std::this_thread::sleep_for(1ms);
        }
        data.result.set_value(NLS::Base::IsCompleted(handle));
    };
    ASSERT_NE(NLS::Base::ScheduleJob(desc).id, 0u);
    ASSERT_EQ(result.wait_for(6s), std::future_status::ready);
    EXPECT_TRUE(result.get());
    EXPECT_TRUE(data.worker.load());
    EXPECT_EQ(data.children.load(), 1u);
    EXPECT_GT(NLS::Base::GetJobWorkerLocalExecutionCount(), 0u);
}

TEST_F(JobsUnifiedSchedulerTests, SingleWorkerAndExternalHelperExecuteConcurrentSubmissionsExactlyOnce)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    constexpr size_t producerCount = 4u;
    constexpr size_t jobsPerProducer = 128u;
    constexpr size_t rootCount = producerCount * jobsPerProducer;
    constexpr size_t payloadCount = rootCount * 2u + 2u;
    struct Data
    {
        std::atomic<bool> release{false}, stop{false};
        std::atomic<bool> workerEntered{false}, helperEntered{false};
        std::atomic<size_t> producersReady{0u}, rejected{0u}, completed{0u};
        std::atomic<size_t> waitedChildren{0u};
    } data;
    struct Payload
    {
        Data* data = nullptr;
        Payload* child = nullptr;
        bool waitForChild = false;
        std::atomic<size_t> executions{0u};

        static void Run(void* raw)
        {
            auto& payload = *static_cast<Payload*>(raw);
            payload.executions.fetch_add(1u);
            if (payload.child != nullptr)
            {
                NLS::Base::JobScheduleDesc child;
                child.function = Run;
                child.userData = payload.child;
                if (payload.waitForChild)
                {
                    auto handle = NLS::Base::ScheduleJob(child);
                    if (handle.id == 0u)
                        payload.data->rejected.fetch_add(1u);
                    else
                    {
                        // Exercise the targeted cooperative claimant alongside
                        // ordinary worker and external-helper dequeues.
                        NLS::Base::Complete(handle);
                        payload.data->waitedChildren.fetch_add(1u);
                    }
                }
                else if (!NLS::Base::DispatchJob(child))
                    payload.data->rejected.fetch_add(1u);
            }
            payload.data->completed.fetch_add(1u);
        }
    };
    std::vector<Payload> payloads(payloadCount);
    for (size_t index = 0u; index < payloads.size(); ++index)
    {
        payloads[index].data = &data;
        if (index < rootCount)
        {
            payloads[index].child = &payloads[rootCount + index];
            // Both public-handle and anonymous parents participate in waits.
            payloads[index].waitForChild = index % 4u < 2u;
        }
    }
    struct Gate
    {
        Data* data;
        Payload* seed;

        static void Run(void* raw)
        {
            auto& gate = *static_cast<Gate*>(raw);
            if (NLS::Base::IsForegroundWorkerThread())
                gate.data->workerEntered.store(true);
            else
                gate.data->helperEntered.store(true);
            const auto deadline = std::chrono::steady_clock::now() + 5s;
            while (!gate.data->release.load() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            // The worker seed enters its local lane; the helper seed enters
            // the injection lane while both consumers and all producers run.
            NLS::Base::JobScheduleDesc seed;
            seed.function = Payload::Run;
            seed.userData = gate.seed;
            if (!NLS::Base::DispatchJob(seed))
                gate.data->rejected.fetch_add(1u);
        }
    } workerGate{&data, &payloads[payloadCount - 2u]}, helperGate{&data, &payloads.back()};
    std::vector<std::thread> producers;
    std::thread helper;
    struct Cleanup
    {
        Data& data;
        std::vector<std::thread>& producers;
        std::thread& helper;
        bool finished = false;

        void Finish()
        {
            if (finished)
                return;
            data.stop.store(true);
            data.release.store(true);
            for (auto& producer : producers)
                if (producer.joinable())
                    producer.join();
            // Payloads and gate data outlive every accepted callback, including
            // timeout, assertion, and partial thread-creation failure paths.
            // Cancel pending children before joining a helper that may be inside
            // Complete; a lost ready entry must not strand failure cleanup.
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
            if (helper.joinable())
                helper.join();
            finished = true;
        }
        ~Cleanup() { Finish(); }
    } cleanup{data, producers, helper};

    NLS::Base::JobScheduleDesc gate;
    gate.function = Gate::Run;
    gate.userData = &workerGate;
    ASSERT_NE(NLS::Base::ScheduleJob(gate).id, 0u);
    ASSERT_TRUE(WaitUntil([&] { return data.workerEntered.load(); }));
    gate.userData = &helperGate;
    ASSERT_TRUE(NLS::Base::DispatchJob(gate));
    helper = std::thread([&]
    {
        while (!data.stop.load())
            if (!NLS::Base::ExecuteOneJobQueueJob())
                std::this_thread::yield();
    });
    ASSERT_TRUE(WaitUntil([&] { return data.helperEntered.load(); }));
    for (size_t producer = 0u; producer < producerCount; ++producer)
    {
        producers.emplace_back([&, producer]
        {
            data.producersReady.fetch_add(1u);
            while (!data.release.load() && !data.stop.load())
                std::this_thread::yield();
            for (size_t index = producer * jobsPerProducer;
                index < (producer + 1u) * jobsPerProducer && !data.stop.load(); ++index)
            {
                NLS::Base::JobScheduleDesc desc;
                desc.function = Payload::Run;
                desc.userData = &payloads[index];
                desc.priority = static_cast<NLS::Base::JobPriority>(index % 3u);
                const bool accepted = index % 2u == 0u
                    ? NLS::Base::DispatchJob(desc)
                    : NLS::Base::ScheduleJob(desc).id != 0u;
                if (!accepted)
                    data.rejected.fetch_add(1u);
            }
        });
    }
    ASSERT_TRUE(WaitUntil([&] { return data.producersReady.load() == producerCount; }));
    data.release.store(true);
    const bool completed = WaitUntil([&] { return data.completed.load() >= payloadCount; });
    cleanup.Finish();
    EXPECT_TRUE(completed);
    EXPECT_EQ(data.rejected.load(), 0u);
    EXPECT_EQ(data.waitedChildren.load(), rootCount / 2u);
    EXPECT_EQ(data.completed.load(), payloadCount);
    for (size_t index = 0u; index < payloads.size(); ++index)
        EXPECT_EQ(payloads[index].executions.load(), 1u) << "payload " << index;
}

TEST_F(JobsUnifiedSchedulerTests, OtherWorkersStealLocallySubmittedWork)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(4u)));
    struct Data
    {
        std::atomic<size_t> completed{0u};
        std::atomic<size_t> accepted{0u};
        std::atomic<bool> submitted{false};
        std::atomic<bool> release{false};
        std::promise<void> parentFinished;
    } data;
    auto finished = data.parentFinished.get_future();
    NLS::Base::JobScheduleDesc parent;
    parent.userData = &data;
    parent.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        NLS::Base::JobScheduleDesc child;
        child.function = Increment;
        child.userData = &data.completed;
        for (size_t i = 0u; i < 256u; ++i)
            if (NLS::Base::ScheduleJob(child).id != 0u)
                data.accepted.fetch_add(1u);
        data.submitted.store(true);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!data.release.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        data.parentFinished.set_value();
    };
    ASSERT_NE(NLS::Base::ScheduleJob(parent).id, 0u);
    const bool submitted = WaitUntil([&] { return data.submitted.load(); });
    const bool stolen = submitted && WaitUntil([&] { return data.completed.load() == 256u; });
    data.release.store(true);
    ASSERT_EQ(finished.wait_for(6s), std::future_status::ready);
    EXPECT_TRUE(submitted);
    EXPECT_TRUE(stolen);
    EXPECT_EQ(data.accepted.load(), 256u);
    EXPECT_GT(NLS::Base::GetJobWorkerStealCount(), 0u);
    EXPECT_GT(NLS::Base::GetJobWorkerInjectionExecutionCount(), 0u);
}

TEST_F(JobsUnifiedSchedulerTests, CapacityRejectsWithoutConsumingCallerPayloadAndRecovers)
{
    auto config = Config(0u);
    config.maxPendingJobCount = 2u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    std::atomic<size_t> completed{0u};
    std::atomic<size_t> cancelled{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    desc.cancelFunction = Increment;
    desc.cancelUserData = &cancelled;
    auto first = NLS::Base::ScheduleJob(desc);
    auto second = NLS::Base::ScheduleJob(desc);
    ASSERT_NE(first.id, 0u);
    ASSERT_NE(second.id, 0u);
    EXPECT_EQ(NLS::Base::ScheduleJob(desc).id, 0u);
    EXPECT_EQ(cancelled.load(), 0u);
    NLS::Base::Complete(first);
    auto third = NLS::Base::ScheduleJob(desc);
    ASSERT_NE(third.id, 0u);
    NLS::Base::Complete(second);
    NLS::Base::Complete(third);
    EXPECT_EQ(completed.load(), 3u);
    EXPECT_EQ(cancelled.load(), 0u);
}

TEST_F(JobsUnifiedSchedulerTests, ThreePrioritiesKeepNormalAndHighAbiValues)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    EXPECT_EQ(static_cast<uint8_t>(NLS::Base::JobPriority::Normal), 0u);
    EXPECT_EQ(static_cast<uint8_t>(NLS::Base::JobPriority::High), 1u);
    struct Data { std::vector<int>* order; int value; };
    std::vector<int> order;
    Data low{&order, 0}, normal{&order, 1}, high{&order, 2};
    auto submit = [](Data& data, NLS::Base::JobPriority priority)
    {
        NLS::Base::JobScheduleDesc desc;
        desc.userData = &data;
        desc.priority = priority;
        desc.function = [](void* raw)
        {
            auto& data = *static_cast<Data*>(raw);
            data.order->push_back(data.value);
        };
        return NLS::Base::ScheduleJob(desc);
    };
    ASSERT_NE(submit(low, NLS::Base::JobPriority::Low).id, 0u);
    ASSERT_NE(submit(normal, NLS::Base::JobPriority::Normal).id, 0u);
    ASSERT_NE(submit(high, NLS::Base::JobPriority::High).id, 0u);
    while (NLS::Base::ExecuteOneJobQueueJob()) {}
    EXPECT_EQ(order, (std::vector<int>{2, 1, 0}));
}

TEST_F(JobsUnifiedSchedulerTests, ConcurrentSubmitAndWaitPreservesCallbackLifetime)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(4u)));
    std::atomic<size_t> completed{0u};
    std::atomic<size_t> rejected{0u};
    std::vector<std::thread> submitters;
    for (size_t thread = 0u; thread < 8u; ++thread)
    {
        submitters.emplace_back([&]
        {
            for (size_t i = 0u; i < 128u; ++i)
            {
                NLS::Base::JobScheduleDesc desc;
                desc.function = Increment;
                desc.userData = &completed;
                auto handle = NLS::Base::ScheduleJob(desc);
                if (handle.id == 0u)
                    rejected.fetch_add(1u);
                NLS::Base::Complete(handle);
            }
        });
    }
    for (auto& thread : submitters)
        thread.join();
    EXPECT_EQ(rejected.load(), 0u);
    EXPECT_EQ(completed.load(), 1024u);
}

TEST_F(JobsUnifiedSchedulerTests, DrainBarrierPumpsOwnerAndPreservesScheduler)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    struct Data
    {
        std::atomic<bool> pumped{false};
        std::atomic<bool> workerEntered{false};
        std::atomic<bool> finished{false};
        std::atomic<size_t> continuationCount{0u};
    } data;
    NLS::Base::JobScheduleDesc desc;
    desc.userData = &data;
    desc.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        data.workerEntered.store(true);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!data.pumped.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        NLS::Base::MainThreadContinuationDesc continuation;
        continuation.function = Increment;
        continuation.userData = &data.continuationCount;
        NLS::Base::ScheduleMainThreadContinuation(continuation);
        data.finished.store(data.pumped.load());
    };
    ASSERT_NE(NLS::Base::ScheduleJob(desc).id, 0u);
    const bool entered = WaitUntil([&] { return data.workerEntered.load(); });
    NLS::Base::DrainAcceptedJobs([&] { data.pumped.store(true); });
    EXPECT_TRUE(entered);
    EXPECT_TRUE(data.finished.load());
    EXPECT_EQ(data.continuationCount.load(), 1u);
    EXPECT_TRUE(NLS::Base::IsJobSystemInitialized());
    NLS::Base::DrainAcceptedJobs();
}


TEST_F(JobsUnifiedSchedulerTests, QueuedCancellationReleasesPayloadAndCancelsDependents)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    std::atomic<size_t> executed{0u};
    std::atomic<size_t> cancelled{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &executed;
    desc.cancelFunction = Increment;
    desc.cancelUserData = &cancelled;
    const auto root = NLS::Base::ScheduleJob(desc);
    const auto dependent = NLS::Base::ScheduleJobDepends(desc, root);
    ASSERT_NE(root.id, 0u);
    ASSERT_NE(dependent.id, 0u);
    EXPECT_TRUE(NLS::Base::RequestCancel(root));
    NLS::Base::CompleteNoClear(dependent);
    EXPECT_EQ(NLS::Base::GetCompletionStatus(root), NLS::Base::JobCompletionStatus::Cancelled);
    EXPECT_EQ(NLS::Base::GetCompletionStatus(dependent), NLS::Base::JobCompletionStatus::Cancelled);
    EXPECT_TRUE(NLS::Base::IsCancellationRequested(root));
    EXPECT_FALSE(NLS::Base::RequestCancel(root));
    EXPECT_EQ(executed.load(), 0u);
    EXPECT_EQ(cancelled.load(), 2u);
}

TEST_F(JobsUnifiedSchedulerTests, RunningCancellationIsCooperativeAndDoesNotDestroyPayload)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    struct Data
    {
        std::atomic<bool> entered{false};
        std::atomic<bool> release{false};
        std::atomic<bool> observed{false};
        std::atomic<size_t> cleanup{0u};
        NLS::Base::JobHandle handle;
    } data;
    NLS::Base::JobScheduleDesc desc;
    desc.userData = &data;
    desc.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        data.entered.store(true);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!data.release.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        if (data.release.load())
            data.observed.store(NLS::Base::IsCancellationRequested(data.handle));
    };
    desc.cancelFunction = Increment;
    desc.cancelUserData = &data.cleanup;
    data.handle = NLS::Base::ScheduleJob(desc);
    const bool entered = WaitUntil([&] { return data.entered.load(); });
    EXPECT_TRUE(NLS::Base::RequestCancel(data.handle));
    data.release.store(true);
    NLS::Base::CompleteNoClear(data.handle);
    EXPECT_TRUE(entered);
    EXPECT_TRUE(data.observed.load());
    EXPECT_EQ(NLS::Base::GetCompletionStatus(data.handle), NLS::Base::JobCompletionStatus::Succeeded);
    EXPECT_EQ(data.cleanup.load(), 0u);
}

TEST_F(JobsUnifiedSchedulerTests, DrainIncludesFireAndForgetDescendants)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    std::atomic<size_t> completed{0u};
    NLS::Base::JobScheduleDesc parent;
    parent.userData = &completed;
    parent.function = [](void* raw)
    {
        NLS::Base::JobScheduleDesc child;
        child.function = Increment;
        child.userData = raw;
        NLS::Base::ScheduleJob(child);
    };
    ASSERT_NE(NLS::Base::ScheduleJob(parent).id, 0u);
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(completed.load(), 1u);
}

TEST_F(JobsUnifiedSchedulerTests, DrainIncludesJobsPublishedByBackgroundMainContinuation)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    std::atomic<size_t> completed{0u};
    NLS::Base::BackgroundJobDesc background;
    background.userData = &completed;
    background.function = [](void* raw)
    {
        NLS::Base::MainThreadContinuationDesc continuation;
        continuation.userData = raw;
        continuation.function = [](void* inner)
        {
            NLS::Base::JobScheduleDesc child;
            child.function = Increment;
            child.userData = inner;
            NLS::Base::ScheduleJob(child);
        };
        NLS::Base::ScheduleMainThreadContinuation(continuation);
    };
    ASSERT_NE(NLS::Base::ScheduleBackgroundJob(background).id, 0u);
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(completed.load(), 1u);
}


TEST_F(JobsUnifiedSchedulerTests, MainContinuationsRejectForeignThreadDraining)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    std::atomic<size_t> completed{0u};
    NLS::Base::MainThreadContinuationDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(desc));
    uint32_t foreignCount = 99u;
    std::thread foreign([&] { foreignCount = NLS::Base::DrainMainThreadContinuations(); });
    foreign.join();
    EXPECT_EQ(foreignCount, 0u);
    EXPECT_EQ(completed.load(), 0u);
    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 1u);
    EXPECT_EQ(completed.load(), 1u);
}

TEST_F(JobsUnifiedSchedulerTests, ExplicitOwnerClaimsContinuationAffinityFromLeaseOnlyStartup)
{
    std::atomic<bool> acquired{false};
    std::atomic<size_t> completed{0u};
    std::thread starter([&]
    {
        acquired.store(NLS::Base::AcquireJobSystem(Config(1u)));
        NLS::Base::MainThreadContinuationDesc desc;
        desc.function = Increment;
        desc.userData = &completed;
        NLS::Base::ScheduleMainThreadContinuation(desc);
    });
    starter.join();
    ASSERT_TRUE(acquired.load());
    ASSERT_TRUE(NLS::Base::TryInitializeJobSystem(Config(4u)));
    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 1u);
    EXPECT_EQ(completed.load(), 1u);
    NLS::Base::ReleaseJobSystem();
    NLS::Base::ShutdownJobSystem();
    EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
}

TEST_F(JobsUnifiedSchedulerTests, NestedGraphDestroyedOnWorkerReleasesItsLease)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    std::atomic<bool> graphSucceeded{false};
    NLS::Base::JobScheduleDesc desc;
    desc.userData = &graphSucceeded;
    desc.function = [](void* raw)
    {
        namespace TG = NLS::Base;
        TG::TaskGraphConfig config;
        config.workerCount = 1u;
        TG::TaskGraph graph(config);
        if (!graph.Start())
            return;
        const auto handle = graph.Submit([] {});
        static_cast<std::atomic<bool>*>(raw)->store(graph.Wait(handle) == TG::TaskStatus::Succeeded);
    };
    const auto handle = NLS::Base::ScheduleJob(desc);
    ASSERT_NE(handle.id, 0u);
    ASSERT_TRUE(WaitUntil([&] { return NLS::Base::IsCompleted(handle); }));
    EXPECT_TRUE(graphSucceeded.load());
    NLS::Base::ShutdownJobSystem();
    EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
}

TEST_F(JobsUnifiedSchedulerTests, LastLeaseOnWorkerDrainsAndJoinsWithoutPumpingMainContinuations)
{
    ASSERT_TRUE(NLS::Base::AcquireJobSystem(Config(1u)));
    struct Data
    {
        std::atomic<bool> entered{false};
        std::atomic<bool> release{false};
        std::promise<void> leaseReleased;
    } data;
    auto released = data.leaseReleased.get_future();
    NLS::Base::JobScheduleDesc owner;
    owner.userData = &data;
    owner.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        data.entered.store(true);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!data.release.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        NLS::Base::ReleaseJobSystem();
        data.leaseReleased.set_value();
    };
    ASSERT_NE(NLS::Base::ScheduleJob(owner).id, 0u);
    const bool entered = WaitUntil([&] { return data.entered.load(); });
    std::atomic<size_t> computed{0u};
    NLS::Base::JobScheduleDesc child;
    child.function = Increment;
    child.userData = &computed;
    const auto childHandle = NLS::Base::ScheduleJob(child);
    std::atomic<size_t> mainCalls{0u};
    NLS::Base::MainThreadContinuationDesc continuation;
    continuation.function = Increment;
    continuation.userData = &mainCalls;
    const bool queuedContinuation = NLS::Base::ScheduleMainThreadContinuation(continuation);
    data.release.store(true);
    ASSERT_EQ(released.wait_for(6s), std::future_status::ready);
    NLS::Base::ShutdownJobSystem(); // waits for the lifecycle join owner, if still running
    EXPECT_TRUE(entered);
    EXPECT_NE(childHandle.id, 0u);
    EXPECT_TRUE(queuedContinuation);
    EXPECT_EQ(computed.load(), 1u);
    EXPECT_EQ(mainCalls.load(), 0u);
    EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
}

TEST_F(JobsUnifiedSchedulerTests, CancellationReleasesDeepDependencyChainIteratively)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    std::atomic<size_t> completed{0u};
    std::atomic<size_t> cancelled{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    desc.cancelFunction = Increment;
    desc.cancelUserData = &cancelled;
    const auto first = NLS::Base::ScheduleJob(desc);
    ASSERT_NE(first.id, 0u);
    auto last = first;
    constexpr size_t count = 10000u;
    for (size_t index = 1u; index < count; ++index)
    {
        last = NLS::Base::ScheduleJobDepends(desc, last);
        ASSERT_NE(last.id, 0u);
    }
    EXPECT_TRUE(NLS::Base::RequestCancel(first));
    EXPECT_TRUE(NLS::Base::IsCompleted(last));
    EXPECT_EQ(completed.load(), 0u);
    EXPECT_EQ(cancelled.load(), count);
}

TEST_F(JobsUnifiedSchedulerTests, DependencyOnlyFenceDiamondCompletesWithoutRecursiveRelease)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    std::atomic<size_t> completed{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    const auto first = NLS::Base::ScheduleJob(desc);
    const auto left = NLS::Base::ScheduleMultiDependencyFence(&first, 1u);
    const auto right = NLS::Base::ScheduleMultiDependencyFence(&first, 1u);
    NLS::Base::JobHandle dependencies[] = {first, left, right};
    const auto joined = NLS::Base::ScheduleMultiDependencyFence(dependencies, 3u);
    const auto tail = NLS::Base::ScheduleJobDepends(desc, joined);
    EXPECT_TRUE(NLS::Base::ExecuteOneJobQueueJob());
    EXPECT_TRUE(NLS::Base::ExecuteOneJobQueueJob());
    EXPECT_TRUE(NLS::Base::IsCompleted(tail));
    EXPECT_EQ(completed.load(), 2u);
}


TEST_F(JobsUnifiedSchedulerTests, BackgroundCapacityRejectsWithoutCleanupAndRecoversAfterCompletion)
{
    auto config = Config(1u);
    config.maxPendingJobCount = 2u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    struct Blocker
    {
        std::atomic<bool> entered{false};
        std::atomic<bool> release{false};
    } blocker;
    NLS::Base::BackgroundJobDesc first;
    first.userData = &blocker;
    first.function = [](void* raw)
    {
        auto& blocker = *static_cast<Blocker*>(raw);
        blocker.entered.store(true);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!blocker.release.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
    };
    const auto firstHandle = NLS::Base::ScheduleBackgroundJob(first);
    const bool entered = WaitUntil([&] { return blocker.entered.load(); });
    std::atomic<size_t> completed{0u};
    std::atomic<size_t> cancelled{0u};
    NLS::Base::BackgroundJobDesc other;
    other.function = Increment;
    other.userData = &completed;
    other.cancelFunction = Increment;
    other.cancelUserData = &cancelled;
    const auto secondHandle = NLS::Base::ScheduleBackgroundJob(other);
    const auto rejected = NLS::Base::ScheduleBackgroundJob(other);
    blocker.release.store(true);
    NLS::Base::CompleteNoClear(firstHandle);
    NLS::Base::CompleteNoClear(secondHandle);
    NLS::Base::DrainAcceptedJobs();
    EXPECT_TRUE(entered);
    EXPECT_NE(firstHandle.id, 0u);
    EXPECT_NE(secondHandle.id, 0u);
    EXPECT_EQ(rejected.id, 0u);
    EXPECT_EQ(cancelled.load(), 0u);
    const auto recovered = NLS::Base::ScheduleBackgroundJob(other);
    ASSERT_NE(recovered.id, 0u);
    NLS::Base::CompleteNoClear(recovered);
    EXPECT_EQ(completed.load(), 2u);
    EXPECT_EQ(cancelled.load(), 0u);
}

TEST_F(JobsUnifiedSchedulerTests, BackgroundCapacityIncludesWaitingAndReadyMainContinuations)
{
    auto config = Config(1u);
    config.maxPendingJobCount = 2u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    struct Blocker
    {
        std::atomic<bool> release{false};
    } blocker;
    NLS::Base::BackgroundJobDesc background;
    background.userData = &blocker;
    background.function = [](void* raw)
    {
        auto& blocker = *static_cast<Blocker*>(raw);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!blocker.release.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
    };
    const auto handle = NLS::Base::ScheduleBackgroundJob(background);
    std::atomic<size_t> completed{0u};
    NLS::Base::MainThreadContinuationDesc continuation;
    continuation.function = Increment;
    continuation.userData = &completed;
    continuation.dependency = handle;
    const bool firstAccepted = NLS::Base::ScheduleMainThreadContinuation(continuation);
    const bool rejected = NLS::Base::ScheduleMainThreadContinuation(continuation);
    blocker.release.store(true);
    NLS::Base::CompleteNoClear(handle);
    EXPECT_NE(handle.id, 0u);
    EXPECT_TRUE(firstAccepted);
    EXPECT_FALSE(rejected);
    continuation.dependency = {};
    ASSERT_TRUE(NLS::Base::ScheduleMainThreadContinuation(continuation));
    NLS::Base::BackgroundJobDesc next;
    next.function = Increment;
    next.userData = &completed;
    EXPECT_EQ(NLS::Base::ScheduleBackgroundJob(next).id, 0u);
    EXPECT_EQ(NLS::Base::DrainMainThreadContinuations(), 2u);
    EXPECT_EQ(completed.load(), 2u);
    const auto recovered = NLS::Base::ScheduleBackgroundJob(next);
    ASSERT_NE(recovered.id, 0u);
    NLS::Base::CompleteNoClear(recovered);
    EXPECT_EQ(completed.load(), 3u);
}


TEST_F(JobsUnifiedSchedulerTests, OwnerTrackedDispatchSharesCapacityAndRejectsWithoutTakingPayload)
{
    auto config = Config(0u);
    config.maxPendingJobCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    std::atomic<size_t> completed{0u}, cancelled{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    desc.cancelFunction = Increment;
    desc.cancelUserData = &cancelled;
    auto ordinary = NLS::Base::ScheduleJob(desc);
    EXPECT_FALSE(NLS::Base::DispatchJob(desc));
    EXPECT_EQ(cancelled.load(), 0u);
    NLS::Base::Complete(ordinary);
    EXPECT_TRUE(NLS::Base::DispatchJob(desc));
    EXPECT_EQ(NLS::Base::ScheduleJob(desc).id, 0u);
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
    EXPECT_EQ(completed.load(), 1u);
    EXPECT_EQ(cancelled.load(), 1u);
}

TEST_F(JobsUnifiedSchedulerTests, OwnerTrackedDispatchExceptionReleasesCapacityWithoutCancelingStartedPayload)
{
    auto config = Config(0u);
    config.maxPendingJobCount = 1u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    std::atomic<size_t> cancelled{0u}, completed{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = [](void*) { throw std::runtime_error("dispatch failure"); };
    desc.cancelFunction = Increment;
    desc.cancelUserData = &cancelled;
    ASSERT_TRUE(NLS::Base::DispatchJob(desc));
    EXPECT_TRUE(NLS::Base::ExecuteOneJobQueueJob());
    EXPECT_EQ(cancelled.load(), 0u);
    desc.function = Increment;
    desc.userData = &completed;
    ASSERT_TRUE(NLS::Base::DispatchJob(desc));
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(completed.load(), 1u);
    EXPECT_EQ(cancelled.load(), 0u);
}

TEST_F(JobsUnifiedSchedulerTests, OwnerTrackedDispatchDrainWaitsRunningCallbackAndItsDescendant)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    struct Data
    {
        std::atomic<bool> entered{false}, release{false}, accepted{false};
        std::atomic<size_t> completed{0u};
    } data;
    NLS::Base::JobScheduleDesc desc;
    desc.userData = &data;
    desc.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        data.entered.store(true);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!data.release.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        NLS::Base::JobScheduleDesc child;
        child.function = Increment;
        child.userData = &data.completed;
        data.accepted.store(NLS::Base::DispatchJob(child));
    };
    ASSERT_TRUE(NLS::Base::DispatchJob(desc));
    const bool entered = WaitUntil([&] { return data.entered.load(); });
    NLS::Base::DrainAcceptedJobs([&] { data.release.store(true); });
    EXPECT_TRUE(entered);
    EXPECT_TRUE(data.accepted.load());
    EXPECT_EQ(data.completed.load(), 1u);
}

TEST_F(JobsUnifiedSchedulerTests, OwnerTrackedImmediateShutdownCancelsQueuedOnceAndJoinsRunningCallback)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    struct Data
    {
        std::atomic<bool> entered{false}, release{false}, stopped{false};
        std::atomic<size_t> completed{0u}, cancelled{0u};
    } data;
    NLS::Base::JobScheduleDesc running;
    running.userData = &data;
    running.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        data.entered.store(true);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!data.release.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        data.completed.fetch_add(1u);
    };
    ASSERT_TRUE(NLS::Base::DispatchJob(running));
    const bool entered = WaitUntil([&] { return data.entered.load(); });
    NLS::Base::JobScheduleDesc queued;
    queued.function = Increment;
    queued.userData = &data.completed;
    queued.cancelFunction = Increment;
    queued.cancelUserData = &data.cancelled;
    const bool accepted = NLS::Base::DispatchJob(queued);
    std::thread shutdown([&]
    {
        NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
        data.stopped.store(true);
    });
    const bool cancelled = WaitUntil([&] { return data.cancelled.load() != 0u; });
    EXPECT_FALSE(data.stopped.load());
    data.release.store(true);
    shutdown.join();
    EXPECT_TRUE(entered);
    EXPECT_TRUE(accepted);
    EXPECT_TRUE(cancelled);
    EXPECT_EQ(data.cancelled.load(), 1u);
    EXPECT_EQ(data.completed.load(), 1u);
    EXPECT_TRUE(data.stopped.load());
}

TEST_F(JobsUnifiedSchedulerTests, OwnerTrackedWorkerCanCompleteNestedOrdinaryJob)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    struct Data
    {
        std::atomic<size_t> completed{0u};
        std::atomic<bool> done{false};
    } data;
    NLS::Base::JobScheduleDesc desc;
    desc.userData = &data;
    desc.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        NLS::Base::JobScheduleDesc child;
        child.function = Increment;
        child.userData = &data.completed;
        const auto handle = NLS::Base::ScheduleJob(child);
        NLS::Base::CompleteNoClear(handle);
        data.done.store(NLS::Base::GetCompletionStatus(handle) == NLS::Base::JobCompletionStatus::Succeeded);
    };
    ASSERT_TRUE(NLS::Base::DispatchJob(desc));
    EXPECT_TRUE(WaitUntil([&] { return data.done.load(); }));
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(data.completed.load(), 1u);
}

TEST_F(JobsUnifiedSchedulerTests, OwnerTrackedDispatchRejectsJobDependencies)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    std::atomic<size_t> completed{0u}, cancelled{0u};
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &completed;
    const auto dependency = NLS::Base::ScheduleJob(desc);
    desc.dependency = dependency;
    desc.cancelFunction = Increment;
    desc.cancelUserData = &cancelled;
    EXPECT_FALSE(NLS::Base::DispatchJob(desc));
    EXPECT_EQ(cancelled.load(), 0u);
    NLS::Base::CompleteNoClear(dependency);
    EXPECT_EQ(completed.load(), 1u);
}


TEST_F(JobsUnifiedSchedulerTests, OrdinarySingleChildSubmissionWakesAnotherWorkerWhileParentBlocks)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(2u)));
    struct Data
    {
        std::promise<void> child;
        std::future<void> childReady = child.get_future();
        std::promise<bool> parent;
    } data;
    auto parentReady = data.parent.get_future();
    NLS::Base::JobScheduleDesc desc;
    desc.userData = &data;
    desc.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        NLS::Base::JobScheduleDesc child;
        child.function = [](void* value) { static_cast<std::promise<void>*>(value)->set_value(); };
        child.userData = &data.child;
        const auto handle = NLS::Base::ScheduleJob(child);
        data.parent.set_value(handle.id != 0u && data.childReady.wait_for(5s) == std::future_status::ready);
    };
    ASSERT_NE(NLS::Base::ScheduleJob(desc).id, 0u);
    ASSERT_EQ(parentReady.wait_for(6s), std::future_status::ready);
    EXPECT_TRUE(parentReady.get());
    NLS::Base::DrainAcceptedJobs();
}

TEST_F(JobsUnifiedSchedulerTests, GraphSingleChildSubmissionWakesAnotherWorkerBeforeParentBodyReturns)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(2u)));
    namespace TG = NLS::Base;
    TG::TaskGraphConfig config;
    config.workerCount = 2u;
    TG::TaskGraph graph(config);
    ASSERT_TRUE(graph.Start());
    std::promise<void> child;
    auto childReady = child.get_future();
    std::atomic<bool> observed{false};
    TG::TaskDesc parent;
    parent.function = [&]
    {
        TG::TaskDesc nested;
        nested.function = [&] { child.set_value(); };
        const auto handle = graph.Submit(std::move(nested));
        observed.store(handle.IsValid() && childReady.wait_for(5s) == std::future_status::ready);
    };
    auto submission = graph.SubmitTracked(std::move(parent));
    EXPECT_TRUE(submission.completion.WaitFor(6s));
    graph.Shutdown();
    EXPECT_TRUE(observed.load());
}


TEST_F(JobsUnifiedSchedulerTests, DependencyFanOutWakesAllAvailableWorkers)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(4u)));
    struct Data
    {
        std::atomic<bool> releaseRoot{false};
        std::atomic<size_t> started{0u}, observedAll{0u}, finished{0u};
    } data;
    NLS::Base::JobScheduleDesc root;
    root.userData = &data;
    root.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!data.releaseRoot.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
    };
    const auto rootHandle = NLS::Base::ScheduleJob(root);
    bool accepted = rootHandle.id != 0u;
    NLS::Base::JobScheduleDesc child;
    child.userData = &data;
    child.function = [](void* raw)
    {
        auto& data = *static_cast<Data*>(raw);
        data.started.fetch_add(1u);
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (data.started.load() != 4u && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        if (data.started.load() == 4u)
            data.observedAll.fetch_add(1u);
        data.finished.fetch_add(1u);
    };
    for (size_t i = 0; i < 4u; ++i)
        accepted &= NLS::Base::ScheduleJobDepends(child, rootHandle).id != 0u;
    data.releaseRoot.store(true);
    // Do not assist from this fifth thread: all four pool workers must wake.
    const bool finished = WaitUntil([&] { return data.finished.load() == 4u; });
    NLS::Base::DrainAcceptedJobs();
    EXPECT_TRUE(accepted);
    EXPECT_TRUE(finished);
    EXPECT_EQ(data.observedAll.load(), 4u);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
namespace
{
    struct ScopedJobShutdown
    {
        ~ScopedJobShutdown() { NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate); }
    };

    bool WaitForWaitingForegroundWorkers(const size_t expected)
    {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            // Count registered waiters, rather than infer sleeping from an idle
            // interval. Registration already arms the persistent wake signal.
            if (NLS::Base::GetWaitingForegroundWorkerCountForTesting() == expected)
                return true;
            std::this_thread::yield();
        }
        return NLS::Base::GetWaitingForegroundWorkerCountForTesting() == expected;
    }
}

TEST_F(JobsUnifiedSchedulerTests, ParkedWorkerRepeatedlyWakesForIndividualSubmissions)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    std::atomic<size_t> executed{0u};
    for (size_t round = 0u; round < 64u; ++round)
    {
        SCOPED_TRACE(round);
        ASSERT_TRUE(WaitForWaitingForegroundWorkers(1u));
        struct Data
        {
            std::atomic<size_t>* executed;
            std::promise<std::thread::id> completed;
        } data{&executed};
        auto completed = data.completed.get_future();
        NLS::Base::JobScheduleDesc desc;
        desc.userData = &data;
        desc.function = [](void* raw)
        {
            auto& data = *static_cast<Data*>(raw);
            data.executed->fetch_add(1u);
            data.completed.set_value(std::this_thread::get_id());
        };
        ASSERT_NE(NLS::Base::ScheduleJob(desc).id, 0u);
        // Do not let Complete/Drain execute the submitted job until the worker
        // has demonstrated that it woke. Drain also protects storage on failure.
        const auto status = completed.wait_for(3s);
        NLS::Base::DrainAcceptedJobs();
        ASSERT_EQ(status, std::future_status::ready);
        EXPECT_NE(completed.get(), std::this_thread::get_id());
        EXPECT_EQ(executed.load(), round + 1u);
    }
}

TEST_F(JobsUnifiedSchedulerTests, SingleConcurrentBatchWakesAllParkedWorkers)
{
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(4u)));
    ASSERT_TRUE(WaitForWaitingForegroundWorkers(4u));
    struct Data
    {
        std::atomic<size_t> started{0u}, timedOut{0u};
        std::promise<void> allStarted;
        std::promise<void> release;
        std::shared_future<void> releaseFuture;
        std::mutex mutex;
        std::vector<std::thread::id> workerThreads;
    } data;
    data.releaseFuture = data.release.get_future().share();
    auto allStarted = data.allStarted.get_future();
    std::vector<NLS::Base::JobScheduleDesc> jobs(4u);
    for (auto& desc : jobs)
    {
        desc.userData = &data;
        desc.function = [](void* raw)
        {
            auto& data = *static_cast<Data*>(raw);
            {
                std::lock_guard lock(data.mutex);
                data.workerThreads.push_back(std::this_thread::get_id());
            }
            if (data.started.fetch_add(1u) + 1u == 4u)
                data.allStarted.set_value();
            if (data.releaseFuture.wait_for(5s) != std::future_status::ready)
                data.timedOut.fetch_add(1u);
        };
    }
    const auto batch = NLS::Base::ScheduleDifferentJobsConcurrent(jobs.data(), jobs.size());
    ASSERT_NE(batch.id, 0u);
    // This fifth thread never assists. All four callbacks must enter before
    // any of them can finish and make the same worker available a second time.
    const auto status = allStarted.wait_for(3s);
    data.release.set_value();
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(status, std::future_status::ready);
    EXPECT_EQ(data.timedOut.load(), 0u);
    EXPECT_EQ(NLS::Base::GetCompletionStatus(batch), NLS::Base::JobCompletionStatus::Succeeded);
    ASSERT_EQ(data.workerThreads.size(), 4u);
    for (size_t first = 0u; first < data.workerThreads.size(); ++first)
    {
        EXPECT_NE(data.workerThreads[first], std::this_thread::get_id());
        for (size_t second = first + 1u; second < data.workerThreads.size(); ++second)
            EXPECT_NE(data.workerThreads[first], data.workerThreads[second]);
    }
}

TEST_F(JobsUnifiedSchedulerTests, ShutdownWakesAllParkedWorkers)
{
    for (const auto mode : {NLS::Base::JobSystemShutdownMode::DrainAcceptedWork,
                           NLS::Base::JobSystemShutdownMode::Immediate})
    {
        SCOPED_TRACE(static_cast<int>(mode));
        ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(4u)));
        ASSERT_TRUE(WaitForWaitingForegroundWorkers(4u));
        std::promise<void> stopped;
        auto completed = stopped.get_future();
        std::thread shutdown([&stopped, mode]
        {
            NLS::Base::ShutdownJobSystem(mode);
            stopped.set_value();
        });
        EXPECT_EQ(completed.wait_for(5s), std::future_status::ready);
        // Never detach a lifecycle owner into subsequent tests. CTest's process
        // timeout remains the outer bound if shutdown itself fails to return.
        shutdown.join();
        EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
    }
}

TEST_F(JobsUnifiedSchedulerTests, OwnerTrackedRecordsReuseAfterSuccessAndFailure)
{
    std::atomic<size_t> bodies{0u}, cancellations{0u};
    ScopedJobShutdown shutdown;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    NLS::Base::JobScheduleDesc desc;
    desc.userData = &bodies;
    desc.cancelFunction = Increment;
    desc.cancelUserData = &cancellations;
    for (size_t index = 0u; index < 256u; ++index)
    {
        desc.function = index % 2u == 0u ? Increment : +[](void* data)
        {
            Increment(data);
            throw std::runtime_error("expected owner-tracked failure");
        };
        ASSERT_TRUE(NLS::Base::DispatchJob(desc));
        ASSERT_TRUE(NLS::Base::ExecuteOneJobQueueJob());
    }
    // The last cached record is Failed. Neither accepted-work drain nor
    // shutdown may treat a retained anonymous cache entry as unfinished work.
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(bodies.load(), 256u);
    EXPECT_EQ(cancellations.load(), 0u);
    const auto stats = NLS::Base::GetDispatchReuseStatsForTesting();
    EXPECT_EQ(stats.allocations, 1u);
    EXPECT_EQ(stats.reuses, 255u);
    EXPECT_EQ(stats.cached, 1u);
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
    EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
}

TEST_F(JobsUnifiedSchedulerTests, ReusedDispatchPreservesCapacityAndPendingCancellation)
{
    std::atomic<size_t> bodies{0u}, cancellations{0u};
    ScopedJobShutdown shutdown;
    auto config = Config(0u);
    config.maxPendingJobCount = 2u;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &bodies;
    desc.cancelFunction = Increment;
    desc.cancelUserData = &cancellations;
    ASSERT_TRUE(NLS::Base::DispatchJob(desc));
    ASSERT_TRUE(NLS::Base::ExecuteOneJobQueueJob());
    // A retained anonymous record consumes no callback capacity and cannot
    // shadow either public handle in the same foreground map.
    auto firstPublic = NLS::Base::ScheduleJob(desc);
    auto secondPublic = NLS::Base::ScheduleJob(desc);
    ASSERT_NE(firstPublic.id, 0u);
    ASSERT_NE(secondPublic.id, 0u);
    EXPECT_FALSE(NLS::Base::DispatchJob(desc));
    NLS::Base::Complete(firstPublic);
    NLS::Base::Complete(secondPublic);
    EXPECT_EQ(cancellations.load(), 0u);
    ASSERT_TRUE(NLS::Base::DispatchJob(desc)); // Reuses a consumed callback record.
    ASSERT_TRUE(NLS::Base::DispatchJob(desc));
    EXPECT_FALSE(NLS::Base::DispatchJob(desc));
    EXPECT_EQ(NLS::Base::GetDispatchReuseStatsForTesting().reuses, 1u);
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
    EXPECT_EQ(bodies.load(), 3u);
    EXPECT_EQ(cancellations.load(), 2u);
}

TEST_F(JobsUnifiedSchedulerTests, CompletedDispatchCacheIsBoundedAndClearedOnRestart)
{
    std::atomic<size_t> bodies{0u};
    ScopedJobShutdown shutdown;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &bodies;
    for (size_t index = 0u; index < 256u; ++index)
        ASSERT_TRUE(NLS::Base::DispatchJob(desc));
    while (NLS::Base::ExecuteOneJobQueueJob()) {}
    const auto stats = NLS::Base::GetDispatchReuseStatsForTesting();
    EXPECT_EQ(bodies.load(), 256u);
    EXPECT_EQ(stats.allocations, 256u);
    EXPECT_GT(stats.cached, 0u);
    EXPECT_LE(stats.cached, 64u);
    for (size_t index = 0u; index < 128u; ++index)
    {
        ASSERT_TRUE(NLS::Base::DispatchJob(desc));
        ASSERT_TRUE(NLS::Base::ExecuteOneJobQueueJob());
    }
    EXPECT_EQ(NLS::Base::GetDispatchReuseStatsForTesting().allocations, 256u);
    EXPECT_EQ(bodies.load(), 384u);
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(NLS::Base::GetDispatchReuseStatsForTesting().cached, stats.cached);
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    const auto restarted = NLS::Base::GetDispatchReuseStatsForTesting();
    EXPECT_EQ(restarted.allocations, 0u);
    EXPECT_EQ(restarted.reuses, 0u);
    EXPECT_EQ(restarted.cached, 0u);
    ASSERT_TRUE(NLS::Base::DispatchJob(desc));
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(bodies.load(), 385u);
    EXPECT_EQ(NLS::Base::GetDispatchReuseStatsForTesting().allocations, 1u);
    EXPECT_EQ(NLS::Base::GetDispatchReuseStatsForTesting().cached, 1u);
}

TEST_F(JobsUnifiedSchedulerTests, PublicJobHandlesStayValidAcrossAnonymousRecordReuse)
{
    std::atomic<size_t> bodies{0u};
    ScopedJobShutdown shutdown;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(0u)));
    NLS::Base::JobScheduleDesc desc;
    desc.function = Increment;
    desc.userData = &bodies;
    const auto completed = NLS::Base::ScheduleJob(desc);
    ASSERT_NE(completed.id, 0u);
    NLS::Base::CompleteNoClear(completed);
    for (size_t index = 0u; index < 128u; ++index)
    {
        ASSERT_TRUE(NLS::Base::DispatchJob(desc));
        ASSERT_TRUE(NLS::Base::ExecuteOneJobQueueJob());
    }
    EXPECT_EQ(NLS::Base::GetCompletionStatus(completed), NLS::Base::JobCompletionStatus::Succeeded);
    auto dependent = NLS::Base::ScheduleJobDepends(desc, completed);
    ASSERT_NE(dependent.id, 0u);
    NLS::Base::Complete(dependent);
    EXPECT_EQ(bodies.load(), 130u);
}

TEST_F(JobsUnifiedSchedulerTests, CachedDispatchReferenceSurvivesPublicQueueGrowth)
{
    constexpr size_t publicJobCount = 1024u;
    std::vector<std::atomic<size_t>> executions(publicJobCount + 2u);
    struct State
    {
        std::atomic<bool> entered{false}, release{false}, ranOnWorker{false};
        std::atomic<size_t> blockerExecutions{0u};
    } state;
    struct Cleanup
    {
        State& state;
        ~Cleanup()
        {
            // Unblock before shutdown joins the worker, including early ASSERT
            // and setup timeout paths. All callback data outlives this guard.
            state.release.store(true);
            NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::Immediate);
        }
    } cleanup{state};
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));

    NLS::Base::JobScheduleDesc anonymous;
    anonymous.function = Increment;
    anonymous.userData = &executions.front();
    ASSERT_TRUE(NLS::Base::DispatchJob(anonymous));
    NLS::Base::DrainAcceptedJobs();
    ASSERT_EQ(NLS::Base::GetDispatchReuseStatsForTesting().cached, 1u);

    NLS::Base::JobScheduleDesc blocker;
    blocker.userData = &state;
    blocker.function = [](void* raw)
    {
        auto& state = *static_cast<State*>(raw);
        state.blockerExecutions.fetch_add(1u);
        state.ranOnWorker.store(NLS::Base::IsForegroundWorkerThread());
        state.entered.store(true);
        while (!state.release.load())
            std::this_thread::yield();
    };
    ASSERT_NE(NLS::Base::ScheduleJob(blocker).id, 0u);
    ASSERT_TRUE(WaitUntil([&] { return state.entered.load(); }));

    // Grow the map while its cached anonymous entry stays resident. Holding the
    // sole worker prevents public retirement from hiding bucket-growth coverage.
    for (size_t index = 0u; index < publicJobCount; ++index)
    {
        NLS::Base::JobScheduleDesc job;
        job.function = Increment;
        job.userData = &executions[index + 1u];
        ASSERT_NE(NLS::Base::ScheduleJob(job).id, 0u);
    }
    anonymous.userData = &executions.back();
    ASSERT_TRUE(NLS::Base::DispatchJob(anonymous));
    const auto reused = NLS::Base::GetDispatchReuseStatsForTesting();
    EXPECT_EQ(reused.allocations, 1u);
    EXPECT_EQ(reused.reuses, 1u);

    state.release.store(true);
    NLS::Base::DrainAcceptedJobs();
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
    EXPECT_TRUE(state.ranOnWorker.load());
    EXPECT_EQ(state.blockerExecutions.load(), 1u);
    for (size_t index = 0u; index < executions.size(); ++index)
        EXPECT_EQ(executions[index].load(), 1u) << "callback " << index;
    EXPECT_FALSE(NLS::Base::IsJobSystemInitialized());
}

TEST_F(JobsUnifiedSchedulerTests, ReusedDispatchRefreshesDiagnosticIdentityAndOwnedNames)
{
    std::atomic<size_t> bodies{0u};
    ScopedJobShutdown shutdown;
    NLS::Base::ResetJobDiagnosticsForTesting();
    auto config = Config(0u);
    config.enableDiagnostics = true;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(config));
    std::vector<std::string> names;
    for (size_t index = 0u; index < 4u; ++index)
    {
        names.push_back("dispatch-reuse-" + std::to_string(index));
        std::string temporary = names.back();
        NLS::Base::JobScheduleDesc desc;
        desc.function = Increment;
        desc.userData = &bodies;
        desc.debugName = temporary.c_str();
        ASSERT_TRUE(NLS::Base::DispatchJob(desc));
        temporary.assign("mutated caller storage");
        ASSERT_TRUE(NLS::Base::ExecuteOneJobQueueJob());
    }
    const auto snapshot = NLS::Base::CopyJobDiagnosticSnapshot();
    uint64_t previousId = 0u;
    for (const auto& name : names)
    {
        std::vector<NLS::Base::JobDiagnosticRecord> records;
        for (const auto& record : snapshot.recentJobs)
            if (record.debugName == name)
                records.push_back(record);
        ASSERT_EQ(records.size(), 3u);
        EXPECT_EQ(records[0].state, NLS::Base::JobLifecycleState::Queued);
        EXPECT_EQ(records[1].state, NLS::Base::JobLifecycleState::Running);
        EXPECT_EQ(records[2].state, NLS::Base::JobLifecycleState::Completed);
        EXPECT_GT(records[0].id, previousId);
        EXPECT_LT(records[0].id, 1ull << 63u);
        EXPECT_EQ(records[1].id, records[0].id);
        EXPECT_EQ(records[2].id, records[0].id);
        previousId = records[0].id;
    }
    EXPECT_EQ(bodies.load(), 4u);
    EXPECT_EQ(NLS::Base::GetDispatchReuseStatsForTesting().allocations, 1u);
}

TEST_F(JobsUnifiedSchedulerTests, SingleWorkerGraphChainReusesDispatchRecordsWithZeroRetention)
{
    namespace TG = NLS::Base;
    std::atomic<size_t> bodies{0u};
    ScopedJobShutdown shutdown;
    ASSERT_TRUE(NLS::Base::InitializeJobSystem(Config(1u)));
    TG::TaskGraphConfig config{1u};
    config.retainedTerminalTaskCount = 0u;
    TG::TaskGraph graph(config);
    ASSERT_TRUE(graph.RegisterCurrentThread(TG::NamedThread::Game));
    TG::TaskDesc root;
    root.function = [] {};
    root.targetThread = TG::NamedThread::Game;
    auto tail = graph.SubmitTracked(std::move(root));
    constexpr size_t length = 2000u;
    for (size_t index = 0u; index < length; ++index)
    {
        TG::TaskDesc node;
        node.function = [&] { ++bodies; };
        node.prerequisites = {tail.handle};
        tail = graph.SubmitTracked(std::move(node));
        ASSERT_TRUE(tail.handle.IsValid());
    }
    EXPECT_TRUE(tail.completion.WaitFor(5s));
    graph.Shutdown();
    NLS::Base::DrainAcceptedJobs();
    EXPECT_EQ(bodies.load(), length);
    const auto stats = NLS::Base::GetDispatchReuseStatsForTesting();
    EXPECT_LT(stats.allocations, 16u);
    EXPECT_GE(stats.reuses, length - 16u);
    RecordProperty("dispatch_allocations", std::to_string(stats.allocations));
    RecordProperty("dispatch_reuses", std::to_string(stats.reuses));
}
#endif
