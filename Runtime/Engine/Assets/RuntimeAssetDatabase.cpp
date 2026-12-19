#include "Assets/PlayerArtifactTransfer.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Assets/GUIDPersistentManager.h"
#include "Serialize/PathNamePersistentManager.h"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Json/json.hpp"

#include "Serialize/ObjectGraphDocument.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <filesystem>
#include <optional>
#include <queue>
#include <map>
#include <unordered_set>
#include <utility>

namespace NLS::Engine
{
namespace
{
std::string NormalizeExtension(std::filesystem::path path)
{
    auto extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
    {
        return static_cast<char>(std::tolower(character));
    });
    return extension;
}

bool HasWindowsRootNameSyntax(const std::string& path)
{
    if (path.size() < 2u)
        return false;

    const auto first = static_cast<unsigned char>(path[0]);
    return std::isalpha(first) && path[1] == ':';
}

bool IsEditorHostImagePlatform(const NLS::Core::ArtifactType type, const std::string& platform, const std::string& target)
{
    // Standalone texture imports and their Sprite siblings use a concrete
    // host target. Editor programs/materials are portable and use "editor".
    // Permit only the current editor's texture target in that dependency closure;
    // packaged platform builds still require an exact target match.
#if defined(_WIN32)
    return target == "editor" && (type == NLS::Core::ArtifactType::Texture ||
        type == NLS::Core::ArtifactType::Sprite) && platform == "win64-dx12";
#else
    return false;
#endif
}

bool ContainsEntry(const RuntimeAssetManifest& manifest, const RuntimeAssetRef& reference)
{
    return std::any_of(
        manifest.entries.begin(),
        manifest.entries.end(),
        [&reference](const RuntimeAssetManifestEntry& entry)
        {
            return entry.assetId == reference.assetId && entry.subAssetKey == reference.subAssetKey;
        });
}

RuntimeAssetRef MakeReference(
    NLS::Core::AssetId sourceAssetId,
    const NLS::Core::ImportedArtifact& artifact)
{
    return {
        artifact.sourceAssetId.IsValid() ? artifact.sourceAssetId : sourceAssetId,
        artifact.subAssetKey
    };
}

RuntimeAssetManifestEntry MakeEntry(
    NLS::Core::AssetId sourceAssetId,
    const NLS::Core::ImportedArtifact& artifact)
{
    return {
        artifact.sourceAssetId.IsValid() ? artifact.sourceAssetId : sourceAssetId,
        artifact.subAssetKey,
        artifact.artifactType,
        artifact.loaderId,
        artifact.artifactPath,
        artifact.contentHash,
        {},
        artifact.codecId
    };
}

RuntimeAssetPackEntry MakePackEntry(
    NLS::Core::AssetId sourceAssetId,
    const NLS::Core::ImportedArtifact& artifact)
{
    return {
        MakeReference(sourceAssetId, artifact),
        artifact.artifactType,
        artifact.loaderId,
        artifact.artifactPath,
        artifact.contentHash,
        {},
        artifact.codecId
    };
}

bool ContainsPackEntry(const std::vector<RuntimeAssetPackEntry>& entries, const RuntimeAssetRef& reference)
{
    return std::any_of(
        entries.begin(),
        entries.end(),
        [&reference](const RuntimeAssetPackEntry& entry)
        {
            return entry.reference == reference;
        });
}

RuntimeAssetManifestEntry* FindEntry(RuntimeAssetManifest& manifest, const RuntimeAssetRef& reference)
{
    const auto found = std::find_if(
        manifest.entries.begin(),
        manifest.entries.end(),
        [&reference](const RuntimeAssetManifestEntry& entry)
        {
            return entry.assetId == reference.assetId && entry.subAssetKey == reference.subAssetKey;
        });
    return found != manifest.entries.end() ? &(*found) : nullptr;
}

RuntimeAssetPackEntry* FindPackEntry(std::vector<RuntimeAssetPackEntry>& entries, const RuntimeAssetRef& reference)
{
    const auto found = std::find_if(
        entries.begin(),
        entries.end(),
        [&reference](const RuntimeAssetPackEntry& entry)
        {
            return entry.reference == reference;
        });
    return found != entries.end() ? &(*found) : nullptr;
}

void AddUniqueDependency(std::vector<RuntimeAssetRef>& dependencies, const RuntimeAssetRef& dependency)
{
    if (std::find(dependencies.begin(), dependencies.end(), dependency) == dependencies.end())
        dependencies.push_back(dependency);
}


void SortReferences(std::vector<RuntimeAssetRef>& references)
{
    std::sort(
        references.begin(),
        references.end(),
        [](const RuntimeAssetRef& lhs, const RuntimeAssetRef& rhs)
        {
            if (lhs.assetId.ToString() != rhs.assetId.ToString())
                return lhs.assetId.ToString() < rhs.assetId.ToString();
            return lhs.subAssetKey < rhs.subAssetKey;
        });
}

void SortPackEntries(std::vector<RuntimeAssetPackEntry>& entries)
{
    std::sort(
        entries.begin(),
        entries.end(),
        [](const RuntimeAssetPackEntry& lhs, const RuntimeAssetPackEntry& rhs)
        {
            if (lhs.reference.assetId.ToString() != rhs.reference.assetId.ToString())
                return lhs.reference.assetId.ToString() < rhs.reference.assetId.ToString();
            return lhs.reference.subAssetKey < rhs.reference.subAssetKey;
        });
}

bool ValidateRuntimeArtifact(
    const NLS::Core::ArtifactManifest& manifest,
    const NLS::Core::ImportedArtifact& artifact,
    const std::string& targetPlatform,
    NLS::Core::ImportDiagnosticList& diagnostics)
{
    if (!artifact.dependencies)
    {
        diagnostics.Add({NLS::Core::ImportDiagnosticSeverity::Error,
            "runtime-manifest-artifact-dependencies-unknown", manifest.sourceAssetId,
            artifact.subAssetKey, "Reimport the source to record artifact dependencies.", true});
        return false;
    }
    if (!artifact.targetPlatform.empty() &&
        !IsRuntimeAssetPlatformCompatible(artifact.artifactType,artifact.targetPlatform,targetPlatform))
    {
        diagnostics.Add({
            NLS::Core::ImportDiagnosticSeverity::Error,
            "runtime-manifest-artifact-platform-mismatch",
            manifest.sourceAssetId,
            artifact.subAssetKey,
            artifact.targetPlatform,
            true
        });
        return false;
    }

    if (!IsRuntimePackagedAssetPath(artifact.artifactPath))
    {
        diagnostics.Add({
            NLS::Core::ImportDiagnosticSeverity::Error,
            "runtime-manifest-source-artifact-path",
            manifest.sourceAssetId,
            artifact.subAssetKey,
            artifact.artifactPath,
            true
        });
        return false;
    }

    if (artifact.loaderId.empty() || artifact.contentHash.empty())
    {
        diagnostics.Add({
            NLS::Core::ImportDiagnosticSeverity::Error,
            "runtime-manifest-incomplete-artifact-metadata",
            manifest.sourceAssetId,
            artifact.subAssetKey,
            artifact.artifactPath,
            true
        });
        return false;
    }

    return true;
}

void AddDistanceFieldRuntimeDependencies(const NLS::Core::ArtifactManifest& manifest,
    const NLS::Core::ImportedArtifact& artifact, std::vector<RuntimeAssetRef>& dependencies,
    std::queue<RuntimeAssetRef>& pending)
{
    std::vector<std::string> keys;
    if (artifact.artifactType == NLS::Core::ArtifactType::Mesh)
    {
        keys.push_back(NLS::Render::DistanceFieldSubAssetKey(artifact.subAssetKey));
        const auto bindings = [](const auto& mesh)
        {
            if (mesh.dependencies)
                for (const auto& input : *mesh.dependencies)
                    if (input.kind == NLS::Core::AssetDependencyKind::RuntimeComponentCapability && input.value == NLS::Render::DistanceFieldSectionsDependency)
                        return nlohmann::json::parse(input.hashOrVersion, nullptr, false);
            return nlohmann::json{};
        };
        const auto binding = bindings(artifact);
        if (binding.is_array() && binding.size() == 4 && binding[2].is_string() && binding[3].is_array())
        {
            const auto group = binding[2].get<std::string>();
            const auto groupKey = NLS::Render::DistanceFieldSubAssetKey(group);
            if (group != artifact.subAssetKey && manifest.FindSubAsset(groupKey))
            {
                keys.push_back(groupKey);
                keys.emplace_back("distancefield-source");
                for (const auto& member : manifest.subAssets)
                {
                    if (member.artifactType != NLS::Core::ArtifactType::Mesh || member.subAssetKey == artifact.subAssetKey)
                        continue;
                    const auto other = bindings(member);
                    if (other.is_array() && other.size() == 4 && other[2] == group)
                        keys.push_back(member.subAssetKey);
                }
            }
            if (!binding[3].empty())
                keys.emplace_back("distancefield-source");
            for (const auto& variant : binding[3])
                if (variant.is_array() && variant.size() == 4 && variant[3].is_string())
                    keys.push_back(NLS::Render::DistanceFieldSubAssetKey(variant[3].get<std::string>()));
        }
    }
    else if (artifact.artifactType == NLS::Core::ArtifactType::MeshDistanceField && artifact.loaderId == "mesh-distance-field")
        for (uint32_t mip = 0; mip < 2; ++mip) keys.push_back(artifact.subAssetKey + ":mip" + std::to_string(mip));
    for (const auto& key : keys)
        if (manifest.FindSubAsset(key))
        {
            RuntimeAssetRef reference{manifest.sourceAssetId, key};
            AddUniqueDependency(dependencies, reference);
            pending.push(std::move(reference));
        }
}

bool ShouldIncludeSiblingArtifactsForRoot(
    const NLS::Core::ArtifactManifest& manifest,
    const RuntimeAssetRef& root,
    const NLS::Core::ImportedArtifact& rootArtifact,
    const bool explicitRoot)
{
    if (explicitRoot && root.subAssetKey == manifest.primarySubAssetKey)
        return true;

    return rootArtifact.artifactType > Core::ArtifactType::Unknown && rootArtifact.artifactType < Core::ArtifactType::Count && GetPlayerArtifactTransfer(rootArtifact.artifactType).includeSiblings;
}
}

