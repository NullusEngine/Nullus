#pragma once

#include "Assets/AssetDiagnostics.h"
#include "Assets/AssetId.h"
#include "Assets/AssetVersion.h"
#include "Engine/Assets/PrefabAsset.h"
#include "GameObject.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectGraphDocument.h"

#include <filesystem>
#include <functional>
#include <initializer_list>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <vector>

namespace NLS::Editor
{
enum class PrefabEditorOperationStatus
{
    Rejected,
    Failed,
    Committed
};

struct PrefabEditorDiagnostic
{
    std::string code;
    std::string message;
};

struct PrefabOverrideRecord
{
    NLS::Engine::ObjectId sourceObject;
    NLS::Engine::ObjectId instanceObject;
    std::string propertyPath;
    NLS::Engine::PatchOperation patch;
    std::optional<NLS::Engine::ObjectRecord> objectRecord;
    std::vector<NLS::Engine::ObjectRecord> objectRecords;
    std::string owningPrefabLayer;
    // Set only for an added GameObject override.  It is editor-session state
    // used to persist the source-added-object -> Scene-object correspondence;
    // it never enters the serialized patch payload.
    NLS::Engine::GameObject* liveAddedObject = nullptr;
};

struct PrefabStageState
{
    NLS::Core::AssetId prefabAssetId;
    std::string prefabAssetPath;
    std::string prefabSubAssetKey;
    bool loaded = false;
    bool dirty = false;
    bool editable = true;
    bool generatedReadOnly = false;
    NLS::Engine::GameObject* stageRoot = nullptr;
    NLS::Engine::ObjectGraphDocument openedGraph;
    // Source object IDs are the Prefab's durable identity.  Instantiation
    // binds them to a separate stage Scene namespace; retain that bridge so a
    // stage save can remap renamed/reordered objects by identity instead of
    // guessing from names or child order.
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectId> sourceToStageObject;
    std::unique_ptr<NLS::Engine::Scene> stageScene;
};

struct OpenPrefabStageRequest
{
    NLS::Engine::PrefabArtifact* prefab = nullptr;
    NLS::Core::AssetId prefabAssetId;
    std::string prefabSubAssetKey;
    bool generatedReadOnly = false;
    std::string prefabAssetPath;
};

struct PrefabVariantRequest
{
    NLS::Core::AssetId basePrefabAssetId;
    std::string basePrefabSubAssetKey;
    std::filesystem::path destinationPath;
    NLS::Core::AssetId newVariantAssetId;
};

struct PrefabReplaceSettings
{
    bool keepPropertyOverrides = true;
    bool keepAddedComponents = true;
    bool keepRemovedComponents = true;
    bool keepAddedGameObjects = true;
    bool keepRemovedGameObjects = true;
    bool changeRootNameToAssetName = true;
};

struct PrefabConvertSettings
{
    bool componentsNotMatchedBecomesOverride = false;
    bool gameObjectsNotMatchedBecomesOverride = false;
    bool recordPropertyOverridesOfMatches = false;
    bool changeRootNameToAssetName = true;
};

struct ReplacePrefabInstanceRequest
{
    const NLS::Engine::PrefabArtifact* newPrefab = nullptr;
    NLS::Core::AssetId newPrefabAssetId;
    std::string newPrefabSubAssetKey;
};

struct ConvertToPrefabInstanceRequest
{
    const NLS::Engine::PrefabArtifact* prefab = nullptr;
    NLS::Core::AssetId prefabAssetId;
    std::string prefabSubAssetKey;
    NLS::Core::AssetId sceneAssetId;
    NLS::Engine::GameObject* root = nullptr;
    std::string prefabAssetPath;
};

struct CreateEditableVariantRequest
{
    NLS::Engine::PrefabArtifact* basePrefab = nullptr;
    NLS::Core::AssetId basePrefabAssetId;
    std::string basePrefabSubAssetKey;
    std::filesystem::path destinationPath;
    NLS::Core::AssetId newVariantAssetId;
    bool baseIsGeneratedReadOnly = false;
    bool destinationExists = false;
};

struct PrefabUnpackResult
{
    NLS::Engine::GameObject* root = nullptr;
    std::vector<NLS::Engine::ObjectId> sceneOwnedObjects;
    std::vector<NLS::Engine::ObjectIdentifier> preservedAssetReferences;
};

struct PrefabInstanceRecord
{
    NLS::Core::AssetId prefabAssetId;
    NLS::Core::AssetId sceneAssetId;
    std::string prefabSubAssetKey;
    bool generatedReadOnly = false;
    bool unpacked = false;
    NLS::Engine::GameObject* instanceRoot = nullptr;
    NLS::Engine::ObjectGraphDocument sourceGraph;
    std::shared_ptr<const NLS::Engine::PrefabArtifact> sharedSourcePrefab;
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectId> sourceToInstance;
    std::unordered_map<const NLS::Engine::GameObject*, NLS::Engine::ObjectId> sourceByInstanceObject;
    std::vector<NLS::Engine::PatchOperation> localPatches;
    NLS::Engine::ObjectId preservedInstanceRootObject;
    std::vector<NLS::Engine::ObjectRecord> preservedAddedObjects;
    std::vector<NLS::Engine::PrefabInstanceObjectCorrespondence> preservedCorrespondence;
    std::vector<NLS::Engine::PrefabInstanceObjectCorrespondence> preservedAddedCorrespondence;
    std::vector<NLS::Engine::ObjectIdentifier> preservedAssetReferences;
    std::vector<NLS::Engine::PrefabResolvedAsset> preservedResolvedAssets;
    std::vector<PrefabInstanceRecord> nestedInstances;

