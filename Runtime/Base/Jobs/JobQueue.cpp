#include "Jobs/JobQueue.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <optional>
#include <sstream>

#include "Jobs/JobSystem.h"
#include "Jobs/BackgroundJobQueue.h"
#include "Jobs/JobDiagnostics.h"
#include "Jobs/JobSafety.h"
#include "Profiling/Profiler.h"

namespace NLS::Base
{
    namespace
    {
        constexpr size_t kRetiredHandleHistoryLimit = 4096u;
        // Public foreground IDs use the low 63 bits; BackgroundJobQueue uses
        // this same high bit for public background handles. These tokens never
        // leave the foreground map/ready queues as JobHandles.
        constexpr uint64_t kOwnerTrackedReadyKeyBit = 1ull << 63u;
        constexpr uint32_t kMaxHighPriorityDispatchStreak = 8u;
        thread_local JobQueue* g_foregroundWorkerQueue = nullptr;
        thread_local uint32_t g_foregroundWorkerIndex = 0u;
        thread_local uint32_t g_highPriorityDispatchStreak = 0u;
        thread_local uint32_t g_nonLowPriorityDispatchStreak = 0u;
        thread_local uint32_t g_priorityQueueGeneration = 0u;
        std::atomic<uint32_t> g_nextQueueGeneration{1u};

        uint32_t AllocateQueueGeneration()
        {
            uint32_t generation = 0u;
            do
            {
                generation = g_nextQueueGeneration.fetch_add(1u, std::memory_order_relaxed);
            } while (generation == 0u);
            return generation;
        }
    }

    JobQueue::~JobQueue()
    {
        Shutdown(JobSystemShutdownMode::Immediate);
    }

    namespace
    {
        void NotifyCrossQueueDependencyIfNeeded(const bool needed)
        {
            if (needed)
                NotifyBackgroundDependencyChanged();
        }

        void RunUserCallback(
            const JobFunction function,
            void* userData,
            const uint64_t jobId,
            const char* message)
        {
            if (function == nullptr)
                return;
            try
            {
                function(userData);
            }
            catch (...)
            {
                RecordJobViolation(
                    JobViolationKind::CallbackException,
                    jobId,
                    message);
            }
        }

        class JobWorkerExecutionScope
        {
        public:
            explicit JobWorkerExecutionScope(const JobHandle handle)
            {
                EnterJobWorkerExecution(handle);
            }

            ~JobWorkerExecutionScope()
            {
                ExitJobWorkerExecution();
            }

            JobWorkerExecutionScope(const JobWorkerExecutionScope&) = delete;
            JobWorkerExecutionScope& operator=(const JobWorkerExecutionScope&) = delete;
        };
    }

    bool JobQueue::Start(const uint32_t workerCount, const size_t maxPendingJobCount)
    {
        Shutdown(JobSystemShutdownMode::Immediate);

        {
            std::lock_guard lock(m_mutex);
            m_acceptingWork = true;
            m_shutdownRequested = false;
            m_queueGeneration = AllocateQueueGeneration();
            m_maxPendingJobCount = std::max(size_t{1u}, maxPendingJobCount);
            m_pendingJobCount = 0u;
            m_externalDependencyGroupCount = 0u;
#if defined(NLS_ENABLE_TEST_HOOKS)
            m_dispatchAllocations = m_dispatchReuses = 0u;
#endif
            m_workerQueues.clear();
            m_workerQueues.reserve(workerCount);
            for (uint32_t index = 0u; index < workerCount; ++index)
                m_workerQueues.push_back(std::make_unique<ReadyQueue>());
            m_workerStealCount.store(0u, std::memory_order_relaxed);
            m_workerLocalExecutionCount.store(0u, std::memory_order_relaxed);
            m_workerInjectionExecutionCount.store(0u, std::memory_order_relaxed);
        }

        try
        {
            m_workers.reserve(workerCount);
            for (uint32_t workerIndex = 0u; workerIndex < workerCount; ++workerIndex)
                m_workers.emplace_back([this, workerIndex] { WorkerLoop(workerIndex); });
        }
        catch (...)
        {
            Shutdown(JobSystemShutdownMode::Immediate);
            return false;
        }

        return true;
    }

    void JobQueue::Shutdown(const JobSystemShutdownMode mode)
    {
        if (mode == JobSystemShutdownMode::DrainAcceptedWork)
        {
            while (true)
            {
                bool hasUnfinishedWork = false;
                StopAcceptingWork();
                KickAllPending();

                {
                    std::lock_guard lock(m_mutex);
                    hasUnfinishedWork = HasUnfinishedGroupsLocked();
                }

                if (!hasUnfinishedWork)
                    break;

                WakeExternalDependencyReadyGroups();
                if (!ExecuteOneJob())
                {
                    std::unique_lock lock(m_mutex);
                    m_completionAvailable.wait_for(lock, std::chrono::milliseconds(1));
                }
            }
        }

        std::vector<std::thread> workers;
        std::vector<std::pair<JobFunction, void*>> pendingCleanup;
        std::vector<GroupPtr> groupsToRetire;
        bool notifyCrossQueueDependency = false;
        {
            std::lock_guard lock(m_mutex);
            m_acceptingWork = false;
            m_shutdownRequested = true;
            if (mode == JobSystemShutdownMode::Immediate)
                pendingCleanup = CancelPendingLocked(groupsToRetire, notifyCrossQueueDependency);
            workers = std::move(m_workers);
        }
        m_workAvailable.notify_all();
        m_completionAvailable.notify_all();
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);