RuntimeAssetDatabase::RuntimeAssetDatabase()
    : RuntimeAssetDatabase(RuntimeAssetManifest{})
{
}

RuntimeAssetDatabase::RuntimeAssetDatabase(RuntimeAssetManifest manifest)
{
    if (manifest.schemaVersion == kPathNameManifestVersion)
    {
        m_manager = std::make_shared<PathNamePersistentManager>(std::move(manifest));
        return;
    }
    m_manager = std::make_shared<GUIDPersistentManager>(std::move(manifest));
    std::map<std::string, NLS::Core::ArtifactManifest> distanceFieldManifests;
    for (const auto& entry : GetManifest().entries)
    {
        auto& manifest = distanceFieldManifests[entry.assetId.ToString()];
        manifest.sourceAssetId = entry.assetId;
        manifest.targetPlatform = GetManifest().targetPlatform;
        NLS::Core::ImportedArtifact artifact;
        artifact.sourceAssetId = entry.assetId;
        artifact.subAssetKey = entry.subAssetKey;
        artifact.artifactType = entry.artifactType;
        artifact.loaderId = entry.loaderId;
        artifact.codecId = entry.codecId;
        artifact.artifactPath = entry.artifactPath;
        artifact.contentHash = entry.contentHash;
        manifest.subAssets.push_back(std::move(artifact));
    }
    for (const auto& [key, manifest] : distanceFieldManifests)
        NLS::Render::RegisterDistanceFieldManifest(manifest);
}

