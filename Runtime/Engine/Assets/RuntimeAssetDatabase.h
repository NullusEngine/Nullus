#pragma once

#include "Assets/ArtifactManifest.h"
#include "Assets/AssetReference.h"
#include "Assets/ImportDiagnostics.h"
#include "EngineDef.h"
#include "Containers/Map.h"
#include "Containers/Vector.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace NLS::Engine
{
class PersistentManager;
class PathNamePersistentManager;
struct ObjectIdentifier;

/// @brief First runtime manifest using serialized file names instead of source identities.
inline constexpr uint32_t kPathNameManifestVersion = 2u;

struct RuntimeAssetRef
{
    NLS::Core::AssetId assetId;
    std::string subAssetKey;
    std::string filePath;
    int64_t localIdentifierInFile = 0;

    friend bool operator==(const RuntimeAssetRef& lhs, const RuntimeAssetRef& rhs) = default;
};

struct RuntimeAssetRefHash
{
    size_t operator()(const RuntimeAssetRef& reference) const noexcept
    {
        size_t hash = std::hash<NLS::Core::AssetId>{}(reference.assetId);
        hash ^= std::hash<std::string>{}(reference.subAssetKey) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
        if (!reference.filePath.empty())
        {
            hash ^= std::hash<std::string>{}(reference.filePath) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
            hash ^= std::hash<int64_t>{}(reference.localIdentifierInFile) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
        }
        return hash;
    }
};

struct RuntimeAssetLocalIdentifier
{
    NLS::Core::AssetId assetId;
    int64_t localIdentifierInFile = 0;

    friend bool operator==(const RuntimeAssetLocalIdentifier& lhs, const RuntimeAssetLocalIdentifier& rhs) = default;
};

struct RuntimeAssetLocalIdentifierHash
{
    size_t operator()(const RuntimeAssetLocalIdentifier& reference) const noexcept
    {
        size_t hash = std::hash<NLS::Core::AssetId>{}(reference.assetId);
        hash ^= std::hash<int64_t>{}(reference.localIdentifierInFile) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
        return hash;
    }
};

struct RuntimeAssetManifestEntry
{
    NLS::Core::AssetId assetId;
    std::string subAssetKey;
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    std::string loaderId;
    std::string artifactPath;
    std::string contentHash;
    std::vector<RuntimeAssetRef> dependencies;
    std::string codecId;
    bool primary = false;
    // Canonical project-relative source name used for authored references and path-based runtime requests.
    std::string sourcePath;
    std::string filePath;
    int64_t localIdentifierInFile = 0;

    /// @brief Builds the identity for the publication that owns this object.
    /// @return A development GUID key or a packaged file reference.
    [[nodiscard]] RuntimeAssetRef Reference() const
    {
        if (!filePath.empty())
            return {{}, {}, filePath, localIdentifierInFile};
        return {assetId, subAssetKey};
    }
};

struct RuntimePrefabManifestEntry
{
    RuntimeAssetRef prefab;
    std::string graphArtifactPath;
    std::vector<RuntimeAssetRef> dependencies;
};

struct RuntimeAssetPackEntry
{
    RuntimeAssetRef reference;
    NLS::Core::ArtifactType artifactType = NLS::Core::ArtifactType::Unknown;
    std::string loaderId;
    std::string artifactPath;
    std::string contentHash;
    std::vector<RuntimeAssetRef> dependencies;
    std::string codecId;
};

struct RuntimeAssetPack
{
    std::string packName;
    std::string packVariant;
    std::vector<RuntimeAssetPackEntry> entries;
};

/// @brief Objects needed by a root, ordered with dependencies before their consumers.
struct PreloadData
{
    RuntimeAssetRef root;
    std::vector<RuntimeAssetRef> objects;
};

struct NLS_ENGINE_API RuntimeAssetManifest
{
    uint32_t schemaVersion = 1u;
    std::string targetPlatform;
    std::vector<RuntimeAssetRef> roots;
    std::vector<RuntimeAssetManifestEntry> entries;
    std::vector<RuntimePrefabManifestEntry> prefabEntries;
    std::vector<RuntimeAssetPack> assetPacks;
    std::vector<PreloadData> preloadData;
};

struct AssetPackBuildInput
{
    std::string packName;
    std::string packVariant;
    RuntimeAssetRef root;
};

class NLS_ENGINE_API RuntimeAssetDatabase
{
public:
    /// @brief Creates an empty development asset publication.
    RuntimeAssetDatabase();
    /// @brief Indexes a published runtime manifest.
    /// @param manifest Immutable runtime metadata for this snapshot.
    explicit RuntimeAssetDatabase(RuntimeAssetManifest manifest);

    /// @brief Installs this snapshot's identity manager after adoption by the host.
    void Activate() const;
    /// @brief Releases this publication when it is still active.
    void Deactivate() const;

    /// @brief Accesses the serialized file reader of a path-based player publication.
    /// @return Reader retained by this database, or null for a GUID publication.
    [[nodiscard]] const PathNamePersistentManager* PlayerFiles() const;

    /// @brief Resolves a serialized external object without losing its file identity.
    /// @param reference External reference from a transferred object.
    /// @return Entry in the retained publication, or null.
    const RuntimeAssetManifestEntry* ResolveObject(const ObjectIdentifier& reference) const;

    const RuntimeAssetManifestEntry* Resolve(
        NLS::Core::AssetId assetId,
        const std::string& subAssetKey) const;
    const RuntimeAssetManifestEntry* Resolve(const RuntimeAssetRef& reference) const;
    const RuntimeAssetManifestEntry* ResolveArtifactPath(const std::string& path) const;
    /// @brief Resolves an authored reference by GUID or a project-relative path.
    /// @param reference Source identity and optional sub-asset selector.
    /// @return The selected entry, or null for missing, inconsistent or ambiguous selectors.
    [[nodiscard]] const RuntimeAssetManifestEntry* ResolveSourceReference(const Core::AssetReference& reference) const;

    // Resolves a canonical project-relative source path within one artifact type.
    // Multiple matching entries are valid only when one explicitly declares itself primary.
    const RuntimeAssetManifestEntry* ResolveSourcePath(
        std::string_view sourcePath,
        NLS::Core::ArtifactType expectedType) const;
    // GUID-only references require a unique primary or a single published entry.
    const RuntimeAssetManifestEntry* ResolvePrimary(
        NLS::Core::AssetId assetId) const;
    const RuntimeAssetManifestEntry* ResolveByLocalIdentifierInFile(
        NLS::Core::AssetId assetId,
        int64_t localIdentifierInFile) const;

    const RuntimeAssetManifest& GetManifest() const;
    size_t GetIndexedEntryCount() const;

private:
    std::shared_ptr<PersistentManager> m_manager;
};

struct RuntimeManifestBuildResult
{
    RuntimeAssetManifest manifest;
    NLS::Core::ImportDiagnosticList diagnostics;
};

class NLS_ENGINE_API RuntimeManifestBuilder
{
public:
    void AddArtifactManifest(NLS::Core::ArtifactManifest manifest);
    RuntimeManifestBuildResult Build(
        const std::vector<RuntimeAssetRef>& roots,
        std::string targetPlatform) const;
    RuntimeManifestBuildResult BuildAssetPacks(
        const std::vector<AssetPackBuildInput>& packs,
        std::string targetPlatform) const;

    /**
     * @brief Resolves one manifest's dependency records to runtime asset references.
     * @param manifest The artifact manifest whose dependencies are resolved.
     * @param targetPlatform Platform used to find manifests for local/primary fallback.
     * @return Deduplicated references in dependency-record order. Records that do
     *         not resolve to a sub-asset are skipped.
     */
    [[nodiscard]] std::vector<RuntimeAssetRef> ResolveDependencies(
        const Core::ArtifactManifest& manifest, const std::string& targetPlatform) const;

private:
    std::optional<RuntimeAssetRef> ResolveDependency(
        const NLS::Core::AssetDependencyRecord& dependency,
        const std::string& targetPlatform, NLS::Core::ImportDiagnosticList& diagnostics) const;
    const NLS::Core::ArtifactManifest* FindManifest(
        NLS::Core::AssetId assetId,
        const std::string& targetPlatform) const;

    NLS::Vector<NLS::Core::ArtifactManifest, NLS::Base::AllocationCategory::Engine> m_manifests;
};

NLS_ENGINE_API bool IsRuntimePackagedAssetPath(const std::string& path);
// Editor manifests may include host texture artifacts or portable encoded audio.
// Other artifact types require an exact platform match.
NLS_ENGINE_API bool IsRuntimeAssetPlatformCompatible(Core::ArtifactType type, const std::string& platform, const std::string& target);
NLS_ENGINE_API bool IsRuntimeAssetApiAvailable(const std::string& apiName);
}

namespace std
{
template<>
struct hash<NLS::Engine::RuntimeAssetRef>
{
    size_t operator()(const NLS::Engine::RuntimeAssetRef& reference) const noexcept
    {
        return NLS::Engine::RuntimeAssetRefHash{}(reference);
    }
};

template<>
struct hash<NLS::Engine::RuntimeAssetLocalIdentifier>
{
    size_t operator()(const NLS::Engine::RuntimeAssetLocalIdentifier& reference) const noexcept
    {
        return NLS::Engine::RuntimeAssetLocalIdentifierHash{}(reference);
    }
};
}
