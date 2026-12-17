#pragma once

#include "Assets/ImportedAssetDB.h"

#include <mutex>

namespace NLS::Core
{
// Source-scoped LMDB operations. Other sources and target platforms are read
// and modified by their own transactions, never replaced by an old snapshot.
NLS_CORE_API std::optional<ArtifactManifest> ReadArtifactDatabaseManifest(
    const std::filesystem::path& path, AssetId sourceAssetId, const std::string& targetPlatform,
    std::string* error = nullptr);
// The optional validator runs immediately before commit with the write
// transaction held. It must not access this ArtifactDB or invoke clients.
NLS_CORE_API bool WriteArtifactDatabaseManifest(
    const std::filesystem::path& path, const ArtifactManifest& manifest,
    const std::string& sourcePath, ArtifactRecordStatus status,
    const ArtifactManifest* expectedPrevious = nullptr, std::string* error = nullptr,
    const std::function<bool(std::string&)>& validate = {});

/// @brief Encodes a single manifest using the database's header, dependency and record codecs.
/// @param manifest Complete source publication to transmit.
/// @return Ordered rows, or an empty vector for invalid content storage references.
NLS_CORE_API std::vector<std::string> EncodeArtifactManifestRows(const ArtifactManifest& manifest);

/// @brief Validates and decodes manifest rows received from a worker.
/// @param rows Header, source dependencies and sub-asset records for one target.
/// @return Complete manifest when all identities and counts agree.
NLS_CORE_API std::optional<ArtifactManifest> DecodeArtifactManifestRows(const std::vector<std::string>& rows);

// Canonical ArtifactDB location for a project root.
NLS_CORE_API std::filesystem::path ArtifactDatabasePathForProject(const std::filesystem::path& projectRoot);

// Process-wide mutex serializing access to one ArtifactDB path. The registry
// only ever grows (one entry per distinct database path in the process).
NLS_CORE_API std::mutex& ArtifactDatabasePathMutex(const std::filesystem::path& databasePath);

// Identity stamp of the data.mdb file (volume/file-id + size + timestamps),
// for cache keys that must notice commits whose mtime turns out unchanged.
NLS_CORE_API std::string ArtifactDatabaseDataFileStamp(const std::filesystem::path& databasePath);

// Authoritative single-source read from a project's ArtifactDB under the
// per-path mutex. The convenience entry point the editor's former manifest
// utils forwarded to.
NLS_CORE_API std::optional<ArtifactManifest> ReadProjectArtifactManifest(
    const std::filesystem::path& projectRoot, AssetId sourceAssetId,
    const std::string& targetPlatform = "editor");
}
