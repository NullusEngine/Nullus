#pragma once

#include "Assets/AssetId.h"
#include "CoreDef.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Core
{
enum class ArtifactType
{
    Unknown,
    Model,
    Mesh,
    Material,
    Texture,
    Skeleton,
    Skin,
    AnimationClip,
    MorphTarget,
    Prefab,
    Scene,
    Shader,
    Audio,
    VisualTreeAsset,
    UIStyleSheet,
    Font,
    LocalizationTable,
    VfxSystem,
    VfxScript,
    VfxEmitter,
    MeshDistanceField,
    SkeletalMesh,
    AnimationGraph,
    BlendSpace,
    BoneMask,
    InputActions,
    InputProfile,
    Sprite,
    ECSScene,
    ECSPrefab,
    PhysicsMaterial,
    CollisionMesh,
    PhysicsShape,
    MeshDistanceFieldSource,
    Structured,
    Count
};

// The artifact envelope contract is shared by writers, runtime readers and
// package validation. These values are stable schema identities, not C++ type
// names or registration-order values.
NLS_CORE_API const char* ArtifactSchemaName(ArtifactType type);
NLS_CORE_API uint32_t ArtifactSchemaVersion(ArtifactType type);

enum class AssetDependencyKind
{
    SourceFileHash,
    SourceAssetGuid,
    ImportedArtifact,
    PathToGuidMapping,
    BuildTarget,
    ImporterVersion,
    PostprocessorVersion,
    PrefabBase,
    NestedPrefab,
    PrefabOverrideTarget,
    RuntimeComponentCapability,
    RawPackageFile,
    PrefabValidation,
    ArtifactBuildInput,
    LocalArtifactReference
};

/// @brief Whether a dependency record kind denotes a reference to another
/// asset (as opposed to a hash, version, or build-target stamp).
/// @param kind Dependency record kind.
/// @return True for asset-reference kinds.
NLS_CORE_API bool IsAssetDependencyReferenceKind(AssetDependencyKind kind);

struct AssetDependencyRecord
{
    AssetDependencyKind kind = AssetDependencyKind::SourceFileHash;
    std::string value;
    std::string hashOrVersion;

    friend bool operator==(const AssetDependencyRecord&, const AssetDependencyRecord&) = default;
};

struct ImportedArtifact
{
    AssetId sourceAssetId;
    std::string subAssetKey;
    ArtifactType artifactType = ArtifactType::Unknown;
    std::string loaderId;
    std::string targetPlatform;
    std::string artifactPath;
    std::string contentHash;
    std::string displayName;
    std::string codecId;
    // Only dependencies specific to this artifact; source-wide dependencies
    // remain on ArtifactManifest. Missing metadata requires a rebuild.
    std::optional<std::vector<AssetDependencyRecord>> dependencies = std::vector<AssetDependencyRecord>{};
    friend bool operator==(const ImportedArtifact&, const ImportedArtifact&) = default;
};

// Build-side history for imported objects. Scene nodes can own stable local
// object identities even when they do not publish individual artifacts.
struct ImportedObjectIdentity
{
    std::string kind;
    std::string key;
    std::string sourceId;
    std::string path;
    std::string name;
    std::string fingerprint;
    bool retired = false;
    friend bool operator==(const ImportedObjectIdentity&, const ImportedObjectIdentity&) = default;
};

struct NLS_CORE_API ArtifactManifest
{
    AssetId sourceAssetId;
    std::string importerId;
    uint32_t importerVersion = 1u;
    std::string targetPlatform;
    std::string primarySubAssetKey;
    std::vector<ImportedArtifact> subAssets;
    std::vector<AssetDependencyRecord> dependencies;
    // Retired keys across all successful imports of this source and variant.
    std::vector<std::string> removedSubAssets;
    std::vector<ImportedObjectIdentity> objectIdentities;
    std::string sourcePath;

    friend bool operator==(const ArtifactManifest&, const ArtifactManifest&) = default;

    const ImportedArtifact* FindPrimaryArtifact() const;
    const ImportedArtifact* FindSubAsset(const std::string& subAssetKey) const;
    [[nodiscard]] bool IsRemovedSubAsset(const std::string& subAssetKey) const;
    [[nodiscard]] bool HasCompleteArtifactDependencies() const;
};

// Streaming SHA-256 used by artifact storage names and the .npak container.
// The implementation prefers the platform crypto provider and falls back to
// the portable rounds, so digests are identical on every host.
class NLS_CORE_API Sha256Hasher
{
public:
    Sha256Hasher();
    ~Sha256Hasher();
    Sha256Hasher(const Sha256Hasher&) = delete;
    Sha256Hasher& operator=(const Sha256Hasher&) = delete;
    Sha256Hasher(Sha256Hasher&&) noexcept;
    Sha256Hasher& operator=(Sha256Hasher&&) noexcept;

    bool Update(const uint8_t* bytes, size_t byteCount);
    std::array<uint8_t, 32u> Finalize();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

NLS_CORE_API std::array<uint8_t, 32u> ComputeSha256(const uint8_t* bytes, size_t byteCount);
NLS_CORE_API std::string ToHexString(const std::array<uint8_t, 32u>& bytes);

NLS_CORE_API bool IsContentStorageArtifactPath(const std::string& artifactPath);
NLS_CORE_API std::string TryMakePortableContentArtifactPath(const std::string& artifactPath);
NLS_CORE_API bool IsArtifactStorageFileName(const std::string& fileName);
NLS_CORE_API std::filesystem::path BuildArtifactStorageRelativePath(std::string_view storageFileName);
NLS_CORE_API std::string BuildArtifactStorageFileName(std::string_view storageKey);
/**
 * @brief Builds an artifact filename from a leading portion of the storage key digest.
 * @param storageKey Text to hash.
 * @param hexCharacterCount Number of leading SHA-256 hexadecimal characters to return, from 1 to 64.
 * @return The shortened digest, or an empty string when the requested length is invalid.
 */
NLS_CORE_API std::string BuildArtifactStorageFileName(
    std::string_view storageKey,
    size_t hexCharacterCount);
NLS_CORE_API std::string BuildArtifactStorageFileName(const uint8_t* bytes, size_t byteCount);
NLS_CORE_API std::string BuildArtifactStorageFileNameFromFile(const std::filesystem::path& path);
NLS_CORE_API void ClearRuntimeArtifactAuthorization();
NLS_CORE_API void RegisterRuntimeAuthorizedArtifactPath(const std::string& artifactPath);
NLS_CORE_API void SetRuntimeArtifactAuthorizationEnabled(bool enabled);
NLS_CORE_API bool IsRuntimeArtifactAuthorizationEnabled();
NLS_CORE_API bool IsRuntimeArtifactPathAuthorized(const std::string& artifactPath);
}