void RuntimeAssetDatabase::Activate() const
{
    PersistentManager::Activate(m_manager);
}

void RuntimeAssetDatabase::Deactivate() const
{
    PersistentManager::Deactivate(m_manager);
}

const PathNamePersistentManager* RuntimeAssetDatabase::PlayerFiles() const
{
    return GetManifest().schemaVersion == kPathNameManifestVersion ? static_cast<const PathNamePersistentManager*>(m_manager.get()) : nullptr;
}

const RuntimeAssetManifestEntry* RuntimeAssetDatabase::ResolveObject(const ObjectIdentifier& reference) const
{
    return m_manager->ResolveObject(reference);
}

bool IsRuntimeAssetPlatformCompatible(Core::ArtifactType type, const std::string& platform, const std::string& target)
{
    // Audio artifacts retain the encoded WAV/MP3/OGG bytes and decode at runtime;
    // unlike GPU textures, their editor artifact is portable across targets.
    const bool portable = type == Core::ArtifactType::Audio || type == Core::ArtifactType::InputActions || type == Core::ArtifactType::InputProfile || type == Core::ArtifactType::Sprite;
    return platform == target || (portable && platform=="editor" && !target.empty()) ||
        IsEditorHostImagePlatform(type,platform,target);
}

const RuntimeAssetManifestEntry* RuntimeAssetDatabase::Resolve(
    NLS::Core::AssetId assetId,
    const std::string& subAssetKey) const
{
    return Resolve(RuntimeAssetRef {assetId, subAssetKey});
}

