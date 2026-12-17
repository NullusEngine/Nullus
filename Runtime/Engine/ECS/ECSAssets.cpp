#include "Assets/AssetReference.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "ECSAssets.h"
#include "Engine/Serialize/PathNamePersistentManager.h"
#include <Core/Assets/ContentSource.h>
#include <Core/Assets/SerializedFile.h>
#include <ECS/Core/World.h>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace NLS::Engine
{
namespace
{
using namespace Core;
std::filesystem::path HostPath(const std::filesystem::path& root, const std::string& path)
{
    const std::filesystem::path value(path);
    return value.is_absolute() ? value.lexically_normal() : (root / value).lexically_normal();
}
bool Present(const ArtifactDatabaseRecord& record, const std::filesystem::path& root)
{
    std::error_code error;
    return !record.artifactPath.empty() &&
        NLS::Core::FilesystemQuery::IsRegularFile(HostPath(root, record.artifactPath)).value;
}
const ArtifactDatabaseRecord& FindResource(const ImportedAssetDB& database, const ECS::ResourceDependency& dependency,
                                           std::string_view target, const std::filesystem::path& root)
{
    const auto guid = Guid::TryParse(dependency.guid);
    if (!guid || !guid->IsValid()) throw std::invalid_argument("Invalid ECS resource GUID: " + dependency.guid);
    const Core::AssetId id(*guid);
    const ArtifactDatabaseRecord* selected = nullptr;
    int best = -1;
    auto candidates = database.FindBySource(id);
    if (candidates.empty())
        for (const auto& record : database.GetRecords())
            if (record.artifactSourceAssetId == id) candidates.push_back(&record);
    for (const auto* candidate : candidates)
    {
        const auto& record = *candidate;
        if ((record.sourceAssetId != id && record.artifactSourceAssetId != id) ||
            (!dependency.subAssetKey.empty() && record.subAssetKey != dependency.subAssetKey) || record.status != ArtifactRecordStatus::UpToDate ||
            record.contentHash.empty() || (!dependency.hashOrVersion.empty() && record.contentHash != dependency.hashOrVersion) ||
            !IsRuntimeAssetPlatformCompatible(record.artifactType, record.targetPlatform, std::string(target))) continue;
        const int score = (record.targetPlatform == target ? 4 : 0) + (record.primarySubAssetKey == record.subAssetKey ? 2 : 0);
        if (score > best && Present(record, root)) { selected = &record; best = score; }
    }
    if (!selected) throw std::invalid_argument("Missing, stale or mismatched ECS resource for target " + std::string(target) + ": " + dependency.guid);
    return *selected;
}
class NativeDocumentSource final : public ECS::IWorldDocumentSource
{
public:
    NativeDocumentSource(
        std::shared_ptr<AssetLoadService> loadService,
        std::shared_ptr<const RuntimeAssetDatabase> snapshot,
        RuntimeAssetRef reference,
        ArtifactType artifactType,
        std::string loaderId)
        : m_loadService(std::move(loadService))
        , m_snapshot(std::move(snapshot))
        , m_reference(std::move(reference))
        , m_artifactType(artifactType)
        , m_loaderId(std::move(loaderId)) {}
    ECS::WorldDocument Read(ECS::ArchiveLimits limits) const override
    {
        std::vector<uint8_t> payload;
        if (const auto* files = m_snapshot->PlayerFiles())
        {
            std::string error;
            auto file = files->Read(m_reference, m_artifactType, error);
            if (!file)
                throw std::runtime_error("Read packaged ECS file: " + error);
            payload = std::move(file->payload);
        }
        else
        {
            AssetLoadError loadError;
            auto artifact = m_loadService->LoadArtifact(m_reference, loadError, m_artifactType, m_loaderId, {}, m_snapshot);
            if (!artifact)
                throw std::runtime_error("Read ECS artifact: " + loadError.message);
            payload = std::move(artifact->container.payload);
        }
        if (payload.size() > limits.maxBytes)
            throw std::length_error("ECS native payload limit exceeded");
        auto document = ECS::WorldArchive::Parse(
            std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()), limits);
        const auto expected = m_artifactType == ArtifactType::ECSScene ? ECS::DocumentKind::Scene : ECS::DocumentKind::Prefab;
        if (document.kind != expected) throw std::invalid_argument("ECS artifact document kind mismatch");
        return document;
    }
private:
    std::shared_ptr<AssetLoadService> m_loadService;
    std::shared_ptr<const RuntimeAssetDatabase> m_snapshot;
    RuntimeAssetRef m_reference;
    ArtifactType m_artifactType = ArtifactType::Unknown;
    std::string m_loaderId;
};
}
Core::ArtifactPayload CompileECSAsset(std::string_view text, ECS::DocumentKind expectedKind,
                                      const Core::ImportedAssetDB& database, std::string_view targetPlatform,
                                      const std::filesystem::path& projectRoot, ECS::ArchiveLimits limits)
{
    using namespace Core;
    if (targetPlatform.empty()) throw std::invalid_argument("ECS asset compilation needs a target platform");
    const auto document = ECS::WorldArchive::Parse(text, limits);
    if (document.kind != expectedKind) throw std::invalid_argument("ECS source extension/type does not match its document kind");
    ArtifactPayload result;
    result.artifactType = expectedKind == ECS::DocumentKind::Scene ? ArtifactType::ECSScene : ArtifactType::ECSPrefab;
    result.loaderId = expectedKind == ECS::DocumentKind::Scene ? "ecs-scene" : "ecs-prefab";
    result.subAssetKey = result.loaderId + ":main"; result.relativePath = result.loaderId;
    result.dependencies.push_back({AssetDependencyKind::PostprocessorVersion, "nullus-ecs-asset", "1"});
    for (const auto& resource : document.resources)
    {
        const auto& record = FindResource(database, resource, targetPlatform, projectRoot);
        AddAssetReferenceDependency(result.dependencies, record.sourceAssetId, record.subAssetKey, record.contentHash);
    }
    const auto canonical = ECS::WorldArchive::Encode(document, limits);
    result.payload.assign(canonical.begin(), canonical.end());
    return result;
}
ECSAssetLoader::ECSAssetLoader(std::shared_ptr<AssetLoadService> assetLoadService)
    : m_assetLoadService(std::move(assetLoadService))
{
    if (!m_assetLoadService) throw std::invalid_argument("ECS assets need the active AssetLoadService");
    const auto snapshot = Snapshot();
    if (!snapshot || snapshot->GetManifest().targetPlatform.empty())
        throw std::invalid_argument("ECS assets need a runtime manifest with a target platform");
}
ECSAssetLoader::ECSAssetLoader(const RuntimeAssetDatabase& database)
    : m_player(std::make_shared<const RuntimeAssetDatabase>(database))
{
    if (!m_player->PlayerFiles())
        throw std::invalid_argument("Packaged ECS loading requires serialized player files.");
}