        for (const auto& [cleanupFunction, cleanupUserData] : pendingCleanup)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                0u,
                "Foreground job cleanup callback threw an exception.");
        }
        RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);

        for (auto& worker : workers)
        {
            if (worker.joinable())
                worker.join();
        }

        {
            std::unique_lock lock(m_mutex);
            m_completionAvailable.wait(
                lock,
                [this]
                {
                    return !HasUnfinishedGroupsLocked();
                });
        }

        {
            std::lock_guard lock(m_mutex);
            const bool singleWorker = m_workerQueues.size() == 1u;
            {
                std::unique_lock readyLock(m_injectionQueue.mutex, std::defer_lock);
                if (!singleWorker)
                    readyLock.lock();
                for (auto& queue : m_injectionQueue.priorities)
                    queue.clear();
                m_injectionQueue.size.store(0u, std::memory_order_relaxed);
            }
            for (auto& workerQueue : m_workerQueues)
            {
                std::unique_lock readyLock(workerQueue->mutex, std::defer_lock);
                if (!singleWorker)
                    readyLock.lock();
                for (auto& queue : workerQueue->priorities)
                    queue.clear();
                workerQueue->size.store(0u, std::memory_order_relaxed);
            }
            m_readyCount.store(0u, std::memory_order_relaxed);
            for (auto& count : m_readyPriorityCounts)
                count.store(0u, std::memory_order_relaxed);
            m_pendingJobCount = 0u;
            m_externalDependencyGroupCount = 0u;
            m_groups.clear();
            m_dispatchCache.fill(nullptr);
            m_dispatchCacheSize = 0u;
            m_retiredGenerations.clear();
            m_retiredStatuses.clear();
            m_retiredOrder.clear();
            m_shutdownRequested = false;
        }
    }

    JobHandle JobQueue::ScheduleJob(const JobScheduleDesc& desc)
    {
        return ScheduleJobDepends(desc, desc.dependency);
    }

    bool JobQueue::DispatchJob(const JobScheduleDesc& desc, const bool tailContinuation)
    {
        if (desc.function == nullptr || desc.dependency.id != 0u || desc.dependency.generation != 0u)
        {
            RecordJobViolation(desc.function == nullptr ? JobViolationKind::NullCallback : JobViolationKind::InvalidHandle,
                desc.dependency.id, "Owner-tracked dispatch requires a callback with no JobHandle dependency.");
            return false;
        }
        bool notifyWorker = true;
        {
            std::lock_guard lock(m_mutex);
            if (!m_acceptingWork || m_shutdownRequested || !CanAcceptJobsLocked(1u))
            {
                RecordJobViolation(m_acceptingWork && !m_shutdownRequested ?
                    JobViolationKind::QueueCapacityExceeded : JobViolationKind::ShutdownSchedulingRejected,
                    0u, "Owner-tracked dispatch was rejected by scheduler state or callback capacity.");
                return false;
            }
            auto group = TakeReusableDispatchLocked();
            const bool reused = group != nullptr;
            bool counted = false;
            try
            {
                if (reused)
                {
                    // Anonymous dispatches have no per-job arrays or dependencies.
                    // Descriptor fields are overwritten below; only these lifecycle
                    // flags changed while the previous callback was being claimed.
                    group->debugName.clear();
                    group->completedByThread.clear();
                    group->pendingDependencyFlows.clear();
                    group->state = GroupState::WaitingForDependencies;
                    group->cleanupConsumed = false;
                    group->cancellationRequested = false;
                    group->queuedDiagnosticRecorded = false;
                    group->runningDiagnosticRecorded = false;
                }
                else
                {
                    group = std::make_shared<JobGroup>();
#if defined(NLS_ENABLE_TEST_HOOKS)
                    ++m_dispatchAllocations;
#endif
                }
                group->id = m_nextGroupId++;
                if (!reused)
                    group->readyKey = kOwnerTrackedReadyKeyBit | group->id;
                group->generation = m_queueGeneration;
                group->ownerTracked = true;
                group->priority = desc.priority;
                group->safetyPolicy = desc.safetyPolicy;
                // TaskGraph already profiles and retains its node name. Copy a name
                // only when the optional Jobs diagnostic history needs it.
                const bool diagnosticsEnabled = AreJobDiagnosticsEnabled();
                if (diagnosticsEnabled && desc.debugName != nullptr)
                    group->debugName = desc.debugName;
                group->completeFunction = desc.function;
                group->completeUserData = desc.userData;
                group->cancelFunction = desc.cancelFunction;
                group->cancelUserData = desc.cancelUserData;
                if (!reused)
                    m_groups.emplace(group->readyKey, group);
                ++m_pendingJobCount;
                counted = true;
                // Anonymous records always have one validated callback and no
                // dependencies, so they cannot take the dependency-only path.
                group->state = GroupState::Queued;
                group->queuedDiagnosticRecorded = true;
                if (diagnosticsEnabled)
                {
                    RecordJobDiagnostic(
                        group->id, group->generation, JobLifecycleState::Queued,
                        group->debugName.c_str(), nullptr, 0u);
                }
                PushReadyGroupLocked(group);
                if (tailContinuation && IsWorkerThread() &&
                    IsExecutingJobWorkerThread() && GetCurrentJobWorkerHandle().id == 0u)
                {
                    notifyWorker = m_workerQueues[g_foregroundWorkerIndex]->size.load(std::memory_order_acquire) > 1u;
                }
            }
            catch (...)
            {
                // Reused records already reside in the map, so even descriptor
                // allocation failures must remove the uncached record. Ready
                // insertion has its strong guarantee and m_mutex blocks claims.
                if (group != nullptr)
                    m_groups.erase(group->readyKey);
                if (counted)
                    --m_pendingJobCount;
                throw;
            }
        }
        if (notifyWorker)
            m_workAvailable.notify_one();
        return true;
    }

    JobHandle JobQueue::ScheduleJobDepends(const JobScheduleDesc& desc, const JobHandle dependency)
    {
        return ScheduleJobs(
            {desc},
            dependency,
            nullptr,
            nullptr,
            desc.cancelFunction,
            desc.cancelUserData,
            false,
            desc.priority,
            desc.safetyPolicy,
            desc.debugName);
    }

    JobHandle JobQueue::ScheduleJobs(
        std::vector<JobScheduleDesc> jobs,
        const JobHandle dependency,
        const JobFunction completeFunction,
        void* completeUserData,
        const JobFunction cancelFunction,
        void* cancelUserData,
        const bool runCancelOnFailureAfterStart,
        const JobPriority priority,
        const JobSafetyPolicy safetyPolicy,
        const char* debugName,
        const JobFunction terminalCleanupFunction,
        void* terminalCleanupUserData)
    {
        if (jobs.empty() && completeFunction == nullptr)
        {
            RecordJobViolation(
                JobViolationKind::NullCallback,
                0u,
                "Job scheduling received no callbacks.");
            return {};
        }

        if (std::any_of(
                jobs.begin(),
                jobs.end(),
                [](const JobScheduleDesc& job)
                {
                    return job.function == nullptr;
                }))
        {
            RecordJobViolation(
                JobViolationKind::NullCallback,
                0u,
                "Job scheduling received a null callback.");
            return {};
        }

        const bool hasDependency = dependency.id != 0u || dependency.generation != 0u;
        const bool dependencyKnown = !hasDependency || IsKnownJobHandle(dependency);
        if (!dependencyKnown)
        {
            RecordJobViolation(
                JobViolationKind::InvalidHandle,
                dependency.id,
                "Job scheduling received an unknown dependency handle.");
            return {};
        }

        const bool externalDependency = IsBackgroundJobHandle(dependency);
        bool retainedExternalDependency = false;
        const auto externalDependencyStatus = externalDependency
            ? RetainJobCompletionStatus(dependency, retainedExternalDependency)
            : JobCompletionStatus::Unknown;
        if (externalDependency && externalDependencyStatus == JobCompletionStatus::Unknown)
        {
            RecordJobViolation(
                JobViolationKind::InvalidHandle,
                dependency.id,
                "Job scheduling received an external dependency that could not be retained.");
            return {};
        }

        JobHandle handle;
        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        std::vector<GroupPtr> groupsToRetire;
        bool notifyWorkAvailable = false;
        bool notifyCrossQueueDependency = false;
        {
            std::lock_guard lock(m_mutex);
            if (!m_acceptingWork || m_shutdownRequested || !CanAcceptJobsLocked(jobs.size()))
            {
                if (retainedExternalDependency)
                    ReleaseJobCompletionStatus(dependency);
                RecordJobViolation(
                    m_acceptingWork && !m_shutdownRequested ? JobViolationKind::QueueCapacityExceeded : JobViolationKind::ShutdownSchedulingRejected,
                    0u,
                    "Job scheduling was rejected: the scheduler is stopping or its accepted callback capacity is exhausted.");
                return {};
            }

            auto initialDependencyStatus = externalDependency
                ? externalDependencyStatus
                : GetDependencyStatusLocked(dependency);

            auto group = std::make_shared<JobGroup>();
            group->id = m_nextGroupId++;
            group->generation = m_queueGeneration;
            group->priority = priority;
            group->safetyPolicy = safetyPolicy;
            group->debugName = debugName != nullptr ? debugName : "";
            group->dependency = dependency;
            group->jobSafetyPolicies.reserve(jobs.size());
            for (const auto& job : jobs)
                group->jobSafetyPolicies.push_back(job.safetyPolicy);
            group->jobs.assign(jobs.begin(), jobs.end());
            OwnJobDebugNames(group);
            group->completeFunction = completeFunction;
            group->completeUserData = completeUserData;
            group->cancelFunction = cancelFunction;
            group->cancelUserData = cancelUserData;
            group->terminalCleanupFunction = terminalCleanupFunction;
            group->terminalCleanupUserData = terminalCleanupUserData;
            group->runCancelOnFailureAfterStart = runCancelOnFailureAfterStart;

            handle = {group->id, group->generation};
            group->hasExternalDependency = IsBackgroundJobHandle(group->dependency) ||
                std::any_of(group->dependencies.begin(), group->dependencies.end(),
                    [](const JobHandle handle) { return IsBackgroundJobHandle(handle); });
            if (group->hasExternalDependency)
                ++m_externalDependencyGroupCount;
            m_groups.emplace(group->id, group);
            m_pendingJobCount += std::max(size_t{1u}, group->jobs.size());
            RecordJobDiagnostic(
                group->id,
                group->generation,
                JobLifecycleState::Created,
                group->debugName.c_str(),
                nullptr,
                dependency.id == 0u ? 0u : 1u);

            if (initialDependencyStatus == JobCompletionStatus::Succeeded)
            {
                notifyWorkAvailable = EnqueueReadyGroupLocked(
                    group,
                    cleanupActions,
                    groupsToRetire,
                    notifyCrossQueueDependency);
            }
            else if (initialDependencyStatus == JobCompletionStatus::Cancelled ||
                initialDependencyStatus == JobCompletionStatus::Failed)
            {
                cleanupActions.push_back(CancelGroupLocked(group, cleanupActions));
                AppendGroupTerminalCleanup(group, cleanupActions);
                QueueGroupForRetirementLocked(group, groupsToRetire);
            }
            else
            {
                group->state = GroupState::WaitingForDependencies;
                RecordJobDiagnostic(
                    group->id,
                    group->generation,
                    JobLifecycleState::WaitingForDependencies,
                    group->debugName.c_str(),
                    nullptr,
                    dependency.id == 0u ? 0u : 1u);
                if (auto dependencyGroup = FindGroupLocked(dependency))
                    dependencyGroup->dependents.push_back(group->id);
            }
        }

        if (notifyWorkAvailable)
            m_workAvailable.notify_one();
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
        for (const auto& [cleanupFunction, cleanupUserData] : cleanupActions)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                handle.id,
                "Foreground job cleanup callback threw an exception.");
        }
        RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
        return handle;
    }

    JobHandle JobQueue::ScheduleJobsMultiDepends(
        std::vector<JobScheduleDesc> jobs,
        std::vector<JobHandle> dependencies,
        const JobFunction completeFunction,
        void* completeUserData,
        const JobFunction cancelFunction,
        void* cancelUserData,
        const bool runCancelOnFailureAfterStart,
        const JobPriority priority,
        const JobSafetyPolicy safetyPolicy,
        const char* debugName,
        const JobFunction terminalCleanupFunction,
        void* terminalCleanupUserData)
    {
        if (std::any_of(
                jobs.begin(),
                jobs.end(),
                [](const JobScheduleDesc& job)
                {
                    return job.function == nullptr;
                }))
        {
            RecordJobViolation(
                JobViolationKind::NullCallback,
                0u,
                "Multi-dependency job scheduling received a null callback.");
            return {};
        }

        for (const JobHandle dependency : dependencies)
        {
            if (!IsKnownJobHandle(dependency))
            {
                RecordJobViolation(
                    JobViolationKind::InvalidHandle,
                    dependency.id,
                    "Multi-dependency job scheduling received an unknown dependency handle.");
                return {};
            }
        }

        std::vector<std::pair<JobHandle, JobCompletionStatus>> resolvedExternalDependencies;
        std::vector<JobHandle> retainedExternalDependencies;
        for (const JobHandle dependency : dependencies)
        {
            if (!IsBackgroundJobHandle(dependency))
                continue;

            bool retained = false;
            const auto status = RetainJobCompletionStatus(dependency, retained);
            if (retained)
                retainedExternalDependencies.push_back(dependency);
            if (status == JobCompletionStatus::Unknown)
            {
                for (const JobHandle retainedDependency : retainedExternalDependencies)
                    ReleaseJobCompletionStatus(retainedDependency);
                RecordJobViolation(
                    JobViolationKind::InvalidHandle,
                    dependency.id,
                    "Multi-dependency job scheduling received an external dependency that could not be retained.");
                return {};
            }
            if (status == JobCompletionStatus::Succeeded ||
                status == JobCompletionStatus::Cancelled ||
                status == JobCompletionStatus::Failed)
                resolvedExternalDependencies.emplace_back(dependency, status);
        }

        JobHandle handle;
        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        std::vector<GroupPtr> groupsToRetire;
        bool notifyWorkAvailable = false;
        bool notifyCrossQueueDependency = false;
        {
            std::lock_guard lock(m_mutex);
            if (!m_acceptingWork || m_shutdownRequested || !CanAcceptJobsLocked(jobs.size()))
            {
                for (const JobHandle dependency : retainedExternalDependencies)
                    ReleaseJobCompletionStatus(dependency);
                RecordJobViolation(
                    m_acceptingWork && !m_shutdownRequested ? JobViolationKind::QueueCapacityExceeded : JobViolationKind::ShutdownSchedulingRejected,
                    0u,
                    "Multi-dependency scheduling was rejected: the scheduler is stopping or its accepted callback capacity is exhausted.");
                return {};
            }

            auto group = std::make_shared<JobGroup>();
            group->id = m_nextGroupId++;
            group->generation = m_queueGeneration;
            group->priority = priority;
            group->safetyPolicy = safetyPolicy;
            group->debugName = debugName != nullptr ? debugName : "";
            group->dependency = dependencies.empty() ? JobHandle{} : dependencies.front();
            group->dependencies.assign(dependencies.begin(), dependencies.end());
            group->jobSafetyPolicies.reserve(jobs.size());
            for (const auto& job : jobs)
                group->jobSafetyPolicies.push_back(job.safetyPolicy);
            group->jobs.assign(jobs.begin(), jobs.end());
            OwnJobDebugNames(group);
            group->completeFunction = completeFunction;
            group->completeUserData = completeUserData;
            group->cancelFunction = cancelFunction;
            group->cancelUserData = cancelUserData;
            group->terminalCleanupFunction = terminalCleanupFunction;
            group->terminalCleanupUserData = terminalCleanupUserData;
            group->runCancelOnFailureAfterStart = runCancelOnFailureAfterStart;

            handle = {group->id, group->generation};
            group->hasExternalDependency = IsBackgroundJobHandle(group->dependency) ||
                std::any_of(group->dependencies.begin(), group->dependencies.end(),
                    [](const JobHandle handle) { return IsBackgroundJobHandle(handle); });
            if (group->hasExternalDependency)
                ++m_externalDependencyGroupCount;
            m_groups.emplace(group->id, group);
            m_pendingJobCount += std::max(size_t{1u}, group->jobs.size());
            RecordJobDiagnostic(
                group->id,
                group->generation,
                JobLifecycleState::Created,
                group->debugName.c_str(),
                nullptr,
                group->dependencies.size());

            const auto dependencyStatus = GetGroupDependenciesStatusLocked(group, resolvedExternalDependencies);
            if (dependencyStatus == JobCompletionStatus::Succeeded)
            {
                (void)EnqueueReadyGroupLocked(
                    group,
                    cleanupActions,
                    groupsToRetire,
                    notifyCrossQueueDependency);
                notifyWorkAvailable = true;
            }
            else if (dependencyStatus == JobCompletionStatus::Cancelled ||
                dependencyStatus == JobCompletionStatus::Failed)
            {
                cleanupActions.push_back(CancelGroupLocked(group, cleanupActions));
                AppendGroupTerminalCleanup(group, cleanupActions);
                QueueGroupForRetirementLocked(group, groupsToRetire);
            }
            else
            {
                group->state = GroupState::WaitingForDependencies;
                RecordJobDiagnostic(
                    group->id,
                    group->generation,
                    JobLifecycleState::WaitingForDependencies,
                    group->debugName.c_str(),
                    nullptr,
                    group->dependencies.size());
                RegisterLocalDependentsLocked(group);
            }
        }

        if (notifyWorkAvailable)
            m_workAvailable.notify_one();
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
        for (const auto& [cleanupFunction, cleanupUserData] : cleanupActions)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                handle.id,
                "Foreground job cleanup callback threw an exception.");
        }
        RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
        return handle;
    }

    JobHandle JobQueue::CreatePendingJob(const JobScheduleDesc& desc)
    {
        return CreatePendingJobs(
            std::vector<JobScheduleDesc>{desc},
            desc.dependency,
            nullptr,
            nullptr,
            desc.cancelFunction,
            desc.cancelUserData,
            false,
            desc.priority,
            desc.safetyPolicy,
            desc.debugName);
    }

    JobHandle JobQueue::CreatePendingJobs(
        std::vector<JobScheduleDesc> jobs,
        const JobHandle dependency,
        const JobFunction completeFunction,
        void* completeUserData,
        const JobFunction cancelFunction,
        void* cancelUserData,
        const bool runCancelOnFailureAfterStart,
        const JobPriority priority,
        const JobSafetyPolicy safetyPolicy,
        const char* debugName,
        const JobFunction terminalCleanupFunction,
        void* terminalCleanupUserData)
    {
        if (std::any_of(
                jobs.begin(),
                jobs.end(),
                [](const JobScheduleDesc& job)
                {
                    return job.function == nullptr;
                }))
        {
            RecordJobViolation(
                JobViolationKind::NullCallback,
                0u,
                "Pending job scheduling received a null callback.");
            return {};
        }

        if (jobs.empty() && completeFunction == nullptr)
        {
            RecordJobViolation(
                JobViolationKind::NullCallback,
                0u,
                "Pending job scheduling received no callbacks.");
            return {};
        }

        const bool hasDependency = dependency.id != 0u || dependency.generation != 0u;
        const bool dependencyKnown = !hasDependency || IsKnownJobHandle(dependency);
        if (!dependencyKnown)
        {
            RecordJobViolation(
                JobViolationKind::InvalidHandle,
                dependency.id,
                "Pending job scheduling received an unknown dependency handle.");
            return {};
        }

        const bool externalDependency = IsBackgroundJobHandle(dependency);
        bool retainedExternalDependency = false;
        const auto externalDependencyStatus = externalDependency
            ? RetainJobCompletionStatus(dependency, retainedExternalDependency)
            : JobCompletionStatus::Unknown;
        if (externalDependency && externalDependencyStatus == JobCompletionStatus::Unknown)
        {
            RecordJobViolation(
                JobViolationKind::InvalidHandle,
                dependency.id,
                "Pending job scheduling received an external dependency that could not be retained.");
            return {};
        }

        std::lock_guard lock(m_mutex);
        if (!m_acceptingWork || m_shutdownRequested || !CanAcceptJobsLocked(jobs.size()))
        {
            if (retainedExternalDependency)
                ReleaseJobCompletionStatus(dependency);
            RecordJobViolation(
                m_acceptingWork && !m_shutdownRequested ? JobViolationKind::QueueCapacityExceeded : JobViolationKind::ShutdownSchedulingRejected,
                0u,
                "Pending job scheduling was rejected: the scheduler is stopping or its accepted callback capacity is exhausted.");
            return {};
        }

        auto group = std::make_shared<JobGroup>();
        group->id = m_nextGroupId++;
        group->generation = m_queueGeneration;
        group->priority = priority;
        group->safetyPolicy = safetyPolicy;
        group->debugName = debugName != nullptr ? debugName : "";
        group->dependency = dependency;
        group->jobSafetyPolicies.reserve(jobs.size());
        for (const auto& job : jobs)
            group->jobSafetyPolicies.push_back(job.safetyPolicy);
        group->jobs.assign(jobs.begin(), jobs.end());
        OwnJobDebugNames(group);
        group->completeFunction = completeFunction;
        group->completeUserData = completeUserData;
        group->cancelFunction = cancelFunction;
        group->cancelUserData = cancelUserData;
        group->terminalCleanupFunction = terminalCleanupFunction;
        group->terminalCleanupUserData = terminalCleanupUserData;
        group->runCancelOnFailureAfterStart = runCancelOnFailureAfterStart;
        group->state = GroupState::PendingKick;

        const JobHandle handle{group->id, group->generation};
        group->hasExternalDependency = IsBackgroundJobHandle(group->dependency) ||
            std::any_of(group->dependencies.begin(), group->dependencies.end(),
                [](const JobHandle handle) { return IsBackgroundJobHandle(handle); });
        if (group->hasExternalDependency)
            ++m_externalDependencyGroupCount;
        m_groups.emplace(group->id, group);
        m_pendingJobCount += std::max(size_t{1u}, group->jobs.size());
        RecordJobDiagnostic(
            group->id,
            group->generation,
            JobLifecycleState::Created,
            group->debugName.c_str(),
            nullptr,
            dependency.id == 0u ? 0u : 1u);
        return handle;
    }

    void JobQueue::KickPending(const JobHandle handle)
    {
        JobHandle dependency;
        {
            std::lock_guard lock(m_mutex);
            auto group = FindGroupLocked(handle);
            if (group == nullptr || group->state != GroupState::PendingKick)
                return;
            dependency = group->dependency;
        }

        const bool externalDependency = IsBackgroundJobHandle(dependency);
        const auto externalDependencyStatus = externalDependency
            ? GetJobCompletionStatus(dependency)
            : JobCompletionStatus::Unknown;

        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        std::vector<GroupPtr> groupsToRetire;
        bool notifyWorkAvailable = false;
        bool notifyCrossQueueDependency = false;
        {
            std::lock_guard lock(m_mutex);
            auto group = FindGroupLocked(handle);
            if (group == nullptr || group->state != GroupState::PendingKick)
            {
                return;
            }

            KickPendingGroupLocked(
                group,
                externalDependency,
                externalDependencyStatus,
                cleanupActions,
                groupsToRetire,
                notifyCrossQueueDependency);
            notifyWorkAvailable = true;
        }

        for (const auto& [cleanupFunction, cleanupUserData] : cleanupActions)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                handle.id,
                "Foreground job cleanup callback threw an exception.");
        }
        if (notifyWorkAvailable)
            m_workAvailable.notify_one();
        RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
    }

    void JobQueue::KickAllPending()
    {
        while (true)
        {
            std::vector<JobHandle> pendingHandles;
            {
                std::lock_guard lock(m_mutex);
                for (const auto& [id, group] : m_groups)
                {
                    if (group != nullptr && group->state == GroupState::PendingKick)
                        pendingHandles.push_back({group->id, group->generation});
                }
            }

            if (pendingHandles.empty())
                break;

            for (const auto handle : pendingHandles)
                KickPending(handle);
        }
    }

    void JobQueue::StopAcceptingWork()
    {
        std::lock_guard lock(m_mutex);
        m_acceptingWork = false;
    }

    void JobQueue::NotifyExternalDependencyChanged()
    {
        {
            std::lock_guard lock(m_mutex);
            NotifyExternalDependencyChangedLocked();
        }
        m_workAvailable.notify_all();
    }

    void JobQueue::NotifyExternalDependencyChangedLocked()
    {
        m_externalDependencyChanged = true;
    }

    void JobQueue::KickPendingGroupLocked(
        const GroupPtr& group,
        const bool externalDependency,
        const JobCompletionStatus externalDependencyStatus,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions,
        std::vector<GroupPtr>& groupsToRetire,
        bool& notifyCrossQueueDependency)
    {
        if (group == nullptr || group->state != GroupState::PendingKick)
            return;

        const auto dependencyStatus = externalDependency
            ? externalDependencyStatus
            : GetDependencyStatusLocked(group->dependency);
        if (dependencyStatus == JobCompletionStatus::Succeeded)
        {
            EnqueueReadyGroupLocked(group, cleanupActions, groupsToRetire, notifyCrossQueueDependency);
        }
        else if (dependencyStatus == JobCompletionStatus::Cancelled ||
            dependencyStatus == JobCompletionStatus::Failed)
        {
            cleanupActions.push_back(CancelGroupLocked(group, cleanupActions));
            AppendGroupTerminalCleanup(group, cleanupActions);
            QueueGroupForRetirementLocked(group, groupsToRetire);
        }
        else
        {
            group->state = GroupState::WaitingForDependencies;
            RecordJobDiagnostic(
                group->id,
                group->generation,
                JobLifecycleState::WaitingForDependencies,
                group->debugName.c_str(),
                nullptr,
                group->dependency.id == 0u ? 0u : 1u);
            if (auto dependencyGroup = FindGroupLocked(group->dependency))
                dependencyGroup->dependents.push_back(group->id);
        }

        return;
    }

    bool JobQueue::ExecuteOneJob()
    {
        WakeExternalDependencyReadyGroups();

        std::optional<JobExecution> execution = PopReadyJob();

        if (!execution.has_value())
            return false;

        for (const auto& [cleanupFunction, cleanupUserData] : execution->cleanupActions)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                execution->group != nullptr ? execution->group->id : 0u,
                "Foreground job cleanup callback threw an exception.");
        }
        ExecuteJob(execution.value());
        return true;
    }

    bool JobQueue::ExecuteOneJobForWait(
        const JobHandle waitedHandle,
        const std::vector<JobHandle>& waitEligibleHandles,
        const bool allowNoSyncWaitOpportunisticWork)
    {
        if (allowNoSyncWaitOpportunisticWork)
            WakeExternalDependencyReadyGroupsForWait(waitedHandle);

        std::vector<JobHandle> collectedWaitEligibleHandles;
        const std::vector<JobHandle>* effectiveWaitEligibleHandles = &waitEligibleHandles;
        if (waitEligibleHandles.empty())
        {
            collectedWaitEligibleHandles = CollectWaitEligibleForegroundHandles(waitedHandle);
            effectiveWaitEligibleHandles = &collectedWaitEligibleHandles;
        }

        std::optional<JobExecution> execution;
        {
            std::lock_guard lock(m_mutex);
            execution = PopReadyJobForWaitLocked(
                waitedHandle,
                *effectiveWaitEligibleHandles,
                allowNoSyncWaitOpportunisticWork);
        }

        if (!execution.has_value())
            return false;

        for (const auto& [cleanupFunction, cleanupUserData] : execution->cleanupActions)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                execution->group != nullptr ? execution->group->id : 0u,
                "Foreground job cleanup callback threw an exception.");
        }
        ExecuteJob(execution.value());
        return true;
    }

    void JobQueue::Complete(const JobHandle handle)
    {
        while (!IsCompleted(handle))
        {
            if (DoesJobDependencyChainContainCurrentWorker(handle))
            {
                RecordJobViolation(
                    JobViolationKind::SyncWaitDisallowed,
                    handle.id,
                    "A job callback cannot synchronously wait for a dependency chain that includes the currently executing job.");
                return;
            }

            const bool currentWorkerIsBackground = IsExecutingBackgroundJobWorkerThread();
            if (currentWorkerIsBackground)
            {
                for (const JobHandle backgroundDependency : CollectWaitEligibleExternalHandles(handle))
                {
                    if (IsBackgroundJobHandle(backgroundDependency) &&
                        !IsBackgroundJobCompleted(backgroundDependency))
                    {
                        RecordJobViolation(
                            JobViolationKind::SyncWaitDisallowed,
                            handle.id,
                            "A background job callback cannot synchronously wait for a foreground dependency chain that contains a pending background job.");
                        return;
                    }
                }
            }

            for (const JobHandle dependency : CollectGroupDependencies(handle))
            {
                if (IsCurrentJobWorkerHandle(dependency))
                {
                    RecordJobViolation(
                        JobViolationKind::SyncWaitDisallowed,
                        handle.id,
                        "A job callback cannot synchronously wait for a job that depends on the currently executing job.");
                    return;
                }
                NLS::Base::CompleteNoClear(dependency);
            }

            WakeExternalDependencyReadyGroupsForWait(handle);
            const auto waitEligibleHandles = CollectWaitEligibleForegroundHandles(handle);
            {
                std::vector<std::pair<JobFunction, void*>> cleanupActions;
                std::vector<GroupPtr> groupsToRetire;
                bool notifyCrossQueueDependency = false;
                bool resolvedWaitingGroup = false;
                bool shouldKickPending = false;
                {
                    std::lock_guard lock(m_mutex);
                    auto group = FindGroupLocked(handle);
                    if (group != nullptr && group->state == GroupState::PendingKick)
                        shouldKickPending = true;
                    else if (group != nullptr && group->state == GroupState::WaitingForDependencies)
                        resolvedWaitingGroup = TryResolveWaitingGroupLocked(
                            group,
                            cleanupActions,
                            groupsToRetire,
                            notifyCrossQueueDependency);
                }

                for (const auto& [cleanupFunction, cleanupUserData] : cleanupActions)
                {
                    RunUserCallback(
                        cleanupFunction,
                        cleanupUserData,
                        handle.id,
                        "Foreground job cleanup callback threw an exception.");
                }
                if (shouldKickPending)
                    KickPending(handle);
                if (resolvedWaitingGroup)
                    m_workAvailable.notify_all();
                RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
                NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
            }
            if (!ExecuteOneJobForWait(handle, waitEligibleHandles))
            {
                std::unique_lock lock(m_mutex);
                m_completionAvailable.wait_for(
                    lock,
                    std::chrono::milliseconds(1),
                    [this, handle]
                    {
                        return IsCompletedLocked(handle) ||
                            m_shutdownRequested;
                    });
            }
        }
    }

    std::vector<JobHandle> JobQueue::CollectGroupDependencies(const JobHandle handle) const
    {
        std::lock_guard lock(m_mutex);
        auto group = FindGroupLocked(handle);
        if (group == nullptr || group->state != GroupState::WaitingForDependencies)
            return {};

        if (!group->dependencies.empty())
            return std::vector<JobHandle>(group->dependencies.begin(), group->dependencies.end());

        if (group->dependency.id != 0u || group->dependency.generation != 0u)
            return {group->dependency};

        return {};
    }

    std::vector<JobHandle> JobQueue::CollectDirectDependencies(const JobHandle handle) const
    {
        std::lock_guard lock(m_mutex);
        auto group = FindGroupLocked(handle);
        if (group == nullptr ||
            group->state == GroupState::Completed ||
            group->state == GroupState::Cancelled ||
            group->state == GroupState::Failed)
        {
            return {};
        }

        if (!group->dependencies.empty())
            return std::vector<JobHandle>(group->dependencies.begin(), group->dependencies.end());

        if (group->dependency.id != 0u || group->dependency.generation != 0u)
            return {group->dependency};

        return {};
    }

    bool JobQueue::IsCompleted(const JobHandle handle) const
    {
        std::lock_guard lock(m_mutex);
        return IsCompletedLocked(handle);
    }

    JobCompletionStatus JobQueue::GetCompletionStatus(const JobHandle handle) const
    {
        std::lock_guard lock(m_mutex);
        if (handle.id == 0u && handle.generation == 0u)
            return JobCompletionStatus::Succeeded;

        if (IsRetiredHandleLocked(handle))
            return GetRetiredStatusLocked(handle);

        const auto group = FindGroupLocked(handle);
        if (group == nullptr)
            return JobCompletionStatus::Unknown;

        return GetGroupCompletionStatusLocked(group);
    }

    bool JobQueue::IsKnownHandle(const JobHandle handle) const
    {
        std::lock_guard lock(m_mutex);
        return FindGroupLocked(handle) != nullptr || IsRetiredHandleLocked(handle);
    }

    void JobQueue::ClearWithoutSync(const JobHandle handle)
    {
        (void)handle;
    }

    uint32_t JobQueue::GetWorkerCount() const
    {
        std::lock_guard lock(m_mutex);
        return static_cast<uint32_t>(m_workers.size());
    }

    JobQueue::GroupPtr JobQueue::FindGroupLocked(const JobHandle handle) const
    {
        if (handle.id == 0u && handle.generation == 0u)
            return nullptr;

        const auto found = m_groups.find(handle.id);
        if (found == m_groups.end())
            return nullptr;

        const auto& group = found->second;
        if (group == nullptr || group->ownerTracked || group->generation != handle.generation)
            return nullptr;

        return group;
    }

    void JobQueue::AppendGroupTerminalCleanup(
        const GroupPtr& group,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions)
    {
        if (group == nullptr || group->terminalCleanupConsumed)
            return;

        group->terminalCleanupConsumed = true;
        const auto cleanupFunction = group->terminalCleanupFunction;
        const auto cleanupUserData = group->terminalCleanupUserData;
        group->terminalCleanupFunction = nullptr;
        group->terminalCleanupUserData = nullptr;
        if (cleanupFunction != nullptr)
            cleanupActions.emplace_back(cleanupFunction, cleanupUserData);
    }

    void JobQueue::OwnJobDebugNames(const GroupPtr& group)
    {
        if (group == nullptr)
            return;

        group->jobDebugNames.clear();
        group->jobDebugNames.reserve(group->jobs.size());
        for (const auto& job : group->jobs)
            group->jobDebugNames.emplace_back(job.debugName != nullptr ? job.debugName : "");

        for (size_t index = 0u; index < group->jobs.size(); ++index)
        {
            group->jobs[index].debugName = group->jobDebugNames[index].empty()
                ? nullptr
                : group->jobDebugNames[index].c_str();
        }
    }

    void JobQueue::AppendUnstartedJobCancelCallbacks(
        const GroupPtr& group,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions)
    {
        if (group == nullptr)
            return;

        for (size_t jobIndex = group->nextJobIndex; jobIndex < group->jobs.size(); ++jobIndex)
        {
            auto& job = group->jobs[jobIndex];
            const auto cancelFunction = job.cancelFunction;
            const auto cancelUserData = job.cancelUserData;
            job.cancelFunction = nullptr;
            job.cancelUserData = nullptr;
            if (cancelFunction != nullptr)
                cleanupActions.emplace_back(cancelFunction, cancelUserData);
        }
    }

    bool JobQueue::IsCompletedLocked(const JobHandle handle) const
    {
        if (handle.id == 0u && handle.generation == 0u)
            return true;

        if (IsRetiredHandleLocked(handle))
            return true;

        const auto group = FindGroupLocked(handle);
        if (group == nullptr)
            return true;

        return IsGroupFinishedLocked(group);
    }

    JobCompletionStatus JobQueue::GetDependencyStatusLocked(const JobHandle dependency) const
    {
        if (dependency.id == 0u && dependency.generation == 0u)
            return JobCompletionStatus::Succeeded;

        if (IsRetiredHandleLocked(dependency))
            return GetRetiredStatusLocked(dependency);

        const auto group = FindGroupLocked(dependency);
        if (group == nullptr)
            return JobCompletionStatus::Unknown;

        return GetGroupCompletionStatusLocked(group);
    }

    bool JobQueue::IsExternalDependencyLocked(const JobHandle dependency) const
    {
        return dependency.id != 0u &&
            FindGroupLocked(dependency) == nullptr &&
            !IsRetiredHandleLocked(dependency);
    }

    bool JobQueue::IsGroupFinishedLocked(const GroupPtr& group) const
    {
        return group != nullptr &&
            ((group->state == GroupState::Completed && !group->completeCallbackRunning) ||
                ((group->state == GroupState::Cancelled || group->state == GroupState::Failed) &&
                    group->runningJobCount == 0u &&
                    !group->completeCallbackRunning &&
                    group->cleanupConsumed &&
                    group->terminalCleanupConsumed));
    }

    bool JobQueue::HasUnfinishedGroupsLocked() const
    {
        return std::any_of(
            m_groups.begin(),
            m_groups.end(),
            [this](const auto& entry)
            {
                return entry.second != nullptr && !entry.second->dispatchCached &&
                    !IsGroupFinishedLocked(entry.second);
            });
    }

    JobCompletionStatus JobQueue::GetGroupCompletionStatusLocked(const GroupPtr& group) const
    {
        if (group == nullptr)
            return JobCompletionStatus::Unknown;

        switch (group->state)
        {
        case GroupState::Completed:
            return !group->completeCallbackRunning
                ? JobCompletionStatus::Succeeded
                : JobCompletionStatus::Pending;
        case GroupState::Cancelled:
            return IsGroupFinishedLocked(group)
                ? JobCompletionStatus::Cancelled
                : JobCompletionStatus::Pending;
        case GroupState::Failed:
            return IsGroupFinishedLocked(group)
                ? JobCompletionStatus::Failed
                : JobCompletionStatus::Pending;
        default:
            return JobCompletionStatus::Pending;
        }
    }

    JobCompletionStatus JobQueue::FindResolvedDependencyStatus(
        const JobHandle dependency,
        const std::vector<std::pair<JobHandle, JobCompletionStatus>>& resolvedExternalDependencies)
    {
        const auto found = std::find_if(
            resolvedExternalDependencies.begin(),
            resolvedExternalDependencies.end(),
            [dependency](const std::pair<JobHandle, JobCompletionStatus>& resolved)
            {
                return resolved.first.id == dependency.id &&
                    resolved.first.generation == dependency.generation;
            });
        return found != resolvedExternalDependencies.end()
            ? found->second
            : JobCompletionStatus::Unknown;
    }

    JobCompletionStatus JobQueue::GetGroupDependenciesStatusLocked(const GroupPtr& group) const
    {
        return GetGroupDependenciesStatusLocked(group, {});
    }

    JobCompletionStatus JobQueue::GetGroupDependenciesStatusLocked(
        const GroupPtr& group,
        const std::vector<std::pair<JobHandle, JobCompletionStatus>>& resolvedExternalDependencies) const
    {
        if (group == nullptr)
            return JobCompletionStatus::Unknown;

        bool hasPendingDependency = false;
        auto checkDependency = [this, &hasPendingDependency, &resolvedExternalDependencies](const JobHandle dependency) -> JobCompletionStatus
        {
            auto dependencyStatus = FindResolvedDependencyStatus(dependency, resolvedExternalDependencies);
            if (dependencyStatus == JobCompletionStatus::Unknown)
                dependencyStatus = GetDependencyStatusLocked(dependency);
            if (dependencyStatus == JobCompletionStatus::Unknown &&
                IsExternalDependencyLocked(dependency))
            {
                dependencyStatus = FindResolvedDependencyStatus(dependency, resolvedExternalDependencies);
            }
            if (dependencyStatus == JobCompletionStatus::Cancelled ||
                dependencyStatus == JobCompletionStatus::Failed)
                return dependencyStatus;
            if (dependencyStatus != JobCompletionStatus::Succeeded)
                hasPendingDependency = true;
            return JobCompletionStatus::Pending;
        };

        if (group->dependencies.empty())
        {
            const auto status = checkDependency(group->dependency);
            if (status == JobCompletionStatus::Cancelled ||
                status == JobCompletionStatus::Failed)
                return status;
        }
        else
        {
            for (const JobHandle dependency : group->dependencies)
            {
                const auto status = checkDependency(dependency);
                if (status == JobCompletionStatus::Cancelled ||
                    status == JobCompletionStatus::Failed)
                    return status;
            }
        }

        return hasPendingDependency
            ? JobCompletionStatus::Pending
            : JobCompletionStatus::Succeeded;
    }

    void JobQueue::RegisterLocalDependentsLocked(const GroupPtr& group)
    {
        if (group == nullptr)
            return;

        auto registerDependency = [this, &group](const JobHandle dependency)
        {
            if (IsBackgroundJobHandle(dependency))
                return;

            if (auto dependencyGroup = FindGroupLocked(dependency))
            {
                const bool alreadyRegistered = std::any_of(
                    dependencyGroup->dependents.begin(),
                    dependencyGroup->dependents.end(),
                    [&group](const uint64_t dependentId)
                    {
                        return dependentId == group->id;
                    });
                if (!alreadyRegistered)
                    dependencyGroup->dependents.push_back(group->id);
            }
        };

        if (group->dependencies.empty())
            registerDependency(group->dependency);
        else
            for (const JobHandle dependency : group->dependencies)
                registerDependency(dependency);
    }

    bool JobQueue::IsRetiredHandleLocked(const JobHandle handle) const
    {
        const auto found = m_retiredGenerations.find(handle.id);
        return found != m_retiredGenerations.end() && found->second == handle.generation;
    }

    JobCompletionStatus JobQueue::GetRetiredStatusLocked(const JobHandle handle) const
    {
        const auto found = m_retiredStatuses.find(handle.id);
        if (found == m_retiredStatuses.end())
            return JobCompletionStatus::Unknown;

        return found->second;
    }

    bool JobQueue::RetireGroupLocked(const GroupPtr& group)
    {
        if (group == nullptr)
            return false;

        if (group->ownerTracked)
        {
            // Cancelled queued records are never cached: their old ready token
            // can still be waiting for a consumer to discard it.
            if (m_groups.erase(group->readyKey) != 0u)
                --m_pendingJobCount;
            return false;
        }
        ReleaseExternalDependenciesForGroupLocked(group);
        const JobCompletionStatus status = GetGroupCompletionStatusLocked(group);
        m_retiredGenerations[group->id] = group->generation;
        m_retiredStatuses[group->id] = status;
        const bool notifyCrossQueueDependency =
            RecordJobTerminalStatus({group->id, group->generation}, status);
        NotifyExternalDependencyChangedLocked();
        m_retiredOrder.push_back(group->id);
        if (m_groups.erase(group->id) != 0u)
        {
            m_pendingJobCount -= std::max(size_t{1u}, group->jobs.size());
            if (group->hasExternalDependency)
                --m_externalDependencyGroupCount;
        }
        PruneRetiredHandlesLocked();
        return notifyCrossQueueDependency;
    }

    void JobQueue::QueueGroupForRetirementLocked(
        const GroupPtr& group,
        std::vector<GroupPtr>& groupsToRetire)
    {
        if (group == nullptr)
            return;

        if (group->retirementQueued)
            return;
        group->retirementQueued = true;

        group->completeCallbackRunning = true;
        groupsToRetire.push_back(group);
    }

    void JobQueue::RetireQueuedGroupsAfterCallbacks(
        const std::vector<GroupPtr>& groupsToRetire,
        bool& notifyCrossQueueDependency)
    {
        if (groupsToRetire.empty())
            return;

        bool retiredAnyGroup = false;
        {
            std::lock_guard lock(m_mutex);
            for (const auto& group : groupsToRetire)
            {
                if (group == nullptr)
                    continue;
                const uint64_t key = group->ownerTracked ? group->readyKey : group->id;
                const auto found = m_groups.find(key);
                if (found == m_groups.end() || found->second != group)
                    continue;
                group->completeCallbackRunning = false;
                notifyCrossQueueDependency |= RetireGroupLocked(group);
                retiredAnyGroup = true;
            }
        }

        if (retiredAnyGroup)
        {
            m_completionAvailable.notify_all();
            const size_t readyCount = m_readyCount.load(std::memory_order_acquire);
            if (readyCount > 1u)
                m_workAvailable.notify_all();
            else if (readyCount != 0u)
                m_workAvailable.notify_one();
        }
    }

    void JobQueue::ReleaseExternalDependenciesForGroupLocked(const GroupPtr& group) const
    {
        if (group == nullptr)
            return;

        auto releaseDependency = [](const JobHandle dependency)
        {
            if (IsBackgroundJobHandle(dependency))
                ReleaseJobCompletionStatus(dependency);
        };

        if (group->dependencies.empty())
        {
            releaseDependency(group->dependency);
            return;
        }

        for (const JobHandle dependency : group->dependencies)
            releaseDependency(dependency);
    }

    void JobQueue::PruneRetiredHandlesLocked()
    {
        while (m_retiredOrder.size() > kRetiredHandleHistoryLimit)
        {
            const uint64_t retiredId = m_retiredOrder.front();
            m_retiredOrder.pop_front();
            m_retiredGenerations.erase(retiredId);
            m_retiredStatuses.erase(retiredId);
        }
    }

    std::pair<JobFunction, void*> JobQueue::CancelGroupLocked(
        const GroupPtr& group,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions)
    {
        if (group == nullptr)
            return {};

        group->state = GroupState::Cancelled;
        group->cancellationRequested = true;
        RecordJobDiagnostic(
            group->id,
            group->generation,
            JobLifecycleState::Cancelled,
            group->debugName.c_str(),
            nullptr,
            group->dependency.id == 0u ? 0u : 1u);

        if (group->cleanupConsumed)
            return {};

        group->cleanupConsumed = true;
        const bool hasGroupCancelFunction = group->cancelFunction != nullptr;
        const auto cancelFunction = group->cancelFunction;
        const auto cancelUserData = group->cancelUserData;
        group->cancelFunction = nullptr;
        group->cancelUserData = nullptr;
        if (!hasGroupCancelFunction)
            AppendUnstartedJobCancelCallbacks(group, cleanupActions);
        return {cancelFunction, cancelUserData};
    }

    bool JobQueue::EnqueueReadyGroupLocked(
        const GroupPtr& group,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions,
        std::vector<GroupPtr>& groupsToRetire,
        bool& notifyCrossQueueDependency)
    {
        if (group == nullptr ||
            group->state == GroupState::Completed ||
            group->state == GroupState::Cancelled ||
            group->state == GroupState::Failed)
        {
            return false;
        }

        if (group->jobs.empty() && group->completeFunction == nullptr)
        {
            CompleteDependencyOnlyGroupLocked(group, cleanupActions, groupsToRetire, notifyCrossQueueDependency);
            return true;
        }

        group->state = GroupState::Queued;
        if (!group->queuedDiagnosticRecorded)
        {
            group->queuedDiagnosticRecorded = true;
            RecordJobDiagnostic(
                group->id,
                group->generation,
                JobLifecycleState::Queued,
                group->debugName.c_str(),
                nullptr,
                group->dependencies.empty() ? (group->dependency.id == 0u ? 0u : 1u) : group->dependencies.size());
        }
        PushReadyGroupLocked(group);
        return true;
    }

    void JobQueue::CompleteDependencyOnlyGroupLocked(
        const GroupPtr& group,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions,
        std::vector<GroupPtr>& groupsToRetire,
        bool& notifyCrossQueueDependency)
    {
        if (group == nullptr)
            return;

        std::vector<GroupPtr> readyDependents;
            group->state = GroupState::Completed;
            RecordJobDiagnostic(
                group->id,
                group->generation,
                JobLifecycleState::Completed,
                group->debugName.c_str(),
                nullptr,
                group->dependencies.empty() ? (group->dependency.id == 0u ? 0u : 1u) : group->dependencies.size());
        WakeDependentsForFinishedGroupLocked(
            group,
            readyDependents,
            cleanupActions,
            groupsToRetire,
            notifyCrossQueueDependency);
        AppendGroupTerminalCleanup(group, cleanupActions);
        QueueGroupForRetirementLocked(group, groupsToRetire);
    }

    void JobQueue::WakeExternalDependencyReadyGroups()
    {
        WakeExternalDependencyReadyGroupsForHandles(nullptr, 0u);
    }

    void JobQueue::WakeExternalDependencyReadyGroupsForWait(const JobHandle waitedHandle)
    {
        std::vector<JobHandle> foregroundHandles;
        std::vector<JobHandle> ignoredExternalHandles;
        CollectWaitEligibleHandles(waitedHandle, foregroundHandles, ignoredExternalHandles);
        WakeExternalDependencyReadyGroupsForHandles(&foregroundHandles, waitedHandle.id);
    }

    void JobQueue::WakeExternalDependencyReadyGroupsForHandles(
        const std::vector<JobHandle>* foregroundHandles,
        const uint64_t cleanupDiagnosticGroupId)
    {
        const bool targetedWait = foregroundHandles != nullptr;
        if (targetedWait && foregroundHandles->empty())
            return;
        if (!targetedWait)
        {
            std::lock_guard lock(m_mutex);
            if (m_externalDependencyGroupCount == 0u)
                return;
        }

        std::vector<JobHandle> dependenciesToCheck;
        {
            std::lock_guard lock(m_mutex);
            if (targetedWait)
            {
                for (const JobHandle foregroundHandle : *foregroundHandles)
                {
                    auto group = FindGroupLocked(foregroundHandle);
                    if (group != nullptr && group->state == GroupState::WaitingForDependencies)
                        CollectExternalDependenciesForGroupLocked(group, dependenciesToCheck);
                }
            }
            else
            {
                for (const auto& [id, group] : m_groups)
                {
                    (void)id;
                    if (group == nullptr ||
                        group->state != GroupState::WaitingForDependencies)
                    {
                        continue;
                    }

                    if (group->dependencies.empty() &&
                        group->dependency.id != 0u &&
                        group->dependency.generation != 0u &&
                        group->dependency.id == group->id &&
                        group->dependency.generation == group->generation)
                    {
                        continue;
                    }

                    CollectExternalDependenciesForGroupLocked(group, dependenciesToCheck);
                }
            }
        }

        if (dependenciesToCheck.empty())
            return;

        std::vector<std::pair<JobHandle, JobCompletionStatus>> resolvedDependencies;
        resolvedDependencies.reserve(dependenciesToCheck.size());
        for (const JobHandle dependency : dependenciesToCheck)
        {
            const auto status = GetJobCompletionStatus(dependency);
            if (status == JobCompletionStatus::Succeeded ||
                status == JobCompletionStatus::Cancelled ||
                status == JobCompletionStatus::Failed)
            {
                resolvedDependencies.emplace_back(dependency, status);
            }
        }

        if (resolvedDependencies.empty())
            return;

        bool wokeGroup = false;
        bool notifyCrossQueueDependency = false;
        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        std::vector<GroupPtr> groupsToRetire;
        {
            std::lock_guard lock(m_mutex);
            std::vector<uint64_t> groupsToResolve;
            if (targetedWait)
            {
                groupsToResolve.reserve(foregroundHandles->size());
                for (const JobHandle foregroundHandle : *foregroundHandles)
                {
                    auto group = FindGroupLocked(foregroundHandle);
                    if (group != nullptr && group->state == GroupState::WaitingForDependencies)
                        groupsToResolve.push_back(group->id);
                }
            }
            else
            {
                for (const auto& [id, group] : m_groups)
                {
                    if (group == nullptr || group->state != GroupState::WaitingForDependencies)
                        continue;

                    std::vector<JobHandle> externalDependencies;
                    CollectExternalDependenciesForGroupLocked(group, externalDependencies);
                    if (externalDependencies.empty())
                        continue;

                    groupsToResolve.push_back(id);
                }
            }

            for (const uint64_t groupId : groupsToResolve)
            {
                const auto found = m_groups.find(groupId);
                if (found == m_groups.end() || found->second == nullptr)
                    continue;

                auto group = found->second;
                if (group->state != GroupState::WaitingForDependencies)
                    continue;

                const auto dependencyStatus = GetGroupDependenciesStatusLocked(group, resolvedDependencies);
                if (dependencyStatus == JobCompletionStatus::Pending)
                    continue;

                if (dependencyStatus == JobCompletionStatus::Succeeded)
                {
                    EnqueueReadyGroupLocked(
                        group,
                        cleanupActions,
                        groupsToRetire,
                        notifyCrossQueueDependency);
                    wokeGroup = true;
                    continue;
                }

                group->state = GroupState::Cancelled;
                RecordJobDiagnostic(
                    group->id,
                    group->generation,
                    JobLifecycleState::Cancelled,
                    group->debugName.c_str(),
                    nullptr,
                    group->dependencies.empty() ? (group->dependency.id == 0u ? 0u : 1u) : group->dependencies.size());
                if (!group->cleanupConsumed)
                {
                    group->cleanupConsumed = true;
                    const bool hasGroupCancelFunction = group->cancelFunction != nullptr;
                    const auto cancelFunction = group->cancelFunction;
                    const auto cancelUserData = group->cancelUserData;
                    group->cancelFunction = nullptr;
                    group->cancelUserData = nullptr;
                    if (cancelFunction != nullptr)
                        cleanupActions.emplace_back(cancelFunction, cancelUserData);
                    if (!hasGroupCancelFunction)
                        AppendUnstartedJobCancelCallbacks(group, cleanupActions);
                }
                std::vector<GroupPtr> readyDependents;
                WakeDependentsForFinishedGroupLocked(
                    group,
                    readyDependents,
                    cleanupActions,
                    groupsToRetire,
                    notifyCrossQueueDependency);
                AppendGroupTerminalCleanup(group, cleanupActions);
                QueueGroupForRetirementLocked(group, groupsToRetire);
                wokeGroup = true;
            }
        }

        for (const auto& [cleanupFunction, cleanupUserData] : cleanupActions)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                cleanupDiagnosticGroupId,
                "Foreground job cleanup callback threw an exception.");
        }
        RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);

        if (wokeGroup)
            m_workAvailable.notify_all();
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
    }

    void JobQueue::CollectExternalDependenciesForGroupLocked(
        const GroupPtr& group,
        std::vector<JobHandle>& dependencies) const
    {
        if (group == nullptr)
            return;

        auto addExternalDependency = [this, &dependencies](const JobHandle dependency)
        {
            if (dependency.id == 0u || !IsExternalDependencyLocked(dependency))
                return;

            const bool alreadyQueued = std::any_of(
                dependencies.begin(),
                dependencies.end(),
                [dependency](const JobHandle existing)
                {
                    return existing.id == dependency.id &&
                        existing.generation == dependency.generation;
                });
            if (!alreadyQueued)
                dependencies.push_back(dependency);
        };

        if (group->dependencies.empty())
        {
            addExternalDependency(group->dependency);
            return;
        }

        for (const JobHandle dependency : group->dependencies)
            addExternalDependency(dependency);
    }

    bool JobQueue::TryResolveWaitingGroupLocked(
        const GroupPtr& group,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions,
        std::vector<GroupPtr>& groupsToRetire,
        bool& notifyCrossQueueDependency)
    {
        return TryResolveWaitingGroupLocked(group, {}, cleanupActions, groupsToRetire, notifyCrossQueueDependency);
    }

    bool JobQueue::TryResolveWaitingGroupLocked(
        const GroupPtr& group,
        const std::vector<std::pair<JobHandle, JobCompletionStatus>>& resolvedExternalDependencies,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions,
        std::vector<GroupPtr>& groupsToRetire,
        bool& notifyCrossQueueDependency)
    {
        if (group == nullptr || group->state != GroupState::WaitingForDependencies)
            return false;

        const auto dependencyStatus = GetGroupDependenciesStatusLocked(group, resolvedExternalDependencies);
        if (dependencyStatus == JobCompletionStatus::Pending)
            return false;

        if (dependencyStatus == JobCompletionStatus::Succeeded)
        {
            return EnqueueReadyGroupLocked(group, cleanupActions, groupsToRetire, notifyCrossQueueDependency);
        }

        group->state = GroupState::Cancelled;
        RecordJobDiagnostic(
            group->id,
            group->generation,
            JobLifecycleState::Cancelled,
            group->debugName.c_str(),
            nullptr,
            group->dependencies.empty() ? (group->dependency.id == 0u ? 0u : 1u) : group->dependencies.size());
        if (!group->cleanupConsumed)
        {
            group->cleanupConsumed = true;
            const bool hasGroupCancelFunction = group->cancelFunction != nullptr;
            const auto cancelFunction = group->cancelFunction;
            const auto cancelUserData = group->cancelUserData;
            group->cancelFunction = nullptr;
            group->cancelUserData = nullptr;
            if (cancelFunction != nullptr)
                cleanupActions.emplace_back(cancelFunction, cancelUserData);
            if (!hasGroupCancelFunction)
                AppendUnstartedJobCancelCallbacks(group, cleanupActions);
        }
        std::vector<GroupPtr> readyDependents;
        WakeDependentsForFinishedGroupLocked(
            group,
            readyDependents,
            cleanupActions,
            groupsToRetire,
            notifyCrossQueueDependency);
        AppendGroupTerminalCleanup(group, cleanupActions);
        QueueGroupForRetirementLocked(group, groupsToRetire);
        return true;
    }

    bool JobQueue::HasExternalDependencyWaiterLocked() const
    {
        if (m_externalDependencyGroupCount == 0u)
            return false;
        return std::any_of(
            m_groups.begin(),
            m_groups.end(),
            [this](const auto& entry)
            {
                const auto& group = entry.second;
                return group != nullptr &&
                    group->state == GroupState::WaitingForDependencies &&
                    [&]
                    {
                        std::vector<JobHandle> externalDependencies;
                        CollectExternalDependenciesForGroupLocked(group, externalDependencies);
                        return !externalDependencies.empty();
                    }();
            });
    }

    uint64_t JobQueue::GetAcceptedWorkBoundary() const
    {
        std::lock_guard lock(m_mutex);
        return m_nextGroupId - 1u;
    }

    bool JobQueue::IsAcceptedWorkComplete(const uint64_t boundary) const
    {
        std::lock_guard lock(m_mutex);
        return std::none_of(m_groups.begin(), m_groups.end(),
            [boundary](const auto& entry)
            {
                const auto& group = entry.second;
                // Only explicitly cached anonymous records have retired while
                // remaining in this map. Public and cancellation cleanup records
                // keep blocking the boundary until their normal retirement.
                return group != nullptr && !group->dispatchCached && group->id <= boundary;
            });
    }

    bool JobQueue::RequestCancel(const JobHandle handle)
    {
        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        std::vector<GroupPtr> groupsToRetire;
        std::vector<GroupPtr> readyDependents;
        bool notifyCrossQueueDependency = false;
        {
            std::lock_guard lock(m_mutex);
            const auto group = FindGroupLocked(handle);
            if (group == nullptr || IsGroupFinishedLocked(group) ||
                group->state == GroupState::Cancelled || group->state == GroupState::Failed)
                return false;
            group->cancellationRequested = true;
            if (group->nextJobIndex != 0u || group->runningJobCount != 0u || group->completeCallbackRunning)
                return true;
            cleanupActions.push_back(CancelGroupLocked(group, cleanupActions));
            WakeDependentsForFinishedGroupLocked(group, readyDependents, cleanupActions,
                groupsToRetire, notifyCrossQueueDependency);
            AppendGroupTerminalCleanup(group, cleanupActions);
            QueueGroupForRetirementLocked(group, groupsToRetire);
        }
        for (const auto& [function, userData] : cleanupActions)
            RunUserCallback(function, userData, handle.id, "Foreground cancellation cleanup threw an exception.");
        RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
        m_completionAvailable.notify_all();
        return true;
    }

    bool JobQueue::IsCancellationRequested(const JobHandle handle) const
    {
        std::lock_guard lock(m_mutex);
        const auto group = FindGroupLocked(handle);
        return group != nullptr ? group->cancellationRequested :
            GetRetiredStatusLocked(handle) == JobCompletionStatus::Cancelled;
    }

    bool JobQueue::IsWorkerThread() const
    {
        return g_foregroundWorkerQueue == this;
    }

    JobQueue* JobQueue::GetCurrentSingleWorkerQueue() noexcept
    {
        auto* const queue = g_foregroundWorkerQueue;
        // Ready lanes are fixed before workers start and remain until join.
        return queue != nullptr && queue->m_workerQueues.size() == 1u ? queue : nullptr;
    }

    bool JobQueue::CanAcceptJobsLocked(const size_t jobCount) const
    {
        const size_t requested = std::max(size_t{1u}, jobCount);
        return m_nextGroupId < kOwnerTrackedReadyKeyBit && requested <= m_maxPendingJobCount &&
            m_pendingJobCount <= m_maxPendingJobCount - requested;
    }

    void JobQueue::PushReadyGroupLocked(const GroupPtr& group)
    {
        const bool singleWorker = m_workerQueues.size() == 1u;
        auto& readyQueue = IsWorkerThread()
            ? *m_workerQueues[g_foregroundWorkerIndex]
            : m_injectionQueue;
        std::unique_lock lock(readyQueue.mutex, std::defer_lock);
        if (!singleWorker)
            lock.lock();
        const auto rawPriority = static_cast<size_t>(group->priority);
        const auto priority = rawPriority < 3u ? rawPriority : 0u;
        readyQueue.priorities[priority].push_back(group->ownerTracked ? group->readyKey : group->id);
        if (singleWorker)
        {
            // All single-worker consumers also hold m_mutex, including external
            // helpers. Keep atomic publication for the lock-free wake predicates.
            readyQueue.size.store(readyQueue.size.load(std::memory_order_relaxed) + 1u, std::memory_order_release);
            m_readyPriorityCounts[priority].store(
                m_readyPriorityCounts[priority].load(std::memory_order_relaxed) + 1u, std::memory_order_release);
            m_readyCount.store(m_readyCount.load(std::memory_order_relaxed) + 1u, std::memory_order_release);
        }
        else
        {
            readyQueue.size.fetch_add(1u, std::memory_order_release);
            m_readyPriorityCounts[priority].fetch_add(1u, std::memory_order_release);
            m_readyCount.fetch_add(1u, std::memory_order_release);
        }
    }

    uint64_t JobQueue::TakeReadyGroup(const bool singleWorker)
    {
        const bool worker = IsWorkerThread();
        if (g_priorityQueueGeneration != m_queueGeneration)
        {
            g_priorityQueueGeneration = m_queueGeneration;
            g_highPriorityDispatchStreak = 0u;
            g_nonLowPriorityDispatchStreak = 0u;
        }
        auto pop = [this, singleWorker](ReadyQueue& readyQueue, const size_t priority, const bool local) -> uint64_t
        {
            if (readyQueue.size.load(std::memory_order_acquire) == 0u)
                return 0u;
            std::unique_lock lock(readyQueue.mutex, std::defer_lock);
            if (!singleWorker)
                lock.lock();
            auto& queue = readyQueue.priorities[priority];
            if (queue.empty())
                return 0u;
            const uint64_t id = local ? queue.back() : queue.front();
            if (local)
                queue.pop_back();
            else
                queue.pop_front();
            if (singleWorker)
            {
                readyQueue.size.store(readyQueue.size.load(std::memory_order_relaxed) - 1u, std::memory_order_release);
                m_readyPriorityCounts[priority].store(
                    m_readyPriorityCounts[priority].load(std::memory_order_relaxed) - 1u, std::memory_order_release);
                m_readyCount.store(m_readyCount.load(std::memory_order_relaxed) - 1u, std::memory_order_release);
            }
            else
            {
                readyQueue.size.fetch_sub(1u, std::memory_order_acq_rel);
                m_readyPriorityCounts[priority].fetch_sub(1u, std::memory_order_acq_rel);
                m_readyCount.fetch_sub(1u, std::memory_order_acq_rel);
            }
            return id;
        };
        std::array<size_t, 3u> priorities{1u, 0u, 2u};
        if (g_highPriorityDispatchStreak >= kMaxHighPriorityDispatchStreak)
            priorities = {0u, 1u, 2u};
        if (g_nonLowPriorityDispatchStreak >= 32u)
            priorities = {2u, 0u, 1u};
        for (const size_t priority : priorities)
        {
            if (m_readyPriorityCounts[priority].load(std::memory_order_acquire) == 0u)
                continue;
            uint64_t id = 0u;
            if (worker)
            {
                id = pop(*m_workerQueues[g_foregroundWorkerIndex], priority, true);
                if (id != 0u)
                    m_workerLocalExecutionCount.fetch_add(1u, std::memory_order_relaxed);
            }
            if (id == 0u)
            {
                id = pop(m_injectionQueue, priority, false);
                if (id != 0u && worker)
                    m_workerInjectionExecutionCount.fetch_add(1u, std::memory_order_relaxed);
            }
            if (id == 0u)
            {
                const size_t count = m_workerQueues.size();
                for (size_t offset = 0u; offset < count; ++offset)
                {
                    const size_t victim = worker
                        ? (g_foregroundWorkerIndex + offset + 1u) % count
                        : offset;
                    if (worker && victim == g_foregroundWorkerIndex)
                        continue;
                    id = pop(*m_workerQueues[victim], priority, false);
                    if (id != 0u)
                    {
                        if (worker)
                            m_workerStealCount.fetch_add(1u, std::memory_order_relaxed);
                        break;
                    }
                }
            }
            if (id != 0u)
            {
                g_highPriorityDispatchStreak = priority == 1u ? g_highPriorityDispatchStreak + 1u : 0u;
                g_nonLowPriorityDispatchStreak = priority == 2u ? 0u : g_nonLowPriorityDispatchStreak + 1u;
                return id;
            }
        }
        return 0u;
    }

    std::optional<JobQueue::JobExecution> JobQueue::PopReadyJob()
    {
        const bool singleWorker = m_workerQueues.size() == 1u;
        while (true)
        {
            std::unique_lock lock(m_mutex, std::defer_lock);
            // The one-worker pool can still have concurrent external helpers.
            // Serialize all of them with submission and claim under m_mutex.
            if (singleWorker)
                lock.lock();
            const uint64_t id = TakeReadyGroup(singleWorker);
            if (id == 0u)
                return std::nullopt;
            // Multi-worker queue locks are released before metadata is locked;
            // submission takes metadata before its ready lane, never the reverse.
            if (!singleWorker)
                lock.lock();
            const auto found = m_groups.find(id);
            if (found == m_groups.end() || found->second->state != GroupState::Queued)
                continue;
            auto group = found->second;
            group->state = GroupState::Running;
            if (group->nextJobIndex >= group->jobs.size() && group->completeFunction == nullptr)
                continue;

            JobExecution execution;
            if (group->nextJobIndex < group->jobs.size())
            {
                execution.jobIndex = group->nextJobIndex;
                execution.job = group->jobs[group->nextJobIndex++];
                if (group->nextJobIndex < group->jobs.size())
                {
                    std::vector<GroupPtr> unusedGroupsToRetire;
                    bool unusedNotifyCrossQueueDependency = false;
                    EnqueueReadyGroupLocked(
                        group,
                        execution.cleanupActions,
                        unusedGroupsToRetire,
                        unusedNotifyCrossQueueDependency);
                    m_workAvailable.notify_one();
                }
            }
            else
            {
                execution.jobIndex = 0u;
                execution.job.function = group->completeFunction;
                execution.job.userData = group->completeUserData;
                execution.job.debugName = group->debugName.c_str();
                group->completeFunction = nullptr;
                group->completeUserData = nullptr;
                group->cleanupConsumed = true;
            }
            execution.recordRunningDiagnostic = !group->runningDiagnosticRecorded;
            group->runningDiagnosticRecorded = true;
            ++group->runningJobCount;
            execution.group = std::move(group);

            return execution;
        }
    }

    std::optional<JobQueue::JobExecution> JobQueue::PopReadyJobForWaitLocked(
        const JobHandle waitedHandle,
        const std::vector<JobHandle>& waitEligibleHandles,
        const bool allowNoSyncWaitOpportunisticWork)
    {
        const bool singleWorker = m_workerQueues.size() == 1u;
        auto isWaitEligible = [waitedHandle, &waitEligibleHandles](const GroupPtr& group)
        {
            if (group == nullptr)
                return false;

            if (group->id == waitedHandle.id && group->generation == waitedHandle.generation)
                return true;

            return std::any_of(
                waitEligibleHandles.begin(),
                waitEligibleHandles.end(),
                [&group](const JobHandle handle)
                {
                    return group->id == handle.id && group->generation == handle.generation;
                });
        };

        auto extractCandidate = [this, &isWaitEligible, allowNoSyncWaitOpportunisticWork, singleWorker](ReadyQueue& readyQueue, const size_t priority) -> GroupPtr
        {
            auto& queue = readyQueue.priorities[priority];
            for (auto iter = queue.begin(); iter != queue.end(); ++iter)
            {
                const uint64_t groupId = *iter;
                const auto found = m_groups.find(groupId);
                if (found == m_groups.end() || found->second == nullptr)
                    continue;

                auto group = found->second;
                if (group->state != GroupState::Queued)
                    continue;

                const bool canRunWhileWaiting =
                    (allowNoSyncWaitOpportunisticWork &&
                        group->safetyPolicy == JobSafetyPolicy::GuaranteedNoSyncWait) ||
                    isWaitEligible(group);
                if (!canRunWhileWaiting)
                    continue;

                queue.erase(iter);
                if (singleWorker)
                {
                    readyQueue.size.store(readyQueue.size.load(std::memory_order_relaxed) - 1u, std::memory_order_release);
                    m_readyPriorityCounts[priority].store(
                        m_readyPriorityCounts[priority].load(std::memory_order_relaxed) - 1u, std::memory_order_release);
                    m_readyCount.store(m_readyCount.load(std::memory_order_relaxed) - 1u, std::memory_order_release);
                }
                else
                {
                    readyQueue.size.fetch_sub(1u, std::memory_order_acq_rel);
                    m_readyPriorityCounts[priority].fetch_sub(1u, std::memory_order_acq_rel);
                    m_readyCount.fetch_sub(1u, std::memory_order_acq_rel);
                }
                group->state = GroupState::Running;
                return group;
            }

            return nullptr;
        };

        GroupPtr group;
        for (const size_t priority : {size_t{1u}, size_t{0u}, size_t{2u}})
        {
            {
                std::unique_lock readyLock(m_injectionQueue.mutex, std::defer_lock);
                if (!singleWorker)
                    readyLock.lock();
                group = extractCandidate(m_injectionQueue, priority);
            }
            if (group != nullptr)
                break;
            for (auto& workerQueue : m_workerQueues)
            {
                std::unique_lock readyLock(workerQueue->mutex, std::defer_lock);
                if (!singleWorker)
                    readyLock.lock();
                group = extractCandidate(*workerQueue, priority);
                if (group != nullptr)
                    break;
            }
            if (group != nullptr)
                break;
        }
        if (group == nullptr ||
            (group->nextJobIndex >= group->jobs.size() && group->completeFunction == nullptr))
        {
            return std::nullopt;
        }

        if (group->state == GroupState::Cancelled || group->state == GroupState::Failed)
            return std::nullopt;

        JobExecution execution;
        if (group->nextJobIndex < group->jobs.size())
        {
            execution.jobIndex = group->nextJobIndex;
            execution.job = group->jobs[group->nextJobIndex++];
            if (group->nextJobIndex < group->jobs.size())
            {
                std::vector<GroupPtr> unusedGroupsToRetire;
                bool unusedNotifyCrossQueueDependency = false;
                EnqueueReadyGroupLocked(
                    group,
                    execution.cleanupActions,
                    unusedGroupsToRetire,
                    unusedNotifyCrossQueueDependency);
                m_workAvailable.notify_one();
            }
        }
        else
        {
            execution.jobIndex = 0u;
            execution.job.function = group->completeFunction;
            execution.job.userData = group->completeUserData;
            execution.job.debugName = group->debugName.c_str();
            group->completeFunction = nullptr;
            group->completeUserData = nullptr;
            group->cleanupConsumed = true;
        }
        execution.recordRunningDiagnostic = !group->runningDiagnosticRecorded;
        group->runningDiagnosticRecorded = true;
        ++group->runningJobCount;
        execution.group = std::move(group);

        return execution;
    }

    void JobQueue::CollectWaitEligibleHandlesLocked(
        const JobHandle handle,
        std::vector<JobHandle>& foregroundHandles,
        std::vector<JobHandle>& externalHandles) const
    {
        if (handle.id == 0u && handle.generation == 0u)
            return;

        if (IsExternalDependencyLocked(handle))
        {
            if (std::none_of(
                    externalHandles.begin(),
                    externalHandles.end(),
                    [handle](const JobHandle existing)
                    {
                        return existing.id == handle.id && existing.generation == handle.generation;
                    }))
            {
                externalHandles.push_back(handle);
            }
            return;
        }

        auto group = FindGroupLocked(handle);
        std::vector<GroupPtr> pendingGroups;
        pendingGroups.push_back(group);
        while (!pendingGroups.empty())
        {
            group = pendingGroups.back();
            pendingGroups.pop_back();
            if (group == nullptr)
                continue;

            const JobHandle groupHandle{group->id, group->generation};
            if (std::any_of(
                    foregroundHandles.begin(),
                    foregroundHandles.end(),
                    [groupHandle](const JobHandle existing)
                    {
                        return existing.id == groupHandle.id && existing.generation == groupHandle.generation;
                    }))
            {
                continue;
            }

            foregroundHandles.push_back(groupHandle);
            const auto visitDependency = [this, &externalHandles, &pendingGroups](
                const JobHandle dependency)
            {
                if (dependency.id == 0u && dependency.generation == 0u)
                    return;

                if (IsExternalDependencyLocked(dependency))
                {
                    if (std::none_of(
                        externalHandles.begin(),
                        externalHandles.end(),
                        [dependency](const JobHandle existing)
                        {
                            return existing.id == dependency.id && existing.generation == dependency.generation;
                        }))
                    {
                        externalHandles.push_back(dependency);
                    }
                    return;
                }

                if (auto dependencyGroup = FindGroupLocked(dependency))
                    pendingGroups.push_back(dependencyGroup);
            };

            if (group->dependencies.empty())
            {
                visitDependency(group->dependency);
                continue;
            }

            for (const JobHandle dependency : group->dependencies)
                visitDependency(dependency);
        }
    }

    void JobQueue::CollectWaitEligibleHandles(
        const JobHandle waitedHandle,
        std::vector<JobHandle>& foregroundHandles,
        std::vector<JobHandle>& externalHandles) const
    {
        {
            std::lock_guard lock(m_mutex);
            CollectWaitEligibleHandlesLocked(waitedHandle, foregroundHandles, externalHandles);
        }

        for (size_t externalIndex = 0u; externalIndex < externalHandles.size(); ++externalIndex)
        {
            const JobHandle externalHandle = externalHandles[externalIndex];
            struct VisitContext
            {
                const JobQueue* queue = nullptr;
                std::vector<JobHandle>* foregroundHandles = nullptr;
                std::vector<JobHandle>* externalHandles = nullptr;
            };
            VisitContext context{this, &foregroundHandles, &externalHandles};
            VisitForegroundDependenciesForBackgroundJob(
                externalHandle,
                [](const JobHandle dependencyHandle, void* userData)
                {
                    auto* context = static_cast<VisitContext*>(userData);
                    std::vector<JobHandle> nestedExternalHandles;
                    {
                        std::lock_guard lock(context->queue->m_mutex);
                        context->queue->CollectWaitEligibleHandlesLocked(
                            dependencyHandle,
                            *context->foregroundHandles,
                            nestedExternalHandles);
                    }
                    for (const JobHandle nestedExternalHandle : nestedExternalHandles)
                    {
                        if (std::none_of(
                                context->externalHandles->begin(),
                                context->externalHandles->end(),
                                [nestedExternalHandle](const JobHandle existing)
                                {
                                    return existing.id == nestedExternalHandle.id &&
                                        existing.generation == nestedExternalHandle.generation;
                                }))
                        {
                            context->externalHandles->push_back(nestedExternalHandle);
                        }
                    }
                    return true;
                },
                &context);
        }
    }

    std::vector<JobHandle> JobQueue::CollectWaitEligibleForegroundHandles(const JobHandle waitedHandle) const
    {
        std::vector<JobHandle> foregroundHandles;
        std::vector<JobHandle> externalHandles;
        CollectWaitEligibleHandles(waitedHandle, foregroundHandles, externalHandles);

        return foregroundHandles;
    }

    std::vector<JobHandle> JobQueue::CollectWaitEligibleExternalHandles(const JobHandle waitedHandle) const
    {
        std::vector<JobHandle> foregroundHandles;
        std::vector<JobHandle> externalHandles;
        CollectWaitEligibleHandles(waitedHandle, foregroundHandles, externalHandles);

        return externalHandles;
    }

    JobQueue::GroupPtr JobQueue::TakeReusableDispatchLocked()
    {
        for (size_t index = m_dispatchCacheSize; index != 0u;)
        {
            --index;
            // A callback may have returned while its JobExecution (or another
            // observer) still owns the group. Never reset fields it can read.
            const auto* cached = m_dispatchCache[index];
            if (cached->use_count() != 1u)
                continue;
            auto group = *cached;
            group->dispatchCached = false;
            --m_dispatchCacheSize;
            if (index != m_dispatchCacheSize)
                m_dispatchCache[index] = m_dispatchCache[m_dispatchCacheSize];
            m_dispatchCache[m_dispatchCacheSize] = nullptr;
#if defined(NLS_ENABLE_TEST_HOOKS)
            ++m_dispatchReuses;
#endif
            return group;
        }
        return {};
    }

    void JobQueue::RecycleCompletedDispatchLocked(const GroupPtr& group)
    {
        const auto found = m_groups.find(group->readyKey);
        if (found == m_groups.end() || found->second != group)
            return;
        --m_pendingJobCount;
        // Do not retain arbitrarily large optional diagnostic names. Ordinary
        // JobHandle groups and cancelled queued callbacks use normal retirement.
        if (m_dispatchCacheSize < m_dispatchCache.size() && group->debugName.capacity() <= 256u)
        {
            group->dispatchCached = true;
            m_dispatchCache[m_dispatchCacheSize++] = &found->second;
        }
        else
            m_groups.erase(found);
    }

    void JobQueue::ExecuteOwnerTrackedJob(const JobExecution& execution)
    {
        RecordJobDiagnostic(execution.group->id, execution.group->generation,
            JobLifecycleState::Running, execution.group->debugName.c_str(), nullptr, 0u);
        bool failed = false;
        {
            // No public JobHandle exists for this callback. Keep worker-safety
            // scopes, while dependency-cycle tracking remains with its owner.
            JobWorkerExecutionScope workerExecutionScope({});
            std::optional<DisallowJobSyncWaitScope> noSyncWaitScope;
            if (execution.group->safetyPolicy == JobSafetyPolicy::GuaranteedNoSyncWait)
                noSyncWaitScope.emplace();
            try
            {
                execution.job.function(execution.job.userData);
            }
            catch (...)
            {
                failed = true;
                RecordJobViolation(JobViolationKind::CallbackException,
                    execution.group->id, "Owner-tracked dispatch callback threw an exception.");
            }
        }
        bool notifyCompletion = false;
        {
            std::lock_guard lock(m_mutex);
            execution.group->state = failed ? GroupState::Failed : GroupState::Completed;
            if (!failed)
                execution.group->completedByThread = Base::Profiler::CurrentThreadName();
            execution.group->runningJobCount = 0u;
            RecordJobDiagnostic(execution.group->id, execution.group->generation,
                failed ? JobLifecycleState::Failed : JobLifecycleState::Completed,
                execution.group->debugName.c_str(), nullptr, 0u);
            // The owner holds completion state; no second terminal-handle cache
            // or dependency cascade is needed for this accepted callback.
            RecycleCompletedDispatchLocked(execution.group);
            // Anonymous retirement cannot complete a public JobHandle. Shutdown
            // waits only after stopping admission under this same mutex.
            notifyCompletion = m_workerQueues.size() != 1u || !m_acceptingWork;
        }
        if (notifyCompletion)
            m_completionAvailable.notify_all();
    }

    void JobQueue::ExecuteJob(const JobExecution& execution)
    {
        if (execution.group == nullptr)
            return;
        if (execution.group->ownerTracked)
        {
            ExecuteOwnerTrackedJob(execution);
            return;
        }

        bool failed = false;
        const JobHandle groupHandle{execution.group->id, execution.group->generation};
        {
            // Cross-thread dependency handoff: when this job's group waited on
            // dependencies that finished on other threads, emit flow events so
            // the profiler can draw producer -> consumer connectors.
            const std::string currentThread = Base::Profiler::CurrentThreadName();
            NLS::Vector<std::pair<std::string, std::string>, AllocationCategory::Jobs> dependencyFlows;
            {
                std::lock_guard lock(m_mutex);
                // Flows captured at each dependency's completion (the producing
                // group may already be retired from m_groups by now).
                dependencyFlows = std::move(execution.group->pendingDependencyFlows);
                execution.group->pendingDependencyFlows.clear();
                const auto collect = [this, &dependencyFlows, &currentThread](const JobHandle& dependency) {
                    if (dependency.id == 0u)
                        return;
                    const auto found = m_groups.find(dependency.id);
                    if (found == m_groups.end() || found->second->generation != dependency.generation)
                        return;
                    const auto& producer = found->second;
                    if (!producer->completedByThread.empty() && producer->completedByThread != currentThread)
                    {
                        const std::pair<std::string, std::string> flow{
                            producer->debugName.empty() ? "JobSystem::Job" : producer->debugName,
                            producer->completedByThread};
                        // The completion-time capture may already carry this
                        // exact handoff; emit each dependency edge only once.
                        if (std::find(dependencyFlows.begin(), dependencyFlows.end(), flow) == dependencyFlows.end())
                            dependencyFlows.push_back(flow);
                    }
                };
                collect(execution.group->dependency);
                for (const auto& dependency : execution.group->dependencies)
                    collect(dependency);
            }
            for (const auto& [flowName, fromThread] : dependencyFlows)
            {
                if (!fromThread.empty() && fromThread != currentThread)
                    Base::Profiler::SubmitFlowEvent(flowName, fromThread, currentThread);
            }
        }
        if (AreJobDiagnosticsEnabled() && execution.recordRunningDiagnostic)
        {
            std::ostringstream workerNameStream;
            workerNameStream << "Job Thread " << std::this_thread::get_id();
            const std::string workerName = workerNameStream.str();
            RecordJobDiagnostic(
                execution.group->id,
                execution.group->generation,
                JobLifecycleState::Running,
                execution.group->debugName.c_str(),
                workerName.c_str(),
                execution.group->dependency.id == 0u ? 0u : 1u);
        }
        {
            const std::string& groupDebugName = execution.group->debugName;
            const char* jobDebugName = execution.job.debugName;
            const char* scopeName = jobDebugName != nullptr
                ? jobDebugName
                : (!groupDebugName.empty() ? groupDebugName.c_str() : "JobSystem::Job");
            NLS_PROFILE_NAMED_SCOPE(scopeName);
            JobWorkerExecutionScope workerExecutionScope(groupHandle);
            std::optional<DisallowJobSyncWaitScope> noSyncWaitScope;
            const bool jobGuaranteesNoSyncWait =
                execution.jobIndex < execution.group->jobSafetyPolicies.size() &&
                execution.group->jobSafetyPolicies[execution.jobIndex] == JobSafetyPolicy::GuaranteedNoSyncWait;
            if (execution.group->safetyPolicy == JobSafetyPolicy::GuaranteedNoSyncWait ||
                jobGuaranteesNoSyncWait)
            {
                noSyncWaitScope.emplace();
            }
            try
            {
                execution.job.function(execution.job.userData);
            }
            catch (...)
            {
                failed = true;
            }

            TryCompleteGroupAfterJob(execution.group, failed);
        }
    }

    void JobQueue::TryCompleteGroupAfterJob(const GroupPtr& group, const bool failed)
    {
        bool shouldComplete = false;
        bool needsCancelCleanup = false;
        bool startedCompleteCallback = false;
        JobFunction completeFunction = nullptr;
        void* completeUserData = nullptr;
        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        {
            std::lock_guard lock(m_mutex);
            if (group->runningJobCount > 0u)
                --group->runningJobCount;
            ++group->completedJobCount;

            if (failed)
            {
                RecordJobViolation(
                    JobViolationKind::CallbackException,
                    group->id,
                    "Foreground job callback threw an exception.");
                group->state = GroupState::Failed;
                RecordJobDiagnostic(
                    group->id,
                    group->generation,
                    JobLifecycleState::Failed,
                    group->debugName.c_str(),
                    nullptr,
                    group->dependency.id == 0u ? 0u : 1u);
                m_completionAvailable.notify_all();
            }

            const bool hasNoRunningJobs = group->runningJobCount == 0u;
            const bool needsCancellationPath =
                group->state == GroupState::Cancelled ||
                group->state == GroupState::Failed;
            shouldComplete =
                group->completedJobCount >= group->jobs.size() &&
                hasNoRunningJobs &&
                !needsCancellationPath;
            if (shouldComplete)
            {
                group->completedByThread = Base::Profiler::CurrentThreadName();
                // Capture the handoff into each registered dependent now:
                // this group may be retired from m_groups before the
                // dependent's first job executes.
                if (!group->completedByThread.empty())
                {
                    const std::string flowName =
                        group->debugName.empty() ? "JobSystem::Job" : group->debugName;
                    for (const uint64_t dependentId : group->dependents)
                    {
                        const auto dependentFound = m_groups.find(dependentId);
                        if (dependentFound != m_groups.end() && dependentFound->second != group)
                            dependentFound->second->pendingDependencyFlows.emplace_back(
                                flowName, group->completedByThread);
                    }
                }
            }
            needsCancelCleanup = needsCancellationPath && hasNoRunningJobs;
            if (shouldComplete && group->completeFunction != nullptr)
            {
                group->cleanupConsumed = true;
                group->completeCallbackRunning = true;
                startedCompleteCallback = true;
                completeFunction = group->completeFunction;
                completeUserData = group->completeUserData;
                group->completeFunction = nullptr;
                group->completeUserData = nullptr;
            }
            else if (shouldComplete)
            {
                group->completeCallbackRunning = true;
                startedCompleteCallback = true;
                AppendGroupTerminalCleanup(group, cleanupActions);
            }
        }

        if (needsCancelCleanup)
        {
            RunCancelFunction(group);
            return;
        }

        if (!shouldComplete)
        {
            m_completionAvailable.notify_all();
            return;
        }

        if (completeFunction != nullptr)
        {
            try
            {
                NLS_PROFILE_NAMED_SCOPE("JobSystem::CompleteJob");
                completeFunction(completeUserData);
            }
            catch (...)
            {
                RecordJobViolation(
                    JobViolationKind::CallbackException,
                    group->id,
                    "Foreground job completion callback threw an exception.");
                std::vector<GroupPtr> readyDependents;
                std::vector<GroupPtr> groupsToRetire;
                std::vector<std::pair<JobFunction, void*>> cleanupActions;
                bool notifyCrossQueueDependency = false;
                {
                    std::lock_guard lock(m_mutex);
                    group->state = GroupState::Failed;
                    RecordJobDiagnostic(
                        group->id,
                        group->generation,
                        JobLifecycleState::Failed,
                        group->debugName.c_str(),
                        nullptr,
                        group->dependency.id == 0u ? 0u : 1u);
                    WakeDependentsForFinishedGroupLocked(
                        group,
                        readyDependents,
                        cleanupActions,
                        groupsToRetire,
                        notifyCrossQueueDependency);
                    AppendGroupTerminalCleanup(group, cleanupActions);
                    QueueGroupForRetirementLocked(group, groupsToRetire);
                }
                for (const auto& [cleanupFunction, cleanupUserData] : cleanupActions)
                {
                    RunUserCallback(
                        cleanupFunction,
                        cleanupUserData,
                        group->id,
                        "Foreground job cleanup callback threw an exception.");
                }
                RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
                NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
                return;
            }
        }

        if (startedCompleteCallback && completeFunction != nullptr)
        {
            std::lock_guard lock(m_mutex);
            AppendGroupTerminalCleanup(group, cleanupActions);
        }
        for (const auto& [cleanupFunction, cleanupUserData] : cleanupActions)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                group != nullptr ? group->id : 0u,
                "Foreground job cleanup callback threw an exception.");
        }
        MarkGroupCompleted(group);
    }

    void JobQueue::MarkGroupCompleted(const GroupPtr& group)
    {
        std::vector<GroupPtr> readyDependents;
        std::vector<GroupPtr> groupsToRetire;
        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        bool notifyCrossQueueDependency = false;
        {
            std::lock_guard lock(m_mutex);
            group->state = GroupState::Completed;
            AppendGroupTerminalCleanup(group, cleanupActions);
            RecordJobDiagnostic(
                group->id,
                group->generation,
                JobLifecycleState::Completed,
                group->debugName.c_str(),
                nullptr,
                group->dependency.id == 0u ? 0u : 1u);
            WakeDependentsForFinishedGroupLocked(
                group,
                readyDependents,
                cleanupActions,
                groupsToRetire,
                notifyCrossQueueDependency);
            AppendGroupTerminalCleanup(group, cleanupActions);
            QueueGroupForRetirementLocked(group, groupsToRetire);
        }

        for (const auto& [cleanupFunction, cleanupUserData] : cleanupActions)
        {
            RunUserCallback(
                cleanupFunction,
                cleanupUserData,
                group != nullptr ? group->id : 0u,
                "Foreground job cleanup callback threw an exception.");
        }
        RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
    }

    void JobQueue::RunCancelFunction(const GroupPtr& group)
    {
        JobFunction cancelFunction = nullptr;
        void* cancelUserData = nullptr;
        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        bool shouldRetire = false;
        {
            std::lock_guard lock(m_mutex);
            if (group == nullptr)
                return;

            const bool shouldRunCancelFunction = group->runCancelOnFailureAfterStart;
            if (!group->cleanupConsumed)
            {
                group->cleanupConsumed = true;
                const bool hasGroupCancelFunction = group->cancelFunction != nullptr;
                if (shouldRunCancelFunction)
                {
                    cancelFunction = group->cancelFunction;
                    cancelUserData = group->cancelUserData;
                }
                group->cancelFunction = nullptr;
                group->cancelUserData = nullptr;
                if (!hasGroupCancelFunction)
                    AppendUnstartedJobCancelCallbacks(group, cleanupActions);
            }
            shouldRetire = group->runningJobCount == 0u;
        }

        if (cancelFunction != nullptr)
            cleanupActions.emplace(cleanupActions.begin(), cancelFunction, cancelUserData);

        std::vector<GroupPtr> readyDependents;
        std::vector<GroupPtr> groupsToRetire;
        bool notifyCrossQueueDependency = false;
        {
            std::lock_guard lock(m_mutex);
            WakeDependentsForFinishedGroupLocked(
                group,
                readyDependents,
                cleanupActions,
                groupsToRetire,
                notifyCrossQueueDependency);
            AppendGroupTerminalCleanup(group, cleanupActions);
            if (shouldRetire)
                QueueGroupForRetirementLocked(group, groupsToRetire);
        }

        for (const auto& [dependentCleanupFunction, dependentCleanupUserData] : cleanupActions)
        {
            RunUserCallback(
                dependentCleanupFunction,
                dependentCleanupUserData,
                group != nullptr ? group->id : 0u,
                "Foreground job cleanup callback threw an exception.");
        }
        RetireQueuedGroupsAfterCallbacks(groupsToRetire, notifyCrossQueueDependency);
        NotifyCrossQueueDependencyIfNeeded(notifyCrossQueueDependency);
    }

    void JobQueue::WakeDependentsForFinishedGroupLocked(
        const GroupPtr& group,
        std::vector<GroupPtr>& readyDependents,
        std::vector<std::pair<JobFunction, void*>>& cleanupActions,
        std::vector<GroupPtr>& groupsToRetire,
        bool& notifyCrossQueueDependency)
    {
        if (group == nullptr)
            return;

        // Cancellation and empty fences can release deep chains without a
        // callback. Iterate their completion notifications on a bounded stack.
        const auto rootStatus = group->state == GroupState::Completed ? JobCompletionStatus::Succeeded :
            (group->state == GroupState::Cancelled ? JobCompletionStatus::Cancelled : JobCompletionStatus::Failed);
        std::vector<GroupPtr> finishedGroups{group};
        std::vector<GroupPtr> cascadeRetire;
        while (!finishedGroups.empty())
        {
            const auto finished = std::move(finishedGroups.back());
            finishedGroups.pop_back();
            const auto status = finished->state == GroupState::Completed ? JobCompletionStatus::Succeeded :
                (finished->state == GroupState::Cancelled ? JobCompletionStatus::Cancelled : JobCompletionStatus::Failed);
            const std::vector<std::pair<JobHandle, JobCompletionStatus>> resolvedFinishedGroup{
                {{group->id, group->generation}, rootStatus},
                {{finished->id, finished->generation}, status}};
            for (const uint64_t dependentId : finished->dependents)
            {
                const auto found = m_groups.find(dependentId);
                if (found == m_groups.end() || found->second == nullptr)
                    continue;
                const auto dependent = found->second;
                if (dependent->state != GroupState::WaitingForDependencies)
                    continue;
                const auto dependencyStatus = GetGroupDependenciesStatusLocked(dependent, resolvedFinishedGroup);
                if (dependencyStatus == JobCompletionStatus::Pending)
                    continue;
                if (dependencyStatus == JobCompletionStatus::Succeeded)
                {
                    if (!dependent->jobs.empty() || dependent->completeFunction != nullptr)
                    {
                        readyDependents.push_back(dependent);
                        continue;
                    }
                    dependent->state = GroupState::Completed;
                    RecordJobDiagnostic(dependent->id, dependent->generation,
                        JobLifecycleState::Completed, dependent->debugName.c_str(), nullptr,
                        dependent->dependencies.empty() ? (dependent->dependency.id == 0u ? 0u : 1u) : dependent->dependencies.size());
                }
                else
                {
                    cleanupActions.push_back(CancelGroupLocked(dependent, cleanupActions));
                }
                AppendGroupTerminalCleanup(dependent, cleanupActions);
                cascadeRetire.push_back(dependent);
                finishedGroups.push_back(dependent);
            }
        }
        // Keep completed fences visible to siblings throughout this cascade;
        // m_mutex still prevents observers from seeing incomplete cleanup.
        for (const auto& retired : cascadeRetire)
            QueueGroupForRetirementLocked(retired, groupsToRetire);
        for (const auto& dependent : readyDependents)
        {
            if (dependent != nullptr && dependent->state == GroupState::WaitingForDependencies)
                EnqueueReadyGroupLocked(dependent, cleanupActions, groupsToRetire, notifyCrossQueueDependency);
        }
    }

    void JobQueue::WorkerLoop(const uint32_t workerIndex)
    {
        const std::string threadName = "Job Worker " + std::to_string(workerIndex);
        NLS_PROFILE_REGISTER_THREAD_ROLE(threadName.c_str(), Job);
        g_foregroundWorkerQueue = this;
        g_foregroundWorkerIndex = workerIndex;
        WorkerWakeSignal::Waiter waiter;
        const bool singleWorker = m_workerQueues.size() == 1u;

        while (true)
        {
            // Ready single-worker continuations do not need the idle predicate's
            // metadata lock before PopReadyJob takes the same lock to claim them.
            // Claiming still checks priority and cancellation in the usual path.
            if (singleWorker && m_readyCount.load(std::memory_order_acquire) != 0u)
            {
                if (auto ready = PopReadyJob())
                {
                    ExecuteJob(*ready);
                    continue;
                }
            }
            std::optional<JobExecution> execution;
            {
                std::unique_lock lock(m_mutex);
                if (m_readyCount.load(std::memory_order_acquire) == 0u && HasExternalDependencyWaiterLocked())
                {
                    m_workAvailable.wait_for(
                        lock,
                        waiter,
                        std::chrono::milliseconds(100),
                        [this]
                        {
                                return m_shutdownRequested ||
                                m_readyCount.load(std::memory_order_acquire) != 0u ||
                                m_externalDependencyChanged;
                        });
                    m_externalDependencyChanged = false;
                }
                else
                {
                    m_workAvailable.wait(
                        lock,
                        waiter,
                        [this]
                        {
                            return m_shutdownRequested ||
                                m_readyCount.load(std::memory_order_acquire) != 0u ||
                                HasExternalDependencyWaiterLocked();
                        });
                }

                if (m_shutdownRequested && m_readyCount.load(std::memory_order_acquire) == 0u)
                {
                    g_foregroundWorkerQueue = nullptr;
                    return;
                }
            }
            execution = PopReadyJob();

            if (execution.has_value())
                ExecuteJob(execution.value());
            else
                WakeExternalDependencyReadyGroups();
        }
    }

    std::vector<std::pair<JobFunction, void*>> JobQueue::CancelPendingLocked(
        std::vector<GroupPtr>& groupsToRetire,
        bool& notifyCrossQueueDependency)
    {
        std::vector<std::pair<JobFunction, void*>> cleanupActions;
        std::vector<GroupPtr> groupsToCancel;
        groupsToCancel.reserve(m_groups.size());
        for (const auto& [id, group] : m_groups)
        {
            (void)id;
            if (group != nullptr &&
                group->state != GroupState::Completed &&
                group->state != GroupState::Cancelled &&
                group->state != GroupState::Failed)
            {
                groupsToCancel.push_back(group);
            }
        }

        for (const auto& group : groupsToCancel)
        {
            if (group == nullptr ||
                group->state == GroupState::Completed ||
                group->state == GroupState::Cancelled ||
                group->state == GroupState::Failed)
            {
                continue;
            }

            if (group->completeCallbackRunning)
                continue;

            if (group->runningJobCount == 0u)
            {
                cleanupActions.push_back(CancelGroupLocked(group, cleanupActions));
                AppendGroupTerminalCleanup(group, cleanupActions);
                QueueGroupForRetirementLocked(group, groupsToRetire);
                continue;
            }

            group->state = GroupState::Cancelled;
            RecordJobDiagnostic(
                group->id,
                group->generation,
                JobLifecycleState::Cancelled,
                group->debugName.c_str(),
                nullptr,
                group->dependency.id == 0u ? 0u : 1u);
        }
        return cleanupActions;
    }
}
