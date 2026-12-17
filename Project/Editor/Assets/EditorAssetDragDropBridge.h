#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetDragDropWorkflow.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Assets/ImportedPrefabRendererDependencyTemplates.h"
#include "Assets/PrefabUtilityFacade.h"
#include "Assets/SourceFileHashCache.h"

#include <filesystem>
#include <functional>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace NLS::Editor
{
struct EditorAssetDragDropBridgeResult
{
    bool handled = false;
    bool pendingImport = false;
    bool importSucceeded = false;
    AssetDragDropResult dragDrop;
};

struct EditorAssetDragDropAsyncRequest
{
    NLS::Core::AssetId sceneAssetId;
    PrefabInstanceRegistry* prefabInstanceRegistry = nullptr;
    NLS::Engine::GameObject* parent = nullptr;
    ImportProgressTracker* progressTracker = nullptr;
    std::function<void(EditorAssetDragDropBridgeResult)> completion;
    std::function<bool(std::function<void()>)> scheduleBackgroundTask;
};

enum class UnifiedPrefabLoadMode
{
    SceneRestore,
    FinalDrop,
    Duplicate,
    InspectorPreview,
    Prewarm
};

enum class UnifiedPrefabOwnerKind
{
    None,
    SceneInstance,
    Inspector,
    AsyncJob
};

enum class UnifiedPrefabReadiness
{
    PrefabGraphOnly,
    MeshMaterialTextureReady
};

struct UnifiedPrefabLoadRequest
{
    PrefabSourceIdentity source;
    UnifiedPrefabLoadMode loadMode = UnifiedPrefabLoadMode::SceneRestore;
    UnifiedPrefabOwnerKind ownerKind = UnifiedPrefabOwnerKind::None;
    std::string ownerScopeId;
    UnifiedPrefabReadiness requiredReadiness = UnifiedPrefabReadiness::PrefabGraphOnly;
    bool allowPending = true;
};

UnifiedPrefabLoadRequest MakeSceneRestoreUnifiedPrefabLoadRequest(
    PrefabSourceIdentity source,
    std::string ownerScopeId);

struct UnifiedPrefabArtifactStamps
{
    std::string manifestStamp;
    std::string dependencyStamp;
    std::string prefabArtifactStamp;
    std::string rendererArtifactStamp;
};

struct PreparedPrefabCacheFreshnessRecord
{
    uint32_t schemaVersion = 0u;
    std::string runtimeCacheIdentity;
    std::string manifestStamp;
    std::string dependencyStamp;
    std::string prefabArtifactStamp;
    std::string rendererArtifactStamp;
    uint32_t prefabImporterVersion = 0u;
    uint32_t reflectionSchemaVersion = 0u;
    uint32_t serializationFormatVersion = 0u;
    uint32_t dependencyManifestVersion = 0u;
};

struct UnifiedPrefabLoadKey
{
    PrefabSourceIdentity source;
    UnifiedPrefabArtifactStamps stamps;
    std::string artifactIdentity;
    std::string prefabArtifactPath;
    std::string runtimeCacheIdentity;
    std::string manifestStamp;
    std::string dependencyStamp;
    std::string prefabArtifactStamp;
    std::string rendererArtifactStamp;
    bool rendererArtifactReadinessRequired = false;
    uint32_t prefabImporterVersion = 0u;
    uint32_t reflectionSchemaVersion = 0u;
    uint32_t serializationFormatVersion = 0u;
    uint32_t dependencyManifestVersion = 0u;

    bool operator==(const UnifiedPrefabLoadKey& other) const
    {
        return runtimeCacheIdentity == other.runtimeCacheIdentity;
    }
};

struct UnifiedPrefabLoadResult
{
    std::optional<NLS::Engine::PrefabArtifact> prefab;
    std::optional<UnifiedPrefabLoadKey> key;
    bool pending = false;
    bool rendererDependencyMissing = false;
    std::string diagnosticCode;
    std::string diagnosticMessage;
};

struct UnifiedPrefabSharedLoadResult
{
    std::shared_ptr<const NLS::Engine::PrefabArtifact> prefab;
    std::optional<UnifiedPrefabLoadKey> key;
    bool pending = false;
    bool rendererDependencyMissing = false;
    std::string diagnosticCode;
    std::string diagnosticMessage;
};

std::shared_ptr<const std::vector<ImportedPrefabRendererDependencyTemplate>>
TryGetImportedPrefabRendererDependencyTemplates(const UnifiedPrefabLoadKey& key);
std::optional<UnifiedPrefabLoadKey> TryGetImportedPrefabLoadKeyForArtifact(
    const NLS::Engine::PrefabArtifact& prefab);
#if defined(NLS_ENABLE_TEST_HOOKS)
void ClearModelTextureMappingDependencyFingerprintCacheForTesting();
size_t GetModelTextureMappingDependencyFingerprintScanCountForTesting();
size_t GetModelTextureMappingDependencyArtifactDatabaseLoadCountForTesting();
size_t GetModelTextureMappingDependencyMetaLoadCountForTesting();
size_t GetModelTextureMappingDependencySourcePathFallbackCountForTesting();
std::optional<std::string> ComputeModelTextureMappingDependencyFingerprintForTesting(
    const std::filesystem::path& projectRoot,
    const std::string& dependencyValue,
    const std::string& targetPlatform);
std::vector<std::optional<std::string>> ComputeModelTextureMappingDependencyFingerprintsForTesting(
    const std::filesystem::path& projectRoot,
    const std::vector<std::string>& dependencyValues,
    const std::string& targetPlatform);
#endif
class EditorAssetDragDropBridge
{
public:
    explicit EditorAssetDragDropBridge(std::filesystem::path projectAssetsPath);

    bool ImportModelIfNeeded(const std::string& resourcePath) const;
    EditorAssetDragDropBridgeResult DropModelAssetIntoHierarchy(
        const std::string& resourcePath,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId = {},
        PrefabInstanceRegistry* prefabInstanceRegistry = nullptr,
        NLS::Engine::GameObject* parent = nullptr,
        ImportProgressTracker* progressTracker = nullptr) const;
    EditorAssetDragDropBridgeResult DropModelAssetIntoHierarchyAsync(
        const std::string& resourcePath,
        NLS::Engine::Scene& scene,
        EditorAssetDragDropAsyncRequest request) const;
    EditorAssetDragDropBridgeResult DropImportedAssetHandleIntoHierarchy(
        const EditorAssetDragPayload& payload,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId = {},
        PrefabInstanceRegistry* prefabInstanceRegistry = nullptr,
        NLS::Engine::GameObject* parent = nullptr,
        ImportProgressTracker* progressTracker = nullptr) const;
    EditorAssetDragDropBridgeResult TryDropImportedAssetHandleFromHotCacheIntoHierarchy(
        const std::string& assetPath,
        const std::string& prefabSubAssetKey,
        NLS::Core::AssetId assetId,
        NLS::Core::AssetType assetType,
        const UnifiedPrefabLoadKey& hotCacheKey,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId = {},
        PrefabInstanceRegistry* prefabInstanceRegistry = nullptr,
        NLS::Engine::GameObject* parent = nullptr,
        ImportProgressTracker* progressTracker = nullptr,
        bool allowGraphOnlyPreview = false) const;
    EditorAssetDragDropBridgeResult DropImportedAssetHandleIntoHierarchyBlocking(
        const EditorAssetDragPayload& payload,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId = {},
        PrefabInstanceRegistry* prefabInstanceRegistry = nullptr,
        NLS::Engine::GameObject* parent = nullptr,
        ImportProgressTracker* progressTracker = nullptr) const;
    EditorAssetDragDropBridgeResult DropImportedPrefabArtifactIntoHierarchy(
        const EditorAssetDragPayload& payload,
        NLS::Engine::PrefabArtifact& prefab,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId = {},
        PrefabInstanceRegistry* prefabInstanceRegistry = nullptr,
        NLS::Engine::GameObject* parent = nullptr,
        ImportProgressTracker* progressTracker = nullptr) const;
    EditorAssetDragDropBridgeResult DropImportedPrefabArtifactIntoHierarchy(
        const EditorAssetDragPayload& payload,
        const NLS::Engine::PrefabArtifact& prefab,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId = {},
        PrefabInstanceRegistry* prefabInstanceRegistry = nullptr,
        NLS::Engine::GameObject* parent = nullptr,
        ImportProgressTracker* progressTracker = nullptr) const;
    std::optional<NLS::Engine::PrefabArtifact> TryLoadImportedPrefabArtifact(
        const std::string& assetPath,
        const std::string& prefabSubAssetKey) const;
    std::shared_ptr<const NLS::Engine::PrefabArtifact> TryLoadImportedPrefabArtifactShared(
        const std::string& assetPath,
        const std::string& prefabSubAssetKey) const;
    UnifiedPrefabLoadResult LoadUnifiedPrefab(
        const UnifiedPrefabLoadRequest& request) const;
    UnifiedPrefabSharedLoadResult LoadUnifiedPrefabShared(
        const UnifiedPrefabLoadRequest& request) const;
    bool PreloadImportedAssetHandlePrefabHotCache(
        const EditorAssetDragPayload& payload) const;
    std::optional<UnifiedPrefabLoadKey> BuildUnifiedPrefabLoadKey(
        const UnifiedPrefabLoadRequest& request) const;
    std::optional<UnifiedPrefabLoadKey> TryFindImportedPrefabHotCacheKey(
        const std::string& assetPath,
        const std::string& prefabSubAssetKey,
        NLS::Core::AssetId assetId,
        NLS::Core::AssetType assetType,
        UnifiedPrefabReadiness requiredReadiness = UnifiedPrefabReadiness::MeshMaterialTextureReady) const;
    bool IsImportedPrefabHotCacheKeyCurrent(
        const std::string& assetPath,
        const std::string& prefabSubAssetKey,
        NLS::Core::AssetId assetId,
        NLS::Core::AssetType assetType,
        const UnifiedPrefabLoadKey& hotCacheKey) const;
    // Cache-only prewarm for startup: loads L1/L2 prepared prefab cache without generating cold entries.
    bool TryPreloadExistingPreparedPrefabHotCache(
        const UnifiedPrefabLoadRequest& request) const;
    bool PreloadPreparedPrefabHotCache(
        const UnifiedPrefabLoadRequest& request) const;

private:
    std::filesystem::path ProjectRoot() const;
    std::string NormalizeResourcePath(const std::string& resourcePath) const;
    std::string DefaultGeneratedPrefabSubAssetKey(const std::string& assetPath) const;
    std::pair<std::string, std::string> NormalizePrefabResourcePath(const std::string& resourcePath) const;
    EditorAssetDragDropBridgeResult InstantiateImportedAsset(
        NLS::Engine::PrefabArtifact& prefab,
        const std::string& prefabSubAssetKey,
        NLS::Core::AssetType assetType,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId,
        PrefabInstanceRegistry* prefabInstanceRegistry,
        NLS::Engine::GameObject* parent,
        ImportProgressTracker* progressTracker = nullptr,
        const std::string& progressLabel = {}) const;
    EditorAssetDragDropBridgeResult InstantiateImportedAsset(
        const NLS::Engine::PrefabArtifact& prefab,
        const std::string& prefabSubAssetKey,
        NLS::Core::AssetType assetType,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId,
        PrefabInstanceRegistry* prefabInstanceRegistry,
        NLS::Engine::GameObject* parent,
        ImportProgressTracker* progressTracker = nullptr,
        const std::string& progressLabel = {},
        std::shared_ptr<const NLS::Engine::PrefabArtifact> sharedPrefab = nullptr) const;
    EditorAssetDragDropBridgeResult InstantiateImportedAsset(
        std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
        const std::string& assetPath,
        const std::string& prefabSubAssetKey,
        NLS::Core::AssetType assetType,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId,
        PrefabInstanceRegistry* prefabInstanceRegistry,
        NLS::Engine::GameObject* parent,
        ImportProgressTracker* progressTracker = nullptr,
        const std::string& progressLabel = {}) const;

    std::filesystem::path m_projectAssetsPath;
};

std::string NormalizeGeneratedPrefabSubAssetKeyForAssetPath(
    const std::string& assetPath,
    std::string subAssetKey,
    NLS::Core::AssetType assetType);

/**
 * @brief Starts the session ImportedAssetDB load in the background so the
 * first prefab load does not pay the full materialization on the main thread.
 * @param projectRoot Root of the project whose ArtifactDB should be warmed.
 */
void WarmSessionPrefabArtifactDatabase(const std::filesystem::path& projectRoot);

#if defined(NLS_ENABLE_TEST_HOOKS)
void ClearImportedPrefabHotCacheForTesting();
size_t GetImportedPrefabHotCacheEntryCountForTesting();
void ResetImportedPrefabInFlightLoadStatsForTesting();
size_t GetImportedPrefabInFlightSharedSubscriberCountForTesting();
void SetImportedPrefabInFlightLoadGateForTesting(bool paused);
bool WaitForImportedPrefabInFlightLoadOwnerForTesting(uint32_t timeoutMilliseconds);
bool ManifestDependenciesAreCurrentForTesting(
    const NLS::Core::ArtifactManifest& manifest,
    const NLS::Core::AssetMeta& meta,
    const std::filesystem::path& projectRoot,
    const std::filesystem::path& absoluteAssetPath);
PreparedPrefabCacheFreshnessRecord BuildPreparedPrefabCacheFreshnessRecordForTesting(
    const UnifiedPrefabLoadKey& key);
bool IsPreparedPrefabCacheFreshForTesting(
    const PreparedPrefabCacheFreshnessRecord& record,
    const UnifiedPrefabLoadKey& key);
#endif
}