const RuntimeAssetManifestEntry* RuntimeAssetDatabase::Resolve(const RuntimeAssetRef& reference) const
{
    if (reference.assetId.IsValid() && reference.subAssetKey.empty() && reference.filePath.empty() && !reference.localIdentifierInFile)
        return ResolvePrimary(reference.assetId);
    return m_manager->Resolve(reference);
}

const RuntimeAssetManifestEntry* RuntimeAssetDatabase::ResolvePrimary(NLS::Core::AssetId assetId) const
{
    return m_manager->ResolvePrimary({assetId.GetGuid(), FileType::SerializedAssetType, {}});
}

const RuntimeAssetManifestEntry* RuntimeAssetDatabase::ResolveByLocalIdentifierInFile(
    NLS::Core::AssetId assetId, int64_t localIdentifierInFile) const
{
    return m_manager->ResolveByLocalIdentifierInFile({assetId.GetGuid(), FileType::SerializedAssetType, {}}, localIdentifierInFile);
}

const RuntimeAssetManifest& RuntimeAssetDatabase::GetManifest() const
{
    return m_manager->GetManifest();
}

const RuntimeAssetManifestEntry* RuntimeAssetDatabase::ResolveArtifactPath(const std::string& path) const
{
    return m_manager->ResolveArtifactPath(path);
}

namespace
{
const RuntimeAssetManifestEntry* SelectSourceEntry(const RuntimeAssetManifest& manifest, std::string_view canonicalPath,
                                                   Core::ArtifactType expectedType, std::string_view subAssetKey)
{
    const RuntimeAssetManifestEntry* only = nullptr;
    const RuntimeAssetManifestEntry* primary = nullptr;
    size_t matchCount = 0u;
    for (const auto& entry : manifest.entries)
    {
        if ((expectedType != Core::ArtifactType::Unknown && entry.artifactType != expectedType) || (entry.sourcePath != canonicalPath && entry.filePath != canonicalPath) || (!subAssetKey.empty() && entry.subAssetKey != subAssetKey))
            continue;

        only = &entry;
        ++matchCount;
        if (entry.primary)
        {
            if (primary != nullptr)
                return nullptr;
            primary = &entry;
        }
    }

    if (primary && subAssetKey.empty())
        return primary;
    return matchCount == 1u ? only : nullptr;
}
} // namespace

