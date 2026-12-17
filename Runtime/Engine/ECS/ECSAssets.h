#pragma once
#include "EngineDef.h"
#include <ECS/Serialization/WorldDocumentSource.h>
#include <Core/Assets/ImportedAssetDB.h>
#include <Core/Assets/ArtifactWriter.h>
#include <Engine/Assets/RuntimeAssetDatabase.h>
#include <Engine/Assets/AssetLoadService.h>

namespace NLS::Engine
{
// Shared by the editor importer and the headless cooker. Component codecs are
// needed when instantiating, not when validating portable component documents.
NLS_ENGINE_API Core::ArtifactPayload CompileECSAsset(
    std::string_view text, ECS::DocumentKind expectedKind,
    const Core::ImportedAssetDB& database, std::string_view targetPlatform,
    const std::filesystem::path& projectRoot, ECS::ArchiveLimits limits = {});
// Adapter over the existing immutable runtime asset database and content
// sources. Background document sources retain no World or engine object.
class NLS_ENGINE_API ECSAssetLoader final
{
public:
    /// @brief Binds a loader to an imported development session.
    /// @param assetLoadService Retained development service.
    explicit ECSAssetLoader(std::shared_ptr<AssetLoadService> assetLoadService);
    /// @brief Pins the serialized file collection for asynchronous world loads.
    /// @param database Mounted player database.
    explicit ECSAssetLoader(const RuntimeAssetDatabase& database);
    static ECSAssetLoader FromArtifactDatabase(const Core::ImportedAssetDB& database,
                                               const std::filesystem::path& projectRoot, std::string targetPlatform);
    /// @brief Validates an ECS scene against the current publication without opening its payload.
    /// @param reference Requested scene identity.
    /// @return True when the reference resolves to an ECS scene.
    [[nodiscard]] bool IsScene(const RuntimeAssetRef& reference) const;
    ECS::ResourceDependency DescribeResource(const RuntimeAssetRef& reference) const;
    bool ResolveResource(const ECS::ResourceDependency& dependency) const;
    ECS::ArchiveLoadOptions MakeLoadOptions(uint64_t sceneOwner = 0, ECS::ArchiveLimits limits = {}) const;
    std::shared_ptr<const ECS::IWorldDocumentSource> CreateSource(const RuntimeAssetRef& reference) const;
    ECS::WorldDocument Read(const RuntimeAssetRef& reference, ECS::ArchiveLimits limits = {}) const;
    ECS::ArchiveInstance InstantiatePrefab(ECS::World& world, const RuntimeAssetRef& reference,
        std::span<const ECS::PrefabOverride> overrides = {}, uint64_t sceneOwner = 0, ECS::ArchiveLimits limits = {}) const;
private:
    const RuntimeAssetManifestEntry& Require(
        const std::shared_ptr<const RuntimeAssetDatabase>& snapshot,
        const RuntimeAssetRef& reference) const;
    bool ResolveResource(
        const ECS::ResourceDependency& dependency,
        const std::shared_ptr<const RuntimeAssetDatabase>& snapshot) const;
    std::shared_ptr<const RuntimeAssetDatabase> Snapshot() const;
    std::shared_ptr<AssetLoadService> m_assetLoadService;
    std::shared_ptr<const RuntimeAssetDatabase> m_player;
};
}
