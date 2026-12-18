#pragma once

#include "Assets/SourceAssetDB.h"

namespace NLS::Core
{
/// @brief Serializes catalog refreshes and combines pending scans with identical mounts.
class NLS_CORE_API SourceAssetScanner
{
public:
    /// @brief Starts the scan thread.
    SourceAssetScanner();

    /// @brief Drains pending requests before joining the scan thread.
    ~SourceAssetScanner();

    /// @brief Refreshes mounted sources and waits for a committed, current catalog.
    /// @param directory SourceAssetDB environment directory.
    /// @param roots Ordered mounts, including read-only and identity settings.
    /// @param paths Physical source paths. An empty span requests a full scan.
    /// @return Committed view and diagnostics for the consolidated scan.
    [[nodiscard]] SourceAssetDBRefreshResult RefreshAndWait(
        const std::filesystem::path& directory,
        std::span<const SourceAssetRoot> roots,
        std::span<const std::filesystem::path> paths = {});

    /// @brief Checks the committed catalog version between import phases.
    /// @param directory SourceAssetDB directory scanned previously.
    /// @param version Expected generation returned by RefreshAndWait.
    /// @return True when the same generation is still available.
    [[nodiscard]] bool IsCurrent(const std::filesystem::path& directory, uint64_t version) const;

    /// @brief Collects reusable source hashes in one read-only catalog transaction.
    /// @param directory Source catalog shared with the scanner.
    /// @param paths Physical input files to check against the committed scan.
    /// @return SHA-256 values keyed by normalized path, excluding files requiring a fresh hash.
    [[nodiscard]] std::unordered_map<std::filesystem::path, std::string> ReadCurrentHashes(
        const std::filesystem::path& directory,
        std::span<const std::filesystem::path> paths) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace NLS::Core
