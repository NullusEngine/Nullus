#pragma once

#include "Assets/ArtifactManifest.h"
#include "CoreDef.h"
#include "Containers/Map.h"
#include "Containers/Vector.h"

#include <filesystem>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace NLS::Core
{
enum class ArtifactRecordStatus
{
    Unknown,
    Importing,
    UpToDate,
    Stale,
    Failed
};

enum class ArtifactDatabaseSaveStatus
{
    Succeeded,
    Conflict,
    ValidationFailed,
    StorageError
};

struct ArtifactDatabaseRecord
{
    AssetId sourceAssetId;
    AssetId artifactSourceAssetId;
    std::string sourcePath;
    std::string subAssetKey;
    ArtifactType artifactType = ArtifactType::Unknown;
    std::string loaderId;
    std::string targetPlatform;
    std::string artifactPath;
    std::string contentHash;
    std::string displayName;
    std::string importerId;
    uint32_t importerVersion = 0u;
    std::string primarySubAssetKey;
    size_t dependencyCount = 0u;
    ArtifactRecordStatus status = ArtifactRecordStatus::Unknown;
    std::string codecId;
    std::optional<std::vector<AssetDependencyRecord>> artifactDependencies = std::vector<AssetDependencyRecord>{};
};

struct ArtifactDatabaseStats
{
    size_t totalRecords = 0u;
    size_t importingRecords = 0u;
    size_t upToDateRecords = 0u;
    size_t staleRecords = 0u;
    size_t failedRecords = 0u;
};

// Process-local notification for successful commits to this database path.
// The counter is advisory; a subscriber still reads the authoritative snapshot.
NLS_CORE_API std::shared_ptr<const std::atomic<uint64_t>> ObserveArtifactDatabaseCommits(
    const std::filesystem::path& path);

class NLS_CORE_API ImportedAssetDB
{
public:
    /// @brief One selected target and its validated editor publication status.
    struct PublishedSource
    {
        ArtifactManifest manifest;
        ArtifactRecordStatus status = ArtifactRecordStatus::Unknown;

        bool operator==(const PublishedSource&) const = default;
    };

    /// @brief Selected source rows shared by readers of an immutable catalog publication.
    using Publication = std::unordered_map<AssetId, PublishedSource>;

    struct ManifestHeader
    {
        AssetId sourceAssetId;
        std::string sourcePath;
        std::string importerId;
        uint32_t importerVersion = 0u;
        std::string targetPlatform;
        std::string primarySubAssetKey;
        std::vector<std::string> removedSubAssets;
        std::vector<ImportedObjectIdentity> objectIdentities;
        size_t dependencyCount = 0u;
        ArtifactRecordStatus status = ArtifactRecordStatus::Unknown;
        mutable bool pendingUpsert = false; // In-memory only, never part of the LMDB header.
    };

    ImportedAssetDB() = default;
    ~ImportedAssetDB() = default;

    void Clear();
    void UpsertManifest(
        const ArtifactManifest& manifest,
        std::string sourcePath,
        ArtifactRecordStatus status);
    void MarkStatus(AssetId sourceAssetId, ArtifactRecordStatus status);
    void RemoveSource(AssetId sourceAssetId);
    std::optional<ArtifactManifest> BuildManifestForSource(AssetId sourceAssetId) const;
    std::optional<ArtifactManifest> BuildManifestForSource(
        AssetId sourceAssetId,
        const std::string& targetPlatform) const;

    const ArtifactDatabaseRecord* Find(
        AssetId sourceAssetId,
        const std::string& subAssetKey,
        const std::string& targetPlatform) const;
    std::vector<const ArtifactDatabaseRecord*> FindBySource(AssetId sourceAssetId) const;
    const NLS::Vector<ArtifactDatabaseRecord, NLS::Base::AllocationCategory::Engine>& GetRecords() const;
    void VisitRecords(const std::function<void(const ArtifactDatabaseRecord&)>& visitor) const;
    ArtifactDatabaseStats GetStats() const;
#if defined(NLS_ENABLE_TEST_HOOKS)
    size_t GetIndexRebuildCountForTesting() const;
    size_t GetIndexedSourceRecordCountForTesting(AssetId sourceAssetId) const;
    bool MutateRecordForTesting(
        AssetId sourceAssetId,
        const std::string& subAssetKey,
        const std::string& targetPlatform,
        const std::function<void(ArtifactDatabaseRecord&)>& mutator);
    size_t MutateRecordsForTesting(
        const std::function<bool(ArtifactDatabaseRecord&)>& mutator);
#endif

    bool Save(const std::filesystem::path& path) const;
    // Commits only if the LMDB snapshot has not changed since Load or Save.
    // The optional validator runs immediately before commit while the write
    // transaction is held; it must not access this ArtifactDB or invoke clients.
    bool SaveIfUnchanged(
        const std::filesystem::path& path,
        const std::function<bool(std::string&)>& validate = {}) const;
    /// @brief Commits all source and target pairs upserted by a cook, including nested imports.
    /// @param path LMDB directory belonging to the loaded snapshot.
    /// @param validate Input check run inside the write transaction before commit.
    /// @return True on commit. A failed transaction keeps the pending upserts for retry.
    /// @note Status-only changes and source removals are outside this publication.
    bool SaveUpsertsIfUnchanged(
        const std::filesystem::path& path,
        const std::function<bool(std::string&)>& validate) const;
    /// @brief Atomically replaces only the specified source and platform rows from a pending batch.
    /// @param path LMDB directory used to load this snapshot.
    /// @param manifests Staged manifests from this snapshot.
    /// @param validate Input check run inside the write transaction before commit.
    /// @return True when the snapshot was current and all selected changes committed.
    bool SaveSourcesIfUnchanged(
        const std::filesystem::path& path,
        const std::vector<ArtifactManifest>& manifests,
        const std::function<bool(std::string&)>& validate) const;
    // Cheap read-only check for a cached result that does not need a write.
    bool IsSnapshotCurrent(const std::filesystem::path& path) const;
    /// @brief Identifies the exact committed LMDB revision without retaining its records.
    /// @return Transaction number and database identity, both empty for an uncreated catalog.
    [[nodiscard]] std::pair<uint64_t, std::string> SnapshotRevision() const
    {
        return {m_snapshotRevision, m_snapshotIdentity};
    }
    bool Load(const std::filesystem::path& path);
    std::string GetLastError() const;
    ArtifactDatabaseSaveStatus GetLastSaveStatus() const;

private:
    void ClearLastError() const;
    bool Fail(std::string message) const;
    bool FailLmdb(std::string operation, int result) const;
    void RemoveSourceAndUpdateIndex(AssetId sourceAssetId);
    void RemoveSourceTargetAndUpdateIndex(AssetId sourceAssetId, const std::string& targetPlatform);
    void RemoveRecordAt(size_t index);
    void AddRecord(ArtifactDatabaseRecord record);
    void RebuildIndex();
    bool SaveImpl(
        const std::filesystem::path& path,
        bool requireUnchanged,
        const std::function<bool(std::string&)>& validate,
        const ImportedAssetDB* changes = nullptr) const;
    static std::string MakeKey(
        AssetId sourceAssetId,
        const std::string& subAssetKey,
        const std::string& targetPlatform);

    NLS::Vector<ArtifactDatabaseRecord, NLS::Base::AllocationCategory::Engine> m_records;
    NLS::Map<std::string, ManifestHeader, NLS::Base::AllocationCategory::Engine> m_manifestHeadersBySourceTarget;
    NLS::Map<std::string, NLS::Vector<AssetDependencyRecord, NLS::Base::AllocationCategory::Engine>, NLS::Base::AllocationCategory::Engine> m_dependenciesBySourceTarget;
    NLS::Map<std::string, size_t, NLS::Base::AllocationCategory::Engine> m_indexByKey;
    NLS::Map<AssetId, NLS::Vector<size_t, NLS::Base::AllocationCategory::Engine>, NLS::Base::AllocationCategory::Engine> m_indicesBySourceAssetId;
    size_t m_indexRebuildCountForTesting = 0u;
    mutable std::string m_lastError;
    mutable ArtifactDatabaseSaveStatus m_lastSaveStatus = ArtifactDatabaseSaveStatus::Succeeded;
    mutable uint64_t m_snapshotRevision = 0u;
    mutable std::string m_snapshotPath;
    mutable std::string m_snapshotIdentity;
};

#if defined(NLS_ENABLE_TEST_HOOKS)
NLS_CORE_API void ResetArtifactDatabaseSaveAttemptCountForTesting();
NLS_CORE_API size_t GetArtifactDatabaseSaveAttemptCountForTesting();
NLS_CORE_API void SetArtifactDatabaseFailNextSaveForTesting(bool fail);
NLS_CORE_API void SetArtifactDatabaseFailSaveAttemptForTesting(size_t attempt);
// Runs once immediately before a conditional save validates its inputs.
NLS_CORE_API void SetArtifactDatabaseBeforeCommitForTesting(std::function<void()> callback);
#endif
}
