#pragma once

#include "CoreDef.h"
#include "Assets/AssetDiagnostics.h"
#include "Assets/AssetId.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetPath.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

struct MDB_txn;

namespace NLS::Core
{
/// @brief Asset identity and import settings for one mounted source.
struct NLS_CORE_API SourceAssetRecord
{
    AssetId id;
    std::filesystem::path absolutePath;
    std::filesystem::path relativePath;
    std::filesystem::path metaPath;
    std::string importerId = "unknown";
    uint32_t importerVersion = 1u;
    AssetType assetType = AssetType::Unknown;
    AssetTypeId assetTypeId{"unknown"};
    bool readOnly = false;
    friend bool operator==(const SourceAssetRecord&, const SourceAssetRecord&) = default;
};

/// @brief A physical source mount with its identity policy.
struct NLS_CORE_API SourceAssetRoot
{
    std::filesystem::path path;
    bool readOnly = false;
    std::string identityNamespace;
};

/// @brief Reports completed source entries during an asset catalog refresh.
using SourceAssetScanProgressCallback = std::function<void(size_t completedEntries, size_t totalEntries)>;

/// @brief Source catalog row and its content hashes.
struct SourceAssetDBRecord
{
    SourceAssetRecord record;
    std::string assetHash;
    std::string metaFileHash;
    friend bool operator==(const SourceAssetDBRecord&, const SourceAssetDBRecord&) = default;
};

struct SourceAssetChanges
{
    std::vector<std::filesystem::path> added;
    std::vector<std::filesystem::path> changed;
    std::vector<std::filesystem::path> removed;
};

/// @brief Committed catalog view and changes from one refresh.
struct NLS_CORE_API SourceAssetDBRefreshResult
{
    bool ok = false;
    SourceAssetChanges changes;
    uint64_t refreshVersion = 0;
    AssetDiagnostics diagnostics;
    std::vector<SourceAssetDBRecord> records;

    /// @brief Finds a source by identity in the committed view.
    /// @param id Asset identity.
    /// @return The source record, or null when absent.
    [[nodiscard]] const SourceAssetRecord* FindById(AssetId id) const;

    /// @brief Finds a source by physical path in the committed view.
    /// @param path Physical source path.
    /// @return The source record, or null when absent.
    [[nodiscard]] const SourceAssetRecord* FindByPath(const std::filesystem::path& path) const;

    /// @brief Keeps previously visible sources and the paths requested by a targeted refresh.
    /// @param previous Catalog view before refreshing.
    /// @param paths Physical source paths requested by the caller.
    void SelectRefreshedPaths(
        const SourceAssetDBRefreshResult& previous,
        std::span<const std::filesystem::path> paths);

private:
    friend class SourceAssetDB;
    /// @brief Rebuilds both lookup tables after replacing catalog rows.
    void RebuildIndexes();

    std::unordered_map<AssetId, size_t> m_indexById;
    std::unordered_map<std::string, size_t> m_indexByPath;
};

// Persistent source-asset catalog: path<->GUID maps, per-file content hashes with mtime
// reuse, deleted-path retention, and a refresh generation counter, all in one LMDB
// environment.
// Refresh runs as a single write transaction; .meta sidecar writes are
// deferred until after commit so a failed transaction cannot leave meta
// files describing GUIDs the database does not know.
class NLS_CORE_API SourceAssetDB
{
    struct Impl;

public:
    class NLS_CORE_API ReadTxn
    {
    public:
        explicit ReadTxn(const SourceAssetDB* database);
        ~ReadTxn();
        ReadTxn(const ReadTxn&) = delete;
        ReadTxn& operator=(const ReadTxn&) = delete;