const RuntimeAssetManifestEntry* RuntimeAssetDatabase::ResolveSourceReference(const Core::AssetReference& reference) const
{
    if (PlayerFiles())
        return nullptr;
    if (const auto guid = Guid::TryParse(reference.guid); guid && guid->IsValid())
    {
        const Core::AssetId asset(*guid);
        if (!reference.localId)
            return Resolve({asset, reference.subAssetKey});
        const auto* entry = ResolveByLocalIdentifierInFile(asset, reference.localId);
        return entry && (reference.subAssetKey.empty() || entry->subAssetKey == reference.subAssetKey) ? entry : nullptr;
    }

    const std::filesystem::path path(reference.path);
    const auto canonical = path.lexically_normal().generic_string();
    if (path.has_root_path() || canonical.empty() || canonical == "." || canonical == ".." || canonical.starts_with("../"))
        return nullptr;
    const auto& manifest = GetManifest();
    const auto* entry = SelectSourceEntry(manifest, canonical, Core::ArtifactType::Unknown, reference.subAssetKey);
    if (!entry && !canonical.starts_with("Assets/") && std::none_of(manifest.entries.begin(), manifest.entries.end(), [&](const auto& item)
                                                                    { return item.sourcePath == canonical; }))
        entry = SelectSourceEntry(manifest, "Assets/" + canonical, Core::ArtifactType::Unknown, reference.subAssetKey);
    if (entry && reference.localId && entry != ResolveByLocalIdentifierInFile(entry->assetId, reference.localId))
        return nullptr;
    return entry;
}

const RuntimeAssetManifestEntry* RuntimeAssetDatabase::ResolveSourcePath(
    const std::string_view sourcePath,
    const NLS::Core::ArtifactType expectedType) const
{
    if (sourcePath.empty() || expectedType == NLS::Core::ArtifactType::Unknown)
        return nullptr;

    const std::filesystem::path requestedPath{std::string(sourcePath)};
    if (requestedPath.is_absolute() || requestedPath.has_root_name() || requestedPath.has_root_directory())
        return nullptr;

    const auto canonicalPath = requestedPath.lexically_normal().generic_string();
    if (canonicalPath.empty() || canonicalPath == "." || canonicalPath == ".." || canonicalPath.starts_with("../"))
        return nullptr;

    return SelectSourceEntry(GetManifest(), canonicalPath, expectedType, {});
}

size_t RuntimeAssetDatabase::GetIndexedEntryCount() const
{
    return GetManifest().entries.size();
}

void RuntimeManifestBuilder::AddArtifactManifest(NLS::Core::ArtifactManifest manifest)
{
    m_manifests.push_back(std::move(manifest));
}

const NLS::Core::ArtifactManifest* RuntimeManifestBuilder::FindManifest(
    NLS::Core::AssetId assetId,
    const std::string& targetPlatform) const
{
    for(int pass=0;pass<2;++pass)for (const auto& manifest : m_manifests)
    {
        const bool exact=manifest.targetPlatform==targetPlatform;
        if((pass==0)!=exact)continue;
        const bool compatible = !manifest.subAssets.empty() && std::all_of(manifest.subAssets.begin(),manifest.subAssets.end(),[&](const auto& artifact)
        { return IsRuntimeAssetPlatformCompatible(artifact.artifactType,manifest.targetPlatform,targetPlatform); });
        if (manifest.sourceAssetId == assetId && (exact || compatible))
            return &manifest;
        if (!exact && !compatible)
            continue;
        const auto found = std::find_if(
            manifest.subAssets.begin(),
            manifest.subAssets.end(),
            [assetId](const NLS::Core::ImportedArtifact& artifact)
            {
                return artifact.sourceAssetId == assetId;
            });
        if (found != manifest.subAssets.end())
            return &manifest;
    }
    return nullptr;
}

