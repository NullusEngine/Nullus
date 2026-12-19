#pragma once

#include "Assets/ArtifactWriter.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetReference.h"
#include "Assets/AssetTypeRegistry.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace NLS::Core
{
class ImportedAssetDB;

/// @brief Severity reported by an asset compiler.
enum class CookSeverity
{
    Info,
    Warning,
    Error
};

/// @brief Progress points used for cancellation and publication checks.
enum class CookAssetStage
{
    InputsCaptured,
    BeforeArtifactWrite,
    AfterArtifactWrite
};

/// @brief Diagnostic attached to one source or compilation stage.
struct CookDiagnostic
{
    CookSeverity severity = CookSeverity::Info;
    std::string code;
    std::string message;
    std::string path;
};

/// @brief Platform and encoding settings for the generated artifacts.
struct CookTarget
{
    std::string platform = "windows";
    std::string architecture = "x64";
    std::string graphicsBackend = "dx12";
    std::string artifactPlatform = "win64";
    std::string shaderTarget = "dxil";
    std::string textureFormatPolicy = "target-native";
    uint32_t maxTextureSize = 0u;
};

/// @brief Mounts, target capabilities and callbacks used throughout one import.
struct CookOptions
{
    std::filesystem::path projectRoot;
    std::filesystem::path assetsRoot;
    std::filesystem::path engineAssetsRoot;
    std::filesystem::path artifactDatabasePath;
    std::filesystem::path artifactRoot;
    std::filesystem::path stagingRoot;
    CookTarget target;
    bool force = false;
    bool cookUnreferenced = true;
    // Optional override for the profile texture resolution cap.
    uint32_t maxTextureSize = 0u;
    // Optional case-insensitive substring filter for targeted bake runs.
    std::string pathFilter;
    /// A worker supplies an empty token for discovery or the exact revision to resume.
    std::optional<std::string> modelContinuation;
    std::atomic_bool* cancel = nullptr;
    std::function<void(const std::string& assetPath, size_t completed, size_t total)> progress;
    std::function<void(const std::filesystem::path&, CookAssetStage)> assetProgress;
};

/// @brief Captured source and metadata revisions that the publisher must validate.
struct CookAssetOutcome
{
    std::string assetPath;
    std::string artifactPath;
    std::string subAssetKey;
    // Exact source revision compiled for the eventual ArtifactDB commit.
    NLS::Core::AssetMeta inputMeta;
    std::string sourceContentHash;
    std::string metaContentHash;
    bool metaIsFile = true;
    bool succeeded = false;
    bool skipped = false;
    bool unsupported = false;
    std::string error;
};

/// @brief Selected artifact route and primary object identity.
struct AssetTypeInfo
{
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    std::string codecId;
    std::string loaderId;
    std::string importerId;
    std::string subAssetKey;
};

/// @brief Borrowed inputs and database view valid for a single compiler invocation.
struct AssetCompileRequest
{
    const CookOptions& options;
    NLS::Core::ImportedAssetDB& database;
    const NLS::Core::AssetMeta& meta;
    const std::filesystem::path& source;
    const NLS::Core::AssetTypeDescriptor& descriptor;
    const AssetTypeInfo& typeInfo;
    const std::string& sourceRelative;
    const std::string& metaRelative;
    const std::string& sourceHash;
    const std::string& metaHash;
    uint32_t importerVersion;
    std::span<const uint8_t> sourceSnapshot;
    /// @brief Borrowed matching manifest for a distance-field-only rebuild, valid through the compile callback.
    const ArtifactManifest* incrementalBase = nullptr;
};

/// @brief Unpublished model inputs needed before artifact construction can proceed.
struct CookDependencyPlan
{
    std::string revision;
    std::vector<AssetId> sources;
};

/// @brief Payloads, references and dependencies produced by a source compiler.
struct CanonicalAssetResult
{
    bool incrementalModel = false;
    CookDependencyPlan pending;
    std::string error;
    std::string primarySubAssetKey;
    std::vector<std::string> removedSubAssets;
    std::vector<NLS::Core::ImportedObjectIdentity> objectIdentities;
    std::vector<uint8_t> payload;
    std::vector<NLS::Core::ArtifactPayload> artifacts;
    std::vector<NLS::Core::ArtifactPayload> siblingArtifacts;
    std::vector<NLS::Core::AssetReference> references;
    std::vector<NLS::Core::AssetDependencyRecord> dependencies;
    std::vector<NLS::Core::AssetDependencyRecord> siblingDependencies;
    std::vector<CookDiagnostic> diagnostics;
};
} // namespace NLS::Core