        [[nodiscard]] std::optional<AssetId> GetGUID(const std::filesystem::path& path) const;
        [[nodiscard]] std::optional<std::filesystem::path> GetPath(const AssetId& guid) const;
        [[nodiscard]] std::optional<SourceAssetDBRecord> GetRecord(const std::filesystem::path& path) const;
        [[nodiscard]] std::optional<SourceAssetDBRecord> GetRecordByGUID(const AssetId& guid) const;
        [[nodiscard]] std::optional<std::string> GetAssetHash(const std::filesystem::path& path) const;
        /// @brief Reads a scanned SHA-256 only when the file still matches the scan timestamp.
        /// @param path Physical source or dependency path.
        /// @return The scan hash, or no value for a changed, missing or untracked file.
        [[nodiscard]] std::optional<std::string> GetCurrentFileHash(const std::filesystem::path& path) const;
        [[nodiscard]] std::optional<std::string> GetMetaFileHash(const std::filesystem::path& path) const;
        [[nodiscard]] std::optional<std::filesystem::path> GetPathForDeleted(const AssetId& guid) const;
        [[nodiscard]] std::optional<AssetId> GetGUIDForDeleted(const std::filesystem::path& path) const;
        [[nodiscard]] bool FileExists(const std::filesystem::path& path) const;
        [[nodiscard]] std::vector<SourceAssetDBRecord> GetAllRecords() const;

    private:
        std::shared_ptr<Impl> m_impl;
        MDB_txn* m_txn = nullptr;
    };

    SourceAssetDB();
    ~SourceAssetDB();
    SourceAssetDB(const SourceAssetDB&) = delete;
    SourceAssetDB& operator=(const SourceAssetDB&) = delete;

    /// @brief Opens the source catalog and verifies the stored format.
    /// @param environmentDirectory LMDB directory for the mounted project.
    /// @param error Optional diagnostic when opening fails.
    /// @param readOnly Open an existing catalog without initializing tables or allowing scans.
    /// @return True when the catalog is available.
    bool Open(const std::filesystem::path& environmentDirectory, std::string* error = nullptr, bool readOnly = false);
    void Close();
    // Closes the environment handle without marking the database user-closed;
    // the next operation reopens it lazily. Must not be called while a
    // ReadTxn is alive.
    void CloseEnvironment();
    [[nodiscard]] bool IsOpen() const;
    // True when the database can be (re)opened without calling Open again:
    // the environment auto-closes after each Refresh and reopens lazily.
    [[nodiscard]] bool IsAvailable() const;

    [[nodiscard]] ReadTxn Read() const;
    [[nodiscard]] uint64_t RefreshVersion();

    /// @brief Refreshes all mounted sources or only the requested physical paths.
    /// @param roots Ordered source mounts sharing this database.
    /// @param paths Paths to inspect. An empty span requests a full scan.
    /// @param progress Optional callback after each source entry is hashed.
    /// @return Catalog and diagnostics for this refresh.
    /// @note The callback may run on the calling thread or a hashing worker thread and must not throw.
    SourceAssetDBRefreshResult Refresh(
        std::span<const SourceAssetRoot> roots,
        std::span<const std::filesystem::path> paths = {},
        const SourceAssetScanProgressCallback& progress = {});
    SourceAssetDBRefreshResult Refresh(std::span<const std::filesystem::path> roots, bool readOnly = false);

    [[nodiscard]] const AssetDiagnostics& GetDiagnostics() const;
    // Number of file-content hashes computed since Open (reused mtime-equal
    // rows do not count). Used by tests to check hash reuse accounting.
    [[nodiscard]] size_t HashCalculationsForTesting() const;
#if defined(NLS_ENABLE_TEST_HOOKS)
    /// @brief Installs a per-database callback between content hashing and the timestamp recheck.
    /// @param callback Thread-safe callback. An exception simulates an I/O failure.
    void SetAfterHashForTesting(std::function<void(const std::filesystem::path&)> callback);
#endif

private:
    struct Impl;
    static bool EnsureEnvOpen(Impl& impl);
    static void CloseEnvHandle(Impl& impl);
    std::shared_ptr<Impl> m_impl;
};
}