std::optional<RuntimeAssetRef> RuntimeManifestBuilder::ResolveDependency(
    const Core::AssetDependencyRecord& dependency, const std::string& targetPlatform,
    Core::ImportDiagnosticList& diagnostics) const
{
    using Core::AssetDependencyKind;
    const bool local = dependency.kind == AssetDependencyKind::LocalArtifactReference;
    if (!local && dependency.kind != AssetDependencyKind::ImportedArtifact &&
        dependency.kind != AssetDependencyKind::PrefabBase && dependency.kind != AssetDependencyKind::NestedPrefab)
        return std::nullopt;
    const auto guid = Guid::TryParse(dependency.value);
    if (!guid || !guid->IsValid())
        return std::nullopt;

    RuntimeAssetRef reference{Core::AssetId(*guid), local ? std::string{} : dependency.hashOrVersion};
    if (!reference.subAssetKey.empty())
        return reference;
    const auto* manifest = FindManifest(reference.assetId, targetPlatform);
    if (!manifest)
        return reference;
    if (!local)
    {
        reference.subAssetKey = manifest->primarySubAssetKey;
        return reference;
    }

    const auto idText = std::string_view(dependency.hashOrVersion);
    int64_t id = 0;
    const auto parsed = std::from_chars(idText.data(), idText.data() + idText.size(), id);
    if (parsed.ec == std::errc{} && parsed.ptr == idText.data() + idText.size() && id != 0)
    {
        const auto matches = [&](std::string_view key) { return MakeLocalIdentifierInFile(*guid, key) == id; };
        const auto artifact = std::find_if(manifest->subAssets.begin(), manifest->subAssets.end(),
            [&](const auto& candidate) { return matches(candidate.subAssetKey); });
        if (artifact != manifest->subAssets.end())
            return RuntimeAssetRef{reference.assetId, artifact->subAssetKey};
        const auto removed = std::find_if(manifest->removedSubAssets.begin(), manifest->removedSubAssets.end(), matches);
        if (removed != manifest->removedSubAssets.end())
            return RuntimeAssetRef{reference.assetId, *removed};

        const auto* primary = manifest->FindPrimaryArtifact();
        if (primary && (id == MakeLocalIdentifierInFile(*guid) ||
                primary->artifactType == Core::ArtifactType::Prefab ||
                primary->artifactType == Core::ArtifactType::Scene))
            return RuntimeAssetRef{reference.assetId, primary->subAssetKey};
    }

    diagnostics.Add({Core::ImportDiagnosticSeverity::Error, "runtime-manifest-missing-local-subasset",
        reference.assetId, dependency.hashOrVersion, manifest->sourcePath, true});
    return std::nullopt;
}

std::vector<RuntimeAssetRef> RuntimeManifestBuilder::ResolveDependencies(
    const Core::ArtifactManifest& manifest, const std::string& targetPlatform) const
{
    std::vector<RuntimeAssetRef> dependencies;
    Core::ImportDiagnosticList diagnostics;
    for (const auto& dependency : manifest.dependencies)
    {
        auto reference = ResolveDependency(dependency, targetPlatform, diagnostics);
        if (!reference.has_value() || reference->subAssetKey.empty())
            continue;
        AddUniqueDependency(dependencies, *reference);
    }
    return dependencies;
}

