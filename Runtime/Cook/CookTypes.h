#pragma once

#include "CookDef.h"

#include "Assets/AssetCompileRequest.h"
#include "Guid.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace NLS::Core
{
class ImportedAssetDB;
struct ArtifactManifest;
}

namespace NLS::Cook
{
using NLS::Core::CookAssetStage;
using NLS::Core::CookDiagnostic;
using NLS::Core::CookOptions;
using NLS::Core::CookSeverity;
using NLS::Core::CookTarget;

using NLS::Core::CookAssetOutcome;

struct NLS_COOK_API CookSummary
{
    size_t total = 0u;
    size_t cooked = 0u;
    size_t skipped = 0u;
    size_t unsupported = 0u;
    size_t failed = 0u;
    std::vector<CookDiagnostic> diagnostics;
    std::vector<CookAssetOutcome> assets;

    Core::CookDependencyPlan pending;

    bool Succeeded() const { return failed == 0u && pending.sources.empty(); }
    size_t ErrorCount() const;
    size_t WarningCount() const;
    void AddDiagnostic(CookSeverity severity, std::string code, std::string message, std::string path = {});
    std::string FormatSummary() const;
};

// Shared, headless asset compilation used by the editor and NullusBuild.
class NLS_COOK_API AssetCompiler
{
public:
    /// @brief Returns the current compiler and reflection revisions for a cache key.
    /// @param source Source path used for importer selection.
    /// @return A stable revision suffix, empty for sources without a shared compiler.
    static std::string CookRevisionKey(const std::filesystem::path& source);

    /// @brief Checks shared compiler and reflection revisions without reading source files.
    /// @param manifest Published source dependencies.
    /// @param source Source path used to select the importer.
    /// @return True for matching revisions or a manifest outside the shared cook pipeline.
    static bool ArePublishedCookRevisionsCurrent(const Core::ArtifactManifest& manifest, const std::filesystem::path& source);

    /// @brief Checks hashes of referenced artifacts against a committed catalog without reading source files.
    /// @param manifest Owner and its source-wide and per-artifact dependencies.
    /// @param database Catalog containing the build inputs for the target platform.
    /// @return True if every recorded build input still resolves to the same content.
    static bool AreArtifactBuildInputsCurrent(const Core::ArtifactManifest& manifest, const Core::ImportedAssetDB& database);

    static CookSummary CookProject(const CookOptions& options);
    static CookSummary CookAssets(
        const CookOptions& options,
        const std::vector<std::filesystem::path>& assetPaths);

    // Compile against the caller's ArtifactDB transaction. The caller commits
    // the updated index after a successful result.
    static CookSummary CookAsset(
        const CookOptions& options,
        const std::filesystem::path& source,
        const NLS::Core::AssetMeta& meta,
        NLS::Core::ImportedAssetDB& database,
        bool metaIsFile = true);

    /// @brief Checks whether a registered importer accepts the source.
    /// @param type Declared source type.
    /// @param source Optional filename for importer selection.
    /// @return True if a shared compiler is available for this input.
    static bool IsSupportedAssetType(const NLS::Core::AssetTypeId& type, const std::filesystem::path& source = {});
    /// @brief Computes the import order for the selected filename and type.
    /// @param type Source type descriptor identity.
    /// @param source Source path used for importer filtering.
    /// @return Lower orders are processed first.
    static int GetCookPriority(const NLS::Core::AssetTypeId& type, const std::filesystem::path& source = {});

    /// @brief Checks source, importer, platform and dependency versions for a cooked manifest.
    /// @param options Target and mount settings.
    /// @param source Absolute source file path.
    /// @param meta Published source metadata.
    /// @param manifest Imported artifacts and dependency records.
    /// @param database Pinned input catalog, or null to load it as needed.
    /// @param ignoreDistanceFields Skip derived distance-field completeness checks for model previews.
    /// @param requireArtifactFiles Verify the presence of referenced artifact files as well as their catalog hashes.
    /// @param scannedHashes SHA-256 values from the current source scan, valid only for that refresh.
    /// @return Currentness or no result for a manifest published by a source editor.
    static std::optional<bool> AreCookedInputsCurrent(
        const CookOptions& options,
        const std::filesystem::path& source,
        const NLS::Core::AssetMeta& meta,
        const NLS::Core::ArtifactManifest& manifest,
        const NLS::Core::ImportedAssetDB* database = nullptr,
        bool ignoreDistanceFields = false,
        bool requireArtifactFiles = true,
        const std::unordered_map<std::filesystem::path, std::string>* scannedHashes = nullptr);

    // Recheck a successful compile against the same in-memory database that
    // will be committed. This does not open ArtifactDB or construct resources.
    static bool ValidatePublicationInputs(
        const CookOptions& options,
        const std::filesystem::path& source,
        const CookAssetOutcome& outcome,
        NLS::Core::ImportedAssetDB& database,
        std::string& error);

    // Cached-result probe used by the packaging pipeline: returns the cooked
    // primary artifact path for an asset when the ArtifactDB already holds an
    // up-to-date record for the requested target.
    static std::optional<std::string> FindUpToDatePrimaryArtifact(
        const std::filesystem::path& artifactDatabasePath,
        NLS::Core::AssetId assetId,
        const std::string& targetPlatform);
};

// Engine-bundled assets live beside the executable instead of inside a
// project. They are addressed with the same virtual paths materials use
// (Assets/Engine/...), and receive stable identities so a cold build can
// publish and reference them without an editor-side .meta file.
NLS_COOK_API NLS::Guid MakeEngineAssetGuid(std::string_view virtualPath);
NLS_COOK_API bool IsEngineVirtualAssetPath(std::string_view virtualPath);
// Project overrides retain their .meta identity; mounted engine assets use
// the deterministic virtual-path identity.
NLS_COOK_API std::optional<NLS::Guid> ResolveEngineAssetGuid(
    const CookOptions& options, std::string_view virtualPath);
} // namespace NLS::Cook
