#pragma once

#include "Assets/AssetMeta.h"
#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace NLS::Core
{
/// @brief Reuses file hashes from the source catalog and verifies concurrent changes.
class HashDB
{
public:
    /// @brief Stored hash and the native filesystem timestamp at which it was computed.
    struct Row
    {
        std::string hash;
        int64_t mtime = 0;

        /// @brief Reads an existing hash row.
        /// @param bytes Tab-separated content hash and modification time.
        /// @return A reusable row, or no result for malformed cache data.
        static std::optional<Row> Parse(std::string_view bytes);

        /// @brief Encodes a row in the source catalog's existing format.
        /// @return Stored bytes.
        [[nodiscard]] std::string Encode() const;
    };

    /// @brief One source and its sidecar, populated by the scanner before writing the catalog.
    struct DirEntry
    {
        std::filesystem::path absolutePath;
        std::filesystem::path metaPath;
        std::string key;
        int64_t mtime = 0;
        int64_t metaMtime = 0;
        bool metaExists = false;
        std::optional<AssetMeta> loadedMeta;
        std::optional<Row> sourceHash;
        std::optional<Row> metaHash;
        std::filesystem::path root;
        bool readOnly = false;
        std::string identityNamespace;
    };

    using Rows = std::unordered_map<std::string, Row>;
    using ProgressCallback = std::function<void(size_t completedEntries, size_t totalEntries)>;

    /// @brief Reads the native modification timestamp.
    /// @param path Source or metadata file.
    /// @return Filesystem ticks, or zero for an unavailable file.
    static int64_t FileMtimeTicks(const std::filesystem::path& path);

    /// @brief Checks a file's timestamp before accepting its cached or newly computed hash.
    /// @param cached Rows from the active source transaction.
    /// @param path Physical file path.
    /// @param stamp Timestamp captured during enumeration.
    /// @return Stable content hash, or no value when reading fails or changes persist.
    std::optional<Row> StableHash(const Rows& cached, const std::filesystem::path& path, int64_t stamp);

    /// @brief Hashes disjoint directory entries without sharing an LMDB transaction with worker threads.
    /// @param cached Immutable rows for this refresh.
    /// @param entries Enumerated sources with writable hash slots.
    /// @param progress Optional callback after each entry is hashed.
    /// @note The callback may run on the calling thread or a hashing worker thread and must not throw.
    void HashEntries(
        const Rows& cached,
        std::span<DirEntry> entries,
        const ProgressCallback& progress = {});

    /// @brief Reports actual content reads since opening the source catalog.
    /// @return Number of calculations, excluding timestamp hits.
    [[nodiscard]] size_t Calculations() const { return m_calculations.load(std::memory_order_relaxed); }

#if defined(NLS_ENABLE_TEST_HOOKS)
    /// @brief Installs an observer between content reading and the timestamp recheck.
    /// @param callback Concurrent observer called for recomputed files.
    void SetAfterHash(std::function<void(const std::filesystem::path&)> callback) { m_afterHash = std::move(callback); }
#endif

private:
    std::atomic<size_t> m_calculations{0};
#if defined(NLS_ENABLE_TEST_HOOKS)
    std::function<void(const std::filesystem::path&)> m_afterHash;
#endif
};
} // namespace NLS::Core
