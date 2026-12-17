#pragma once

#include "Assets/ArtifactWriter.h"
#include "Assets/AssetDiagnostics.h"
#include "Assets/AssetId.h"

#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NLS::Editor
{
struct ImportJobId
{
    uint64_t value = 0u;

    bool IsValid() const
    {
        return value != 0u;
    }

    friend bool operator==(const ImportJobId& lhs, const ImportJobId& rhs) = default;
};

enum class ImportPhase
{
    Queued,
    DependencyCopy,
    SourceParse,
    IntermediateConversion,
    ArtifactWrite,
    Postprocess,
    Commit,
    Finished
};

enum class ImportJobTerminalStatus
{
    None,
    Succeeded,
    Failed,
    Cancelled
};

class ImportCancellationToken final : public NLS::Core::IArtifactWriteCancellation
{
public:
    void Cancel();
    bool IsCancellationRequested() const override;
    // Cook and plugin tools observe the same cancellation state.
    std::atomic_bool* CancellationFlag() noexcept { return &m_cancelled; }

private:
    std::atomic_bool m_cancelled = false;
};

struct ImportProgressEvent
{
    ImportJobId jobId;
    NLS::Core::AssetId assetId;
    std::string sourcePath;
    std::string targetPlatform;
    ImportPhase phase = ImportPhase::Queued;
    double normalizedProgress = 0.0;
    std::string message;
    bool cancellationRequested = false;
    ImportJobTerminalStatus terminalStatus = ImportJobTerminalStatus::None;
    NLS::Core::AssetDiagnostics diagnostics;
    // Per-job progress; normalizedProgress retains its existing target-batch meaning.
    double localProgress = 0.0;
};

inline bool IsImportCancellable(const ImportProgressEvent& event)
{
    return event.terminalStatus == ImportJobTerminalStatus::None &&
        event.sourcePath != "Startup Scene" && event.sourcePath != "Asset Browser";
}

struct ImportBatchProgress
{
    size_t totalAssets = 0u;
    size_t completedAssets = 0u;
    size_t failedAssets = 0u;
    size_t cancelledAssets = 0u;
    std::optional<ImportJobId> activeJob;
    // Highest aggregate progress published for this batch; parallel job
    // completion order must never move the reported value backwards.
    double highWaterProgress = 0.0;
};

struct ImportCancellationTokenHandle
{
    ImportCancellationToken* token = nullptr;

    ImportCancellationToken& get() const
    {
        return *token;
    }

    explicit operator bool() const
    {
        return token != nullptr;
    }
};

class ImportProgressTracker
{
public:
    using Subscriber = std::function<void(const ImportProgressEvent&)>;

    ImportJobId BeginJob(
        NLS::Core::AssetId assetId,
        std::string sourcePath,
        std::string targetPlatform,
        size_t batchTotalAssets);
    void ReportProgress(
        ImportJobId jobId,
        ImportPhase phase,
        double normalizedProgress,
        std::string message);
    void FinishJob(
        ImportJobId jobId,
        ImportJobTerminalStatus status,
        NLS::Core::AssetDiagnostics diagnostics);

    std::optional<ImportCancellationTokenHandle> GetCancellationToken(ImportJobId jobId);
    /// @brief Receives events in publication order, one callback at a time per tracker.
    /// @param subscriber Callback invoked outside the tracker lock. Reentrant and concurrent reports queue behind it.
    void Subscribe(Subscriber subscriber);
    std::vector<ImportProgressEvent> GetEvents(ImportJobId jobId) const;
    std::optional<ImportProgressEvent> GetCurrentEvent(ImportJobId jobId) const;
    std::optional<ImportProgressEvent> GetActiveEvent() const;
    ImportBatchProgress GetBatchProgress() const;
    bool HasRunningJobs() const;

private:
    struct ImportJobState
    {
        ImportProgressEvent current;
        ImportCancellationToken cancellation;
        double localProgress = 0.0;
        bool finished = false;
    };

    /// @brief Records an event with the state lock held and snapshots its subscribers.
    /// @param state Job whose progress changed.
    /// @param event New job event.
    /// @return True when the caller owns delivery of the queued events.
    bool Publish(ImportJobState& state, ImportProgressEvent event);
    /// @brief Delivers notifications without holding the job state lock during callbacks.
    void DispatchNotifications();
    ImportJobState* FindJob(ImportJobId jobId);
    const ImportJobState* FindJob(ImportJobId jobId) const;
    bool HasRunningJobsLocked() const;
    bool HasRunningJobsLocked(const std::string& targetPlatform) const;
    size_t GetFinishedBatchAssetCountLocked(const ImportBatchProgress& progress) const;
    double CalculateTargetBatchProgressLocked(const std::string& targetPlatform);
    ImportBatchProgress& GetMutableBatchProgressForTargetLocked(const std::string& targetPlatform);

    uint64_t m_nextJobId = 1u;
    ImportBatchProgress m_batchProgress;
    std::unordered_map<std::string, ImportBatchProgress> m_batchProgressByTargetPlatform;
    std::unordered_map<uint64_t, ImportJobState> m_jobs;
    std::unordered_map<uint64_t, std::vector<ImportProgressEvent>> m_eventsByJob;
    std::vector<Subscriber> m_subscribers;
    std::deque<std::pair<ImportProgressEvent, std::vector<Subscriber>>> m_notifications;
    mutable std::mutex m_mutex;
};
}

namespace std
{
template<>
struct hash<NLS::Editor::ImportJobId>
{
    size_t operator()(const NLS::Editor::ImportJobId& id) const noexcept
    {
        return std::hash<uint64_t>{}(id.value);
    }
};
}