    const NLS::Engine::ObjectGraphDocument& SourceGraph() const;
    const NLS::Engine::PrefabArtifact* SharedSourcePrefab() const;
    void UseSharedSourcePrefab(std::shared_ptr<const NLS::Engine::PrefabArtifact> prefab);
};

enum class PrefabHierarchyState
{
    None,
    Root,
    Child
};

enum class PrefabHierarchyColorToken
{
    Default,
    ConnectedRoot,
    ConnectedChild,
    Override,
    Missing,
    GeneratedReadOnly,
    Pending,
    Unpacked
};

struct PrefabHierarchyPresentation
{
    PrefabHierarchyState state = PrefabHierarchyState::None;
    PrefabHierarchyColorToken color = PrefabHierarchyColorToken::Default;
    NLS::Core::AssetId assetId;
    std::string subAssetKey;
    bool hasOverrides = false;
    bool missingAsset = false;
    bool generatedReadOnly = false;
    bool pendingResources = false;
    bool unpacked = false;
};

class PrefabInstanceRegistry
{
public:
    PrefabInstanceRecord& Register(PrefabInstanceRecord instance);
    void Clear();
    PrefabInstanceRecord* FindRootInstance(const NLS::Engine::GameObject& object);
    const PrefabInstanceRecord* FindRootInstance(const NLS::Engine::GameObject& object) const;
    bool RemoveRootInstance(const NLS::Engine::GameObject& object);
    bool RemoveObjectMapping(const NLS::Engine::GameObject& object);
    void MarkAssetMissing(NLS::Core::AssetId assetId, bool missing);
    void MarkAssetMissing(NLS::Core::AssetId assetId, const std::string& prefabSubAssetKey, bool missing);
    bool IsAssetMissing(NLS::Core::AssetId assetId, const std::string& prefabSubAssetKey) const;
    void MarkAssetPendingResources(NLS::Core::AssetId assetId, bool pending);
    void MarkAssetPendingResources(NLS::Core::AssetId assetId, const std::string& prefabSubAssetKey, bool pending);
    void MarkInstanceResourceFailure(const NLS::Engine::GameObject& instanceRoot, bool failed);
    void MarkInstancePendingResources(const NLS::Engine::GameObject& instanceRoot, bool pending);
    void ClearInstancePendingResourcesForPrefab(NLS::Core::AssetId assetId);
    PrefabInstanceRecord* FindInstance(const NLS::Engine::GameObject& object);
    const PrefabInstanceRecord* FindInstance(const NLS::Engine::GameObject& object) const;
    const std::deque<PrefabInstanceRecord>& GetInstances() const { return m_instances; }
    std::vector<PrefabInstanceRecord*> FindInstancesForPrefab(
        NLS::Core::AssetId prefabAssetId,
        const std::string& prefabSubAssetKey = {});
    PrefabHierarchyPresentation GetPresentation(const NLS::Engine::GameObject& object) const;
    // Monotonic identity for cache validation. Any registration, removal, or
    // mapping change invalidates derived per-instance caches even when the
    // deque element address is reused.
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

private:
    void BumpRevision();