RuntimeManifestBuildResult RuntimeManifestBuilder::Build(
    const std::vector<RuntimeAssetRef>& roots,
    std::string targetPlatform) const
{
    RuntimeManifestBuildResult result;
    result.manifest.schemaVersion = 1u;
    result.manifest.targetPlatform = targetPlatform;
    result.manifest.roots.clear();

    std::queue<RuntimeAssetRef> pending;
    std::unordered_set<RuntimeAssetRef> visited;
    std::unordered_set<RuntimeAssetRef> explicitRoots;
    for (auto root : roots)
    {
        // Callers may reference an asset by GUID alone. Normalise that to the
        // manifest's primary sub-asset so lookups and reasons stay consistent.
        if (root.subAssetKey.empty())
        {
            if (const auto* manifest = FindManifest(root.assetId, targetPlatform))
                root.subAssetKey = manifest->primarySubAssetKey;
        }
        result.manifest.roots.push_back(root);
        explicitRoots.insert(root);
        pending.push(root);
    }

    while (!pending.empty())
    {
        auto current = pending.front();
        pending.pop();

        const auto* sourceManifest = FindManifest(current.assetId, targetPlatform);
        if (!sourceManifest)
        {
            result.diagnostics.Add({
                NLS::Core::ImportDiagnosticSeverity::Error,
                "runtime-manifest-missing-artifact-manifest",
                current.assetId,
                current.subAssetKey,
                "",
                true
            });
            continue;
        }

        if (current.subAssetKey.empty())
            current.subAssetKey = sourceManifest->primarySubAssetKey;
        if (current.subAssetKey.empty())
        {
            result.diagnostics.Add({
                NLS::Core::ImportDiagnosticSeverity::Error,
                "runtime-manifest-missing-root-subasset",
                current.assetId,
                current.subAssetKey,
                "",
                true
            });
            continue;
        }
        if (!visited.insert(current).second)
            continue;

        const auto* currentArtifact = sourceManifest->FindSubAsset(current.subAssetKey);
        if (!currentArtifact)
        {
            result.diagnostics.Add({
                NLS::Core::ImportDiagnosticSeverity::Error,
                sourceManifest->IsRemovedSubAsset(current.subAssetKey)
                    ? "runtime-manifest-removed-subasset" : "runtime-manifest-missing-root-subasset",
                current.assetId,
                current.subAssetKey,
                "",
                true
            });
            continue;
        }

        if (!ValidateRuntimeArtifact(*sourceManifest, *currentArtifact, targetPlatform, result.diagnostics))
            continue;

        std::vector<RuntimeAssetRef> currentDependencies;
        const auto collectDependencies = [&](const auto& records)
        {
            for (const auto& dependency : records)
            {
                auto dependencyRef = ResolveDependency(dependency, targetPlatform, result.diagnostics);
                if (!dependencyRef.has_value())
                    continue;
                AddUniqueDependency(currentDependencies, *dependencyRef);
                pending.push(*dependencyRef);
            }
        };
        collectDependencies(sourceManifest->dependencies);
        collectDependencies(*currentArtifact->dependencies);

        AddDistanceFieldRuntimeDependencies(*sourceManifest, *currentArtifact, currentDependencies, pending);
        SortReferences(currentDependencies);
        const auto reference = MakeReference(sourceManifest->sourceAssetId, *currentArtifact);
        if (!ContainsEntry(result.manifest, reference))
            result.manifest.entries.push_back(MakeEntry(sourceManifest->sourceAssetId, *currentArtifact));
        if (auto* entry = FindEntry(result.manifest, reference))
        {
            entry->dependencies = currentDependencies;
            entry->primary = currentArtifact->subAssetKey == sourceManifest->primarySubAssetKey;
            if (sourceManifest->sourcePath.starts_with("Assets/"))
                entry->sourcePath = sourceManifest->sourcePath;
        }
        if (currentArtifact->artifactType == NLS::Core::ArtifactType::Prefab)
            result.manifest.prefabEntries.push_back({reference, currentArtifact->artifactPath, currentDependencies});

        if (ShouldIncludeSiblingArtifactsForRoot(*sourceManifest, current, *currentArtifact,
                explicitRoots.contains(current)))
        {
            for (const auto& artifact : sourceManifest->subAssets)
            {
                if (artifact.subAssetKey == current.subAssetKey)
                    continue;
                pending.push(MakeReference(sourceManifest->sourceAssetId, artifact));
            }
        }
    }

    return result;
}