std::shared_ptr<const RuntimeAssetDatabase> ECSAssetLoader::Snapshot() const
{
    return m_player ? m_player : m_assetLoadService->CurrentManifestSnapshot();
}

ECSAssetLoader ECSAssetLoader::FromArtifactDatabase(const Core::ImportedAssetDB& database,
                                                    const std::filesystem::path& projectRoot, std::string targetPlatform)
{
    using namespace Core;
    RuntimeAssetManifest manifest; manifest.targetPlatform = std::move(targetPlatform);
    std::unordered_set<RuntimeAssetRef, RuntimeAssetRefHash> seen;
    seen.reserve(database.GetRecords().size()); manifest.entries.reserve(database.GetRecords().size());
    // Prefer exact-target records. The native runtime resolver already owns the
    // GUID/sub-asset index; this adapter does not maintain another database.
    for (int pass = 0; pass < 2; ++pass)
        for (const auto& record : database.GetRecords())
        {
            const bool exact = record.targetPlatform == manifest.targetPlatform;
            if ((pass == 0) != exact || record.status != ArtifactRecordStatus::UpToDate ||
                !IsRuntimeAssetPlatformCompatible(record.artifactType, record.targetPlatform, manifest.targetPlatform)) continue;
            const auto id = record.artifactSourceAssetId.IsValid() ? record.artifactSourceAssetId : record.sourceAssetId;
            if (!seen.insert({id, record.subAssetKey}).second) continue;
            manifest.entries.push_back({id, record.subAssetKey, record.artifactType, record.loaderId,
                HostPath(std::filesystem::absolute(projectRoot), record.artifactPath).generic_string(), record.contentHash, {}});
        }
    auto runtimeDatabase = std::make_shared<RuntimeAssetDatabase>(std::move(manifest));
    auto service = std::make_shared<AssetLoadService>(std::move(runtimeDatabase), projectRoot, nullptr);
    return ECSAssetLoader(std::move(service));
}
const RuntimeAssetManifestEntry& ECSAssetLoader::Require(
    const std::shared_ptr<const RuntimeAssetDatabase>& snapshot,
    const RuntimeAssetRef& reference) const
{
    const auto* entry = snapshot ? snapshot->Resolve(reference) : nullptr;
    if (!entry) throw std::invalid_argument("Missing ECS runtime asset: " + reference.assetId.ToString() + "/" + reference.subAssetKey);
    return *entry;
}
bool ECSAssetLoader::IsScene(const RuntimeAssetRef& reference) const
{
    const auto snapshot = Snapshot();
    const auto* entry = snapshot ? snapshot->Resolve(reference) : nullptr;
    return entry && entry->artifactType == Core::ArtifactType::ECSScene && (snapshot->PlayerFiles() || entry->loaderId == "ecs-scene");
}

