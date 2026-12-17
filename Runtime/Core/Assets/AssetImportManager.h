#pragma once

#include "CoreDef.h"
#include "Assets/AssetCompileRequest.h"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <vector>
#include <span>
#include <string>

namespace NLS::Core
{
/// @brief Orders imports across the entire request and publishes bounded batches.
class NLS_CORE_API AssetImportManager
{
public:
    /// @brief Import phase and queue order supplied by the selected importer.
    struct Category
    {
        bool script = false;
        int order = 0;
    };

    /// @brief Outcome of the final catalog pass.
    enum class Result
    {
        Succeeded,
        Failed,
        CatalogConflict
    };

    /// @brief Operations provided by the host. Only importOne runs concurrently.
    struct Operations
    {
        std::function<Category(const std::string&)> categorize;
        std::function<bool()> isCurrent;
        std::function<bool()> refresh;
        std::function<void()> beginBatch;
        std::function<bool(const std::string&)> importOne;
        std::function<bool()> endBatch;
    };

    /// @brief Finishes script imports before postprocessing and reclassifies stale requests.
    /// @param paths Source paths selected by the host.
    /// @param operations Host operations for the duration of this call.
    /// @return Success, host failure or repeated source catalog invalidation.
    [[nodiscard]] static Result Run(std::span<const std::string> paths, const Operations& operations);

    /// @brief A deferred import request. A later forced reimport supersedes a normal request.
    struct DeferredImport
    {
        std::string path;
        bool force = false;
    };

    /// @brief Source-scoped changes and the captured input revisions needed at publication.
    struct Publication
    {
        std::filesystem::path source;
        ArtifactManifest manifest;
        CookAssetOutcome outcome;
        std::optional<CookOptions> validationOptions;
        bool write = false;
        /// @brief Source-less outputs validated and committed with their owner.
        std::vector<ArtifactManifest> generated;
    };

    /// @brief Changes for a single catalog, anchored to its first observed revision.
    struct Batch
    {
        std::pair<uint64_t, std::string> revision;
        std::vector<Publication> sources;
        std::vector<std::function<void()>> rollback;
    };

    /// @brief Begins or nests an asset editing interval.
    void StartEditing();
    /// @brief Ends one editing interval.
    /// @return False if the caller has no matching interval.
    bool StopEditing();
    /// @brief Checks whether ordinary requests are deferred.
    /// @return True until the last editing interval ends.
    [[nodiscard]] bool IsEditing() const;
    /// @brief Defers a source once and retains any request to force a rebuild.
    /// @param path Normalized source path.
    /// @param force Whether to bypass the compiler cache.
    /// @return True when the request was queued.
    bool Postpone(const std::string& path, bool force);
    /// @brief Returns the requests released by the outermost editing interval.
    /// @return Empty while an interval is open.
    std::vector<DeferredImport> TakeDeferredImports();
    /// @brief Counts distinct sources queued for import.
    /// @return Number of deferred requests.
    [[nodiscard]] size_t QueuedCount() const;
    /// @brief Records one successfully completed import.
    void RecordCompletion();
    /// @brief Queries the cumulative number of successful imports.
    /// @return Number of completed imports.
    [[nodiscard]] size_t CompletedCount() const;

    /// @brief Opens a publication barrier.
    void BeginBatch();
    /// @brief Ends an ordinary publication barrier without consuming a prepared import.
    /// @return False for an unbalanced close or a prepared barrier.
    bool EndBatch();
    /// @brief Checks whether source publication must wait.
    /// @return True while any editing or publication barrier remains.
    [[nodiscard]] bool DefersPublication() const;
    /// @brief Opens a reversible publication barrier.
    /// @return Identity required to finish this import.
    NLS::Guid Prepare();
    /// @brief Accepts or rolls back the innermost prepared import.
    /// @param id Identity returned by Prepare.
    /// @param commit Keep staged work when true, restore the preceding batch otherwise.
    /// @return False for stale, foreign or out-of-order handles.
    bool FinishPrepared(const NLS::Guid& id, bool commit);

    /// @brief Stages one group of validated changes for a catalog.
    /// @param key Normalized catalog directory.
    /// @param revision LMDB transaction and catalog identity observed during compilation.
    /// @param changes Source manifests and validation inputs.
    /// @return False if the enclosing batch belongs to a different revision.
    bool Stage(const std::string& key, const std::pair<uint64_t, std::string>& revision, std::vector<Publication> changes);
    /// @brief Attaches cleanup to the current catalog transaction.
    /// @param key Normalized catalog directory.
    /// @param action Removes newly created files on abort or commit failure.
    /// @return False if no publication was staged for this catalog.
    bool OnRollback(const std::string& key, std::function<void()> action);
    /// @brief Retrieves staged manifests for a private compiler view.
    /// @param key Normalized catalog directory.
    /// @return Pending replacements without unrelated committed rows.
    [[nodiscard]] std::vector<ArtifactManifest> PendingManifests(const std::string& key) const;
    /// @brief Queries a pending catalog's transaction identity.
    /// @param key Normalized catalog directory.
    /// @return The first revision observed for this catalog, when present.
    [[nodiscard]] std::optional<std::pair<uint64_t, std::string>> PendingRevision(const std::string& key) const;
    /// @brief Transfers ownership of finished publication batches to the host.
    /// @return Pending source sets in deterministic catalog order.
    std::map<std::string, Batch> TakeBatches();
    /// @brief Queues an editor action that may only run after successful publication.
    /// @param callback Action retaining the prepared preview data.
    void AfterPublication(std::function<void()> callback);
    /// @brief Releases preview callbacks or runs them after commit.
    /// @param committed Whether all pending publications succeeded.
    void FinishPublication(bool committed);

private:
    struct Checkpoint
    {
        NLS::Guid id;
        size_t depth;
        size_t callbackCount;
        std::map<std::string, Batch> batches;
        std::vector<DeferredImport> deferred;
    };

    mutable std::mutex m_mutex;
    size_t m_editingDepth = 0;
    size_t m_batchDepth = 0;
    std::vector<DeferredImport> m_deferred;
    std::atomic<size_t> m_completed = 0;
    std::vector<Checkpoint> m_prepared;
    std::map<std::string, Batch> m_batches;
    std::vector<std::function<void()>> m_afterPublication;
};
} // namespace NLS::Core