RuntimeManifestBuildResult RuntimeManifestBuilder::BuildAssetPacks(
    const std::vector<AssetPackBuildInput>& packs,
    std::string targetPlatform) const
{
    std::vector<RuntimeAssetRef> roots;
    roots.reserve(packs.size());
    for (const auto& pack : packs)
        roots.push_back(pack.root);

    auto result = Build(roots, std::move(targetPlatform));

    std::map<std::pair<std::string, std::string>, std::vector<RuntimeAssetRef>> groupedPacks;
    for (const auto& pack : packs)
        groupedPacks[{pack.packName, pack.packVariant}].push_back(pack.root);

    for (auto& [bundle, roots] : groupedPacks)
    {
        std::queue<RuntimeAssetRef> pending;
        std::unordered_set<RuntimeAssetRef> visited;
        std::unordered_set<RuntimeAssetRef> explicitRoots;
        std::vector<RuntimeAssetPackEntry> packEntries;

        SortReferences(roots);
        roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
        for (auto root : roots)
        {
            if (root.subAssetKey.empty())
                if (const auto* manifest = FindManifest(root.assetId, result.manifest.targetPlatform))
                    root.subAssetKey = manifest->primarySubAssetKey;
            explicitRoots.insert(root);
            pending.push(root);
        }

        while (!pending.empty())
        {
            auto current = pending.front();
            pending.pop();

            const auto* sourceManifest = FindManifest(current.assetId, result.manifest.targetPlatform);
            if (!sourceManifest)
                continue;

            if (current.subAssetKey.empty())
                current.subAssetKey = sourceManifest->primarySubAssetKey;
            if (current.subAssetKey.empty())
                continue;
            if (!visited.insert(current).second)
                continue;

            const auto* currentArtifact = sourceManifest->FindSubAsset(current.subAssetKey);
            if (!currentArtifact)
                continue;

            const auto reference = MakeReference(sourceManifest->sourceAssetId, *currentArtifact);
            const auto* runtimeEntry = FindEntry(result.manifest, reference);
            if (!runtimeEntry)
                continue;
            for (const auto& dependency : runtimeEntry->dependencies)
                pending.push(dependency);
            if (!ContainsPackEntry(packEntries, reference))
                packEntries.push_back(MakePackEntry(sourceManifest->sourceAssetId, *currentArtifact));
            if (auto* entry = FindPackEntry(packEntries, reference))
                entry->dependencies = runtimeEntry->dependencies;

            if (ShouldIncludeSiblingArtifactsForRoot(*sourceManifest, current, *currentArtifact,
                    explicitRoots.contains(current)))
            {
                for (const auto& artifact : sourceManifest->subAssets)
                {
                    if (artifact.subAssetKey == current.subAssetKey)
                        continue;
                    pending.push(MakeReference(sourceManifest->sourceAssetId, artifact));
                }
            }
        }

        for (auto& entry : packEntries)
        {
            SortReferences(entry.dependencies);
            entry.dependencies.erase(
                std::unique(entry.dependencies.begin(), entry.dependencies.end()),
                entry.dependencies.end());
        }
        SortPackEntries(packEntries);

        result.manifest.assetPacks.push_back({
            bundle.first,
            bundle.second,
            std::move(packEntries)
        });
    }

    return result;
}

bool IsRuntimePackagedAssetPath(const std::string& path)
{
    if (path.empty())
        return false;

    if (HasWindowsRootNameSyntax(path))
        return false;

    const auto rawPath = std::filesystem::path(path);
    if (rawPath.is_absolute())
        return false;

    if (rawPath.has_root_name() || rawPath.has_root_directory())
        return false;

    for (const auto& part : rawPath)
    {
        if (part == "..")
            return false;
    }

    const auto extension = NormalizeExtension(path);
    if (extension == ".gltf" ||
        extension == ".glb" ||
        extension == ".fbx" ||
        extension == ".obj" ||
        extension == ".prefab" ||
        extension == ".mat" ||
        extension == ".png" ||
        extension == ".jpg" ||
        extension == ".jpeg" ||
        extension == ".tga" ||
        extension == ".scene" ||
        extension == ".nxml" ||
        extension == ".nss" ||
        extension == ".loc" ||
        extension == ".meta")
    {
        return false;
    }

    const auto normalized = std::filesystem::path(path).generic_string();
    if (!NLS::Core::IsContentStorageArtifactPath(normalized))
        return false;

    if (normalized.find("SourceAssetDatabase") != std::string::npos)
        return false;

    if (normalized.rfind("Assets/", 0u) == 0u ||
        normalized.rfind("EngineAssets/", 0u) == 0u ||
        normalized.rfind("Packages/", 0u) == 0u ||
        normalized.rfind("Library/SourceAssetDatabase", 0u) == 0u ||
        normalized.rfind("Library/Editor", 0u) == 0u)
    {
        return false;
    }

    return true;
}

bool IsRuntimeAssetApiAvailable(const std::string& apiName)
{
    static constexpr const char* kEditorOnlyPrefixes[] = {
        "AssetDatabase.",
        "AssetImporter.",
        "ModelImporter.",
        "TextureImporter.",
        "PrefabImporter.",
        "AssetPostprocessor."
    };

    for (const auto* prefix : kEditorOnlyPrefixes)
    {
        if (apiName.rfind(prefix, 0u) == 0u)
            return false;
    }

    return true;
}
}