ECS::ResourceDependency ECSAssetLoader::DescribeResource(const RuntimeAssetRef& reference) const
{
    const auto snapshot = Snapshot();
    const auto& entry = Require(snapshot, reference);
    ECS::ResourceDependency result{entry.filePath.empty() ? entry.assetId.ToString() : entry.filePath, entry.contentHash, entry.subAssetKey};
    if (result.hashOrVersion.empty() || !ResolveResource(result, snapshot))
        throw std::invalid_argument("ECS resource has no available versioned artifact");
    return result;
}
bool ECSAssetLoader::ResolveResource(const ECS::ResourceDependency& dependency) const
{
    return ResolveResource(dependency, Snapshot());
}
bool ECSAssetLoader::ResolveResource(
    const ECS::ResourceDependency& dependency,
    const std::shared_ptr<const RuntimeAssetDatabase>& snapshot) const
{
    if (!snapshot) return false;
    if (const auto* files = snapshot->PlayerFiles())
    {
        const auto* entry = files->ResolvePrimary({{}, FileType::SerializedAssetType, dependency.guid});
        if (!entry || (!dependency.subAssetKey.empty() && entry->subAssetKey != dependency.subAssetKey) || (!dependency.hashOrVersion.empty() && entry->contentHash != dependency.hashOrVersion))
            return false;
        std::string error;
        return files->Read(entry->Reference(), entry->artifactType, error).has_value();
    }
    const auto guid = Guid::TryParse(dependency.guid);
    if (!guid || !guid->IsValid()) return false;
    const Core::AssetId id(*guid);
    for (const auto& entry : snapshot->GetManifest().entries)
        if (entry.assetId == id && (dependency.subAssetKey.empty() || entry.subAssetKey == dependency.subAssetKey) &&
            !entry.contentHash.empty() && (dependency.hashOrVersion.empty() || entry.contentHash == dependency.hashOrVersion))
        {
            try
            {
                AssetLoadError error;
                const auto artifact = m_assetLoadService->LoadArtifact(
                    {entry.assetId, entry.subAssetKey}, error, entry.artifactType, entry.loaderId, {}, snapshot);
                return artifact.has_value();
            }
            catch (...)
            {
                return false;
            }
        }
    return false;
}
ECS::ArchiveLoadOptions ECSAssetLoader::MakeLoadOptions(uint64_t sceneOwner, ECS::ArchiveLimits limits) const
{
    ECS::ArchiveLoadOptions options; options.sceneOwner = sceneOwner; options.limits = limits;
    const auto snapshot = Snapshot();
    options.resolveResource = [loader = *this, snapshot](const auto& dependency)
    { return loader.ResolveResource(dependency, snapshot); };
    return options;
}
std::shared_ptr<const ECS::IWorldDocumentSource> ECSAssetLoader::CreateSource(const RuntimeAssetRef& reference) const
{
    const auto snapshot = Snapshot();
    const auto& entry = Require(snapshot, reference);
    using Core::ArtifactType;
    if ((entry.artifactType != ArtifactType::ECSScene && entry.artifactType != ArtifactType::ECSPrefab) || (!snapshot->PlayerFiles() && entry.loaderId != (entry.artifactType == ArtifactType::ECSScene ? "ecs-scene" : "ecs-prefab")))
        throw std::invalid_argument("Runtime asset is not an ECS Scene/Prefab artifact");
    return std::make_shared<NativeDocumentSource>(
        m_assetLoadService,
        snapshot,
        reference,
        entry.artifactType,
        entry.loaderId);
}
ECS::WorldDocument ECSAssetLoader::Read(const RuntimeAssetRef& reference, ECS::ArchiveLimits limits) const
{ return CreateSource(reference)->Read(limits); }
ECS::ArchiveInstance ECSAssetLoader::InstantiatePrefab(ECS::World& world, const RuntimeAssetRef& reference,
    std::span<const ECS::PrefabOverride> overrides, uint64_t sceneOwner, ECS::ArchiveLimits limits) const
{ return ECS::WorldArchive::InstantiatePrefab(world, Read(reference, limits), overrides, MakeLoadOptions(sceneOwner, limits)); }
}