    std::deque<PrefabInstanceRecord> m_instances;
    std::unordered_set<std::string> m_missingPrefabSources;
    std::unordered_set<std::string> m_pendingResourcePrefabSources;
    std::unordered_set<const NLS::Engine::GameObject*> m_failedResourceInstanceRoots;
    std::unordered_set<const NLS::Engine::GameObject*> m_pendingResourceInstanceRoots;
    uint64_t m_revision = 1u;
};

struct CreatePrefabFromSelectionRequest
{
    NLS::Engine::GameObject* selectedRoot = nullptr;
    std::vector<NLS::Engine::GameObject*> selectedRoots;
    NLS::Core::AssetId destinationAssetId;
    std::filesystem::path destinationPath;
};

struct InstantiatePrefabRequest
{
    NLS::Engine::PrefabArtifact* prefab = nullptr;
    NLS::Core::AssetId prefabAssetId;
    std::string prefabSubAssetKey;
    NLS::Core::AssetId sceneAssetId;
    bool deferAssetReferenceResolution = false;
    const NLS::Engine::PrefabArtifact* constPrefab = nullptr;
    bool synchronousAssetReferencePrewarm = false;
    bool skipDeferredAssetReferenceCacheLookup = false;
    // Optional canonical source path used to publish a scene-resident preview
    // snapshot after drag/drop instantiation.
    std::string prefabAssetPath;
    std::shared_ptr<const NLS::Engine::PrefabArtifact> sharedSourcePrefab;
};

struct PrefabEditorOperationResult
{
    PrefabEditorOperationStatus status = PrefabEditorOperationStatus::Failed;
    std::vector<PrefabEditorDiagnostic> diagnostics;
    std::optional<NLS::Engine::PrefabArtifact> artifact;
    std::optional<PrefabInstanceRecord> instance;
    std::optional<PrefabStageState> stage;
    std::optional<PrefabUnpackResult> unpack;
    NLS::Core::AssetId createdPrefabAssetId;
    std::filesystem::path createdPrefabPath;
    std::string prefabSourceText;
    std::vector<NLS::Core::AssetDependencyChange> dependencyChanges;
    std::vector<NLS::Core::AssetDependencyRecord> dependencyRefreshRequests;
};

class PrefabEditorWorkflow
{
public:
    PrefabEditorOperationResult CreatePrefabFromSelection(const CreatePrefabFromSelectionRequest& request) const;
    PrefabEditorOperationResult InstantiatePrefab(
        const InstantiatePrefabRequest& request,
        NLS::Engine::Scene& scene) const;
    PrefabEditorOperationResult ConnectExistingPrefabInstance(
        const InstantiatePrefabRequest& request,
        NLS::Engine::GameObject& root) const;
    std::vector<PrefabOverrideRecord> DiscoverOverrides(
        const NLS::Engine::PrefabArtifact& prefab,
        const PrefabInstanceRecord& instance) const;
    std::vector<PrefabOverrideRecord> DiscoverOverridesForObject(
        const NLS::Engine::PrefabArtifact& prefab,
        const PrefabInstanceRecord& instance,
        NLS::Engine::GameObject& liveObject,
        bool includeStoredLocalPatches = true) const;
    PrefabEditorOperationResult ApplySelectedOverride(
        NLS::Engine::PrefabArtifact& prefab,
        const PrefabOverrideRecord& overrideRecord) const;
    PrefabEditorOperationResult ApplyAllOverrides(
        NLS::Engine::PrefabArtifact& prefab,
        const std::vector<PrefabOverrideRecord>& overrides) const;
    PrefabEditorOperationResult RevertSelectedOverride(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PatchOperation& patch) const;
    PrefabEditorOperationResult RevertAllOverrides(PrefabInstanceRecord& instance) const;
    // Rebuild a connected instance from a freshly imported source while
    // preserving and replaying its local override patches. Inspector Undo
    // uses this instead of retaining pointers to components that a structural
    // override may replace.
    PrefabEditorOperationResult RefreshConnectedInstance(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& prefab) const;
    /**
     * @brief Records the instance's current live property modifications.
     * @param instance Connected instance whose local patches are replaced by the live diff.
     * @param prefab Current source prefab artifact to diff against.
     * @return Committed result carrying the updated instance record.
     */
    PrefabEditorOperationResult RecordPrefabInstancePropertyModifications(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& prefab) const;
    /**
     * @brief Replaces an instance's local patches and rebuilds it from the source.
     * @param instance Connected instance to modify.
     * @param prefab Current source prefab artifact.
     * @param modifications Modifications to store as the instance's local patches.
     * @return Committed result when the refreshed instance matches the modifications.
     */
    PrefabEditorOperationResult SetPrefabInstancePropertyModifications(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& prefab,
        const std::vector<NLS::Engine::PrefabPropertyModification>& modifications) const;
    /**
     * @brief Drops local patches whose source object no longer exists in the source prefab.
     * @param instance Connected instance to clean.
     * @param currentPrefab Current source prefab artifact to validate patch targets against.
     * @return Committed result carrying the cleaned instance record.
     */
    PrefabEditorOperationResult RemoveUnusedOverrides(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& currentPrefab) const;
    /**
     * @brief Reconnects an instance to a different prefab, matching objects by hierarchy.
     * @param instance Connected instance to reconnect; updated in place.
     * @param request Replacement prefab artifact and asset identity.
     * @param settings Which override classes survive the replacement.
     * @return Committed result carrying the reconnected instance record.
     */
    PrefabEditorOperationResult ReplacePrefabInstance(
        PrefabInstanceRecord& instance,
        const ReplacePrefabInstanceRequest& request,
        const PrefabReplaceSettings& settings) const;
    /**
     * @brief Connects a plain GameObject hierarchy to a prefab, matching objects by hierarchy.
     * @param request Prefab artifact, asset identity and plain root to connect.
     * @param settings Which unmatched objects and property differences become overrides.
     * @return Committed result carrying the new instance record.
     */
    PrefabEditorOperationResult ConvertToPrefabInstance(
        const ConvertToPrefabInstanceRequest& request,
        const PrefabConvertSettings& settings) const;
    PrefabEditorOperationResult OpenPrefabStage(const OpenPrefabStageRequest& request) const;
    void MarkStageDirty(PrefabStageState& stage) const;
    PrefabEditorOperationResult SavePrefabStage(
        PrefabStageState& stage,
        NLS::Engine::PrefabArtifact& prefab,
        PrefabInstanceRegistry* instanceRegistry = nullptr) const;
    PrefabEditorOperationResult DiscardPrefabStage(PrefabStageState& stage) const;
    PrefabEditorOperationResult CreateEditableVariant(const CreateEditableVariantRequest& request) const;
    PrefabEditorOperationResult ValidateNestedPrefabs(
        const std::vector<NLS::Engine::PrefabArtifact>& prefabs) const;
    PrefabEditorOperationResult UnpackPrefabInstance(PrefabInstanceRecord& instance) const;
    PrefabEditorOperationResult AggregatePrefabEditorDiagnostics(
        std::initializer_list<std::reference_wrapper<const PrefabEditorOperationResult>> operationResults,
        const std::vector<NLS::Engine::PrefabArtifact>& artifacts) const;
};
}
