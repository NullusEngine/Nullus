#include "Assets/ImportProgressTracker.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace NLS::Editor
{
namespace
{
double ClampProgress(const double progress)
{
    return std::clamp(progress, 0.0, 1.0);
}

}

void ImportCancellationToken::Cancel()
{
    m_cancelled.store(true, std::memory_order_release);
}

bool ImportCancellationToken::IsCancellationRequested() const
{
    return m_cancelled.load(std::memory_order_acquire);
}

ImportJobId ImportProgressTracker::BeginJob(
    NLS::Core::AssetId assetId,
    std::string sourcePath,
    std::string targetPlatform,
    const size_t batchTotalAssets)
{
    bool dispatch = false;
    ImportJobId jobId;

    {
        std::lock_guard lock(m_mutex);
        // A finished batch is only reset for a genuinely new batch (different
        // total): retries of the same logical batch must keep monotonic
        // progress instead of restarting from zero.
        if (!HasRunningJobsLocked() && GetFinishedBatchAssetCountLocked(m_batchProgress) >= m_batchProgress.totalAssets &&
            m_batchProgress.totalAssets != batchTotalAssets)
        {
            m_batchProgress = {};
            m_batchProgressByTargetPlatform.clear();
        }

        const auto targetPlatformKey = targetPlatform;
        auto& targetProgress = GetMutableBatchProgressForTargetLocked(targetPlatformKey);
        if (!HasRunningJobsLocked(targetPlatformKey) &&
            GetFinishedBatchAssetCountLocked(targetProgress) >= targetProgress.totalAssets &&
            targetProgress.totalAssets != batchTotalAssets)
        {
            targetProgress = {};
        }

        jobId = {m_nextJobId++};

        auto [inserted, _] = m_jobs.try_emplace(jobId.value);
        inserted->second.current.jobId = jobId;
        inserted->second.current.assetId = assetId;
        inserted->second.current.sourcePath = std::move(sourcePath);
        inserted->second.current.targetPlatform = std::move(targetPlatform);
        inserted->second.current.phase = ImportPhase::Queued;
        inserted->second.current.message = "Queued";
        m_batchProgress.totalAssets = std::max(m_batchProgress.totalAssets, batchTotalAssets);
        m_batchProgress.activeJob = jobId;
        targetProgress.totalAssets = std::max(targetProgress.totalAssets, batchTotalAssets);
        targetProgress.activeJob = jobId;
        inserted->second.current.normalizedProgress =
            CalculateTargetBatchProgressLocked(inserted->second.current.targetPlatform);
        dispatch = Publish(inserted->second, inserted->second.current);
    }
    if (dispatch)
        DispatchNotifications();
    return jobId;
}

void ImportProgressTracker::ReportProgress(
    const ImportJobId jobId,
    const ImportPhase phase,
    const double normalizedProgress,
    std::string message)
{
    bool dispatch = false;
    {
        std::lock_guard lock(m_mutex);
        auto* state = FindJob(jobId);
        if (!state || state->finished)
            return;

        auto event = state->current;
        event.phase = phase;
        state->localProgress = std::max(
            state->localProgress,
            ClampProgress(normalizedProgress));
        event.normalizedProgress = CalculateTargetBatchProgressLocked(event.targetPlatform);
        event.localProgress = state->localProgress;
        event.message = std::move(message);
        event.cancellationRequested = state->cancellation.IsCancellationRequested();
        dispatch = Publish(*state, std::move(event));
    }
    if (dispatch)
        DispatchNotifications();
}

void ImportProgressTracker::FinishJob(
    const ImportJobId jobId,
    const ImportJobTerminalStatus status,
    NLS::Core::AssetDiagnostics diagnostics)
{
    bool dispatch = false;
    {
        std::lock_guard lock(m_mutex);
        auto* state = FindJob(jobId);
        if (!state || state->finished)
            return;

        auto event = state->current;
        event.phase = ImportPhase::Finished;
        event.cancellationRequested = state->cancellation.IsCancellationRequested();
        event.terminalStatus = status;
        event.diagnostics = std::move(diagnostics);
        state->localProgress = 1.0;
        auto& targetProgress = GetMutableBatchProgressForTargetLocked(state->current.targetPlatform);
        switch (status)
        {
        case ImportJobTerminalStatus::Succeeded:
            ++m_batchProgress.completedAssets;
            ++targetProgress.completedAssets;
            event.message = "Import succeeded";
            break;
        case ImportJobTerminalStatus::Failed:
            ++m_batchProgress.failedAssets;
            ++targetProgress.failedAssets;
            event.message = "Import failed";
            break;
        case ImportJobTerminalStatus::Cancelled:
            ++m_batchProgress.cancelledAssets;
            ++targetProgress.cancelledAssets;
            event.message = "Import cancelled";
            break;
        case ImportJobTerminalStatus::None:
        default:
            break;
        }
        state->finished = true;
        event.normalizedProgress = CalculateTargetBatchProgressLocked(event.targetPlatform);
        event.localProgress = state->localProgress;
        dispatch = Publish(*state, std::move(event));

        m_batchProgress.activeJob.reset();
        targetProgress.activeJob.reset();
        for (const auto& [_, job] : m_jobs)
        {
            if (!job.finished)
            {
                if (!m_batchProgress.activeJob.has_value())
                    m_batchProgress.activeJob = job.current.jobId;
                if (job.current.targetPlatform == state->current.targetPlatform && !targetProgress.activeJob.has_value())
                {
                    targetProgress.activeJob = job.current.jobId;
                }
            }
            if (m_batchProgress.activeJob.has_value() && targetProgress.activeJob.has_value())
                break;
        }
    }
    if (dispatch)
        DispatchNotifications();
}

std::optional<ImportCancellationTokenHandle> ImportProgressTracker::GetCancellationToken(
    const ImportJobId jobId)
{
    std::lock_guard lock(m_mutex);
    auto* state = FindJob(jobId);
    if (!state)
        return std::nullopt;
    return ImportCancellationTokenHandle {&state->cancellation};
}

void ImportProgressTracker::Subscribe(Subscriber subscriber)
{
    std::lock_guard lock(m_mutex);
    m_subscribers.push_back(std::move(subscriber));
}

std::vector<ImportProgressEvent> ImportProgressTracker::GetEvents(const ImportJobId jobId) const
{
    std::lock_guard lock(m_mutex);
    const auto found = m_eventsByJob.find(jobId.value);
    if (found == m_eventsByJob.end())
        return {};
    return found->second;
}

std::optional<ImportProgressEvent> ImportProgressTracker::GetCurrentEvent(const ImportJobId jobId) const
{
    std::lock_guard lock(m_mutex);
    const auto* state = FindJob(jobId);
    if (!state)
        return std::nullopt;
    return state->current;
}

std::optional<ImportProgressEvent> ImportProgressTracker::GetActiveEvent() const
{
    std::lock_guard lock(m_mutex);
    if (!m_batchProgress.activeJob.has_value())
        return std::nullopt;
    const auto* state = FindJob(*m_batchProgress.activeJob);
    if (!state)
        return std::nullopt;
    return state->current;
}

ImportBatchProgress ImportProgressTracker::GetBatchProgress() const
{
    std::lock_guard lock(m_mutex);
    return m_batchProgress;
}

bool ImportProgressTracker::HasRunningJobs() const
{
    std::lock_guard lock(m_mutex);
    return HasRunningJobsLocked();
}

bool ImportProgressTracker::HasRunningJobsLocked() const
{
    return std::any_of(
        m_jobs.begin(),
        m_jobs.end(),
        [](const auto& entry)
        {
            return !entry.second.finished;
        });
}

bool ImportProgressTracker::HasRunningJobsLocked(const std::string& targetPlatform) const
{
    return std::any_of(
        m_jobs.begin(),
        m_jobs.end(),
        [&targetPlatform](const auto& entry)
        {
            return !entry.second.finished &&
                entry.second.current.targetPlatform == targetPlatform;
        });
}

size_t ImportProgressTracker::GetFinishedBatchAssetCountLocked(const ImportBatchProgress& progress) const
{
    return progress.completedAssets +
        progress.failedAssets +
        progress.cancelledAssets;
}

double ImportProgressTracker::CalculateTargetBatchProgressLocked(const std::string& targetPlatform)
{
    const auto found = m_batchProgressByTargetPlatform.find(targetPlatform);
    if (found == m_batchProgressByTargetPlatform.end() || found->second.totalAssets == 0u)
        return 0.0;

    double localProgressSum = 0.0;
    for (const auto& [_, job] : m_jobs)
    {
        if (!job.finished && job.current.targetPlatform == targetPlatform)
            localProgressSum += ClampProgress(job.localProgress);
    }

    auto& progress = found->second;
    const auto finishedAssets =
        std::min(GetFinishedBatchAssetCountLocked(progress), progress.totalAssets);
    const auto aggregateProgress =
        (static_cast<double>(finishedAssets) + localProgressSum) /
        static_cast<double>(progress.totalAssets);
    progress.highWaterProgress =
        std::max(progress.highWaterProgress, ClampProgress(aggregateProgress));
    return progress.highWaterProgress;
}

ImportBatchProgress& ImportProgressTracker::GetMutableBatchProgressForTargetLocked(
    const std::string& targetPlatform)
{
    return m_batchProgressByTargetPlatform[targetPlatform];
}

bool ImportProgressTracker::Publish(ImportJobState& state, ImportProgressEvent event)
{
    event.cancellationRequested = state.cancellation.IsCancellationRequested();
    state.current = event;
    m_eventsByJob[event.jobId.value].push_back(event);
    if (m_subscribers.empty())
        return false;
    m_notifications.emplace_back(std::move(event), m_subscribers);
    return m_notifications.size() == 1u;
}

void ImportProgressTracker::DispatchNotifications()
{
    std::exception_ptr failure;
    std::unique_lock lock(m_mutex);
    while (!m_notifications.empty())
    {
        // Keep the front slot until delivery finishes so no concurrent publisher becomes a second dispatcher.
        auto notification = std::move(m_notifications.front());
        lock.unlock();
        for (const auto& subscriber : notification.second)
        {
            try
            {
                subscriber(notification.first);
            }
            catch (...)
            {
                if (!failure)
                    failure = std::current_exception();
            }
        }
        lock.lock();
        m_notifications.pop_front();
    }
    if (failure)
        std::rethrow_exception(failure);
}

ImportProgressTracker::ImportJobState* ImportProgressTracker::FindJob(const ImportJobId jobId)
{
    const auto found = m_jobs.find(jobId.value);
    if (found == m_jobs.end())
        return nullptr;
    return &found->second;
}

const ImportProgressTracker::ImportJobState* ImportProgressTracker::FindJob(const ImportJobId jobId) const
{
    const auto found = m_jobs.find(jobId.value);
    if (found == m_jobs.end())
        return nullptr;
    return &found->second;
}
}
