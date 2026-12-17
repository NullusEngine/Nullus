#pragma once

#include "Assets/AssetMeta.h"
#include "Assets/PrefabEditorWorkflow.h"
#include "Eventing/Event.h"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace NLS::Editor
{
enum class PrefabAssetType
{
    NotAPrefab,
    Regular,
    Model,
    Variant,
    MissingAsset,
    Corrupt
};

enum class PrefabInstanceStatus
{
    NotAPrefab,
    Connected,
    Disconnected,
    MissingAsset,
    Invalid
};

enum class PrefabOverrideKind
{
    Property,
    DefaultOverride,
    AddedComponent,
    RemovedComponent,
    ReorderedComponent,
    AddedGameObject,
    RemovedGameObject,
    ReorderedGameObject,
    NestedPrefab,
    Unknown
};

enum class PrefabUnpackMode
{
    OutermostRoot,
    Completely
};

enum class PrefabDragReplaceAction : uint8_t
{
    Replace,
    ReplaceAndKeepOverrides,
    Reconnect,
    AddAsChild,
    Cancel
};

struct PrefabDragReplaceMenuItem
{
    std::string text;
    PrefabDragReplaceAction action = PrefabDragReplaceAction::Cancel;
    bool enabled = true;
    bool separator = false;
};

enum class PrefabObjectMatchMode
{
    NoMatchingPerformed,
    ByName,
    ByHierarchy
};

enum class PrefabOverridesOptions : uint32_t
{
    KeepAllPossibleOverrides = 0,
    ClearNonDefaultPropertyOverrides = 1,
    ClearAddedComponents = 2,
    ClearRemovedComponents = 4,
    ClearAddedGameObjects = 8,
    ClearRemovedGameObjects = 16,
    ClearAllOverridesExceptPropertyOverrides = ClearAddedComponents | ClearRemovedComponents |
        ClearAddedGameObjects | ClearRemovedGameObjects,
    ClearAllNonDefaultOverrides = ClearNonDefaultPropertyOverrides | ClearAllOverridesExceptPropertyOverrides
};

struct PrefabReplacingSettings
{
    PrefabObjectMatchMode objectMatchMode = PrefabObjectMatchMode::ByHierarchy;
    PrefabOverridesOptions prefabOverridesOptions = PrefabOverridesOptions::KeepAllPossibleOverrides;
    bool changeRootNameToAssetName = true;
    bool logInfo = false;
};

struct ConvertToPrefabInstanceSettings
{
    PrefabObjectMatchMode objectMatchMode = PrefabObjectMatchMode::ByHierarchy;
    bool componentsNotMatchedBecomesOverride = false;
    bool gameObjectsNotMatchedBecomesOverride = false;
    bool recordPropertyOverridesOfMatches = false;
    bool changeRootNameToAssetName = true;
    bool logInfo = false;
};

enum class PrefabOperationStatus
{
    Rejected,
    Failed,
    Committed
};

enum class PrefabEditorConnectionState
{
    NotAPrefab,
    Connected,
    MissingSource,
    Disconnected,
    Unpacked,
    Pending,
    Invalid
};

enum class PrefabEditorApplyAvailability
{
    Allowed,
    ReadOnlyRejected,
    Unsupported,
    Unavailable
};

enum class PrefabEditorResourceState
{
    Ready,
    Pending,
    Failed,
    Cancelled
};

struct PrefabDiagnostic
{
    std::string code;
    std::string message;
};

struct PrefabAssetQuery
{
    const NLS::Engine::PrefabArtifact* prefab = nullptr;
    bool generatedModelPrefab = false;
    bool missingAsset = false;
    bool corrupt = false;
    std::string prefabSubAssetKey;
};

struct PrefabInstanceQuery
{
    const PrefabInstanceRecord* instance = nullptr;
    bool assetExists = true;
    bool corrupt = false;
};

struct LoadPrefabContentsRequest
{
    NLS::Engine::PrefabArtifact* prefab = nullptr;
    NLS::Core::AssetId prefabAssetId;
    std::string prefabSubAssetKey;
    bool generatedReadOnly = false;
    std::string prefabAssetPath;
};

struct PrefabSourceIdentity
{
    std::string projectRootId;
    NLS::Core::AssetId sourceAssetId;
    std::string sourceAssetPath;
    std::string prefabSubAssetKey;
    NLS::Core::AssetType assetType = NLS::Core::AssetType::Unknown;
    std::string importerId;
    uint32_t importerVersion = 0u;

    bool operator==(const PrefabSourceIdentity& other) const
    {
        return projectRootId == other.projectRootId &&
            sourceAssetId == other.sourceAssetId &&
            sourceAssetPath == other.sourceAssetPath &&
            prefabSubAssetKey == other.prefabSubAssetKey &&
            assetType == other.assetType &&
            importerId == other.importerId &&
            importerVersion == other.importerVersion;
    }
};

PrefabSourceIdentity NormalizePrefabSourceIdentity(
    const std::filesystem::path& projectRoot,
    const std::string& sourceAssetPath,
    const std::string& prefabSubAssetKey,
    NLS::Core::AssetId sourceAssetId = {},
    NLS::Core::AssetType assetType = NLS::Core::AssetType::Unknown);

struct PrefabInstantiateRequest
{
    NLS::Engine::PrefabArtifact* prefab = nullptr;
    NLS::Core::AssetId prefabAssetId;
    std::string prefabSubAssetKey;
    NLS::Core::AssetId sceneAssetId;
    bool deferAssetReferenceResolution = false;
    const NLS::Engine::PrefabArtifact* constPrefab = nullptr;
    bool synchronousAssetReferencePrewarm = false;
    bool skipDeferredAssetReferenceCacheLookup = false;
};

struct PrefabOverrideDescriptor
{
    PrefabOverrideKind kind = PrefabOverrideKind::Unknown;
    NLS::Engine::ObjectId sourceObject;
    NLS::Engine::ObjectId instanceObject;
    std::string propertyPath;
    NLS::Engine::PatchOperation patch;
    std::optional<NLS::Engine::PropertyValue> baseValue;
    std::optional<NLS::Engine::PropertyValue> localValue;
    std::optional<NLS::Engine::ObjectRecord> objectRecord;
    std::vector<NLS::Engine::ObjectRecord> objectRecords;
    std::string owningPrefabLayer;
    bool canApply = false;
    bool canRevert = false;
    bool defaultOverride = false;
};

struct MissingPrefabRecoveryRecord
{
    NLS::Core::AssetId missingPrefabAssetId;
    std::string missingPrefabSubAssetKey;
    NLS::Engine::GameObject* preservedInstanceRoot = nullptr;
    std::vector<NLS::Engine::PatchOperation> preservedOverrides;
    std::vector<PrefabOverrideDescriptor> preservedOverrideRecords;
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectId> preservedSourceToInstance;
    std::unordered_map<const NLS::Engine::GameObject*, NLS::Engine::ObjectId> preservedSourceByInstanceObject;
};

struct PrefabOperationResult
{
    PrefabOperationStatus status = PrefabOperationStatus::Failed;
    std::vector<PrefabDiagnostic> diagnostics;
    std::optional<NLS::Engine::PrefabArtifact> artifact;
    std::optional<PrefabInstanceRecord> instance;
    std::optional<PrefabStageState> stage;
    std::optional<PrefabUnpackResult> unpack;
    NLS::Core::AssetId createdPrefabAssetId;
    std::filesystem::path createdPrefabPath;
    std::string prefabSourceText;
    std::vector<NLS::Core::AssetDependencyChange> dependencyChanges;
    std::vector<NLS::Core::AssetDependencyRecord> dependencyRefreshRequests;
    std::vector<NLS::Engine::ObjectIdentifier> preservedNestedPrefabLinks;
    std::vector<NLS::Engine::ObjectIdentifier> detachedNestedPrefabLinks;
};

struct PrefabApplyTarget
{
    NLS::Engine::PrefabArtifact* editablePrefab = nullptr;
    std::string prefabLayer;
    bool rejected = false;
    std::vector<PrefabDiagnostic> diagnostics;
};

struct PrefabEditorStateQuery
{
    const PrefabInstanceRecord* instance = nullptr;
    const NLS::Engine::PrefabArtifact* prefab = nullptr;
    bool sourceAssetExists = false;
    bool sourceCorrupt = false;
    bool resourcesPending = false;
    bool resourcesFailed = false;
    bool resourcesCancelled = false;
    bool unpacked = false;
    bool editableSourceArtifactContext = false;
    bool includeDefaultOverrides = true;
};

struct PrefabEditorState
{
    PrefabEditorConnectionState connectionState = PrefabEditorConnectionState::NotAPrefab;
    PrefabEditorApplyAvailability applyAvailability = PrefabEditorApplyAvailability::Unavailable;
    PrefabEditorResourceState resourceState = PrefabEditorResourceState::Ready;
    std::vector<PrefabDiagnostic> diagnostics;
    size_t overrideCount = 0u;
    bool hasOverrides = false;
    bool canRevert = false;
    bool generatedReadOnly = false;
    bool missingSource = false;
    bool pendingResources = false;
};

class PrefabUtilityFacade
{
public:
    /** @brief Invoked after a connected prefab instance has been refreshed from its source. */
    static Event<PrefabInstanceRecord&> PrefabInstanceUpdatedEvent;

    PrefabAssetType GetPrefabAssetType(const PrefabAssetQuery& query) const;
    PrefabInstanceStatus GetPrefabInstanceStatus(const PrefabInstanceQuery& query) const;
    PrefabEditorState GetPrefabEditorState(const PrefabEditorStateQuery& query) const;

    PrefabOperationResult SaveAsPrefabAsset(
        NLS::Engine::GameObject& root,
        NLS::Core::AssetId destinationAssetId,
        std::filesystem::path destinationPath) const;
    PrefabOperationResult SaveAsPrefabAssetAndConnect(
        NLS::Engine::GameObject& root,
        NLS::Core::AssetId destinationAssetId,
        std::filesystem::path destinationPath,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId) const;
    PrefabOperationResult InstantiatePrefab(
        const PrefabInstantiateRequest& request,
        NLS::Engine::Scene& scene) const;

    PrefabOperationResult LoadPrefabContents(const LoadPrefabContentsRequest& request) const;
    void MarkPrefabContentsDirty(PrefabStageState& stage) const;
    PrefabOperationResult SavePrefabContents(
        PrefabStageState& stage,
        NLS::Engine::PrefabArtifact& prefab,
        PrefabInstanceRegistry* instanceRegistry = nullptr) const;
    PrefabOperationResult UnloadPrefabContents(
        PrefabStageState& stage,
        bool saveBeforeUnload,
        NLS::Engine::PrefabArtifact* prefab = nullptr) const;

    PrefabOperationResult CreateVariant(const CreateEditableVariantRequest& request) const;
    std::vector<PrefabOverrideDescriptor> GetPrefabOverrides(
        const NLS::Engine::PrefabArtifact& prefab,
        const PrefabInstanceRecord& instance,
        bool includeDefaultOverrides) const;
    std::vector<PrefabOverrideDescriptor> GetPrefabOverridesForObject(
        const NLS::Engine::PrefabArtifact& prefab,
        const PrefabInstanceRecord& instance,
        NLS::Engine::GameObject& liveObject,
        bool includeDefaultOverrides) const;
    // Marker-only discovery for Inspector presentation. Override identities and
    // kinds are identical to GetPrefabOverridesForObject, but base/local values
    // are intentionally left unpopulated. Marker classification must never pay
    // for materializing values it does not render.
    std::vector<PrefabOverrideDescriptor> GetPrefabOverrideMarkersForObject(
        const NLS::Engine::PrefabArtifact& prefab,
        const PrefabInstanceRecord& instance,
        NLS::Engine::GameObject& liveObject,
        bool includeDefaultOverrides) const;
    PrefabOperationResult ApplySingleOverride(
        NLS::Engine::PrefabArtifact& prefab,
        const PrefabOverrideDescriptor& overrideRecord,
        bool targetGeneratedReadOnly = false) const;
    PrefabOperationResult ApplyOverrideGroup(
        NLS::Engine::PrefabArtifact& prefab,
        const std::vector<PrefabOverrideDescriptor>& overrides,
        bool targetGeneratedReadOnly = false) const;
    // Materializes overrides into an in-memory prefab view. This never writes
    // an asset and deliberately remains available for generated prefabs so an
    // Inspector Undo operation can reconstruct the pre-revert live state.
    PrefabOperationResult MaterializeOverrideView(
        NLS::Engine::PrefabArtifact& prefab,
        const std::vector<PrefabOverrideDescriptor>& overrides) const;
    PrefabOperationResult ApplyPrefabInstance(
        NLS::Engine::PrefabArtifact& prefab,
        const std::vector<PrefabOverrideDescriptor>& overrides,
        bool targetGeneratedReadOnly = false) const;
    PrefabApplyTarget ResolveNearestEditableApplyTarget(
        NLS::Engine::PrefabArtifact& candidatePrefab,
        const PrefabOverrideDescriptor& overrideRecord) const;
    PrefabOperationResult RevertSingleOverride(
        PrefabInstanceRecord& instance,
        const PrefabOverrideDescriptor& overrideRecord) const;
    PrefabOperationResult RevertOverrideGroup(
        PrefabInstanceRecord& instance,
        const std::vector<PrefabOverrideDescriptor>& overrides) const;
    PrefabOperationResult RevertPrefabInstance(PrefabInstanceRecord& instance) const;
    PrefabOperationResult RefreshConnectedInstance(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& prefab) const;
    /**
     * @brief Finds every registered instance root of a prefab asset.
     * @param registry Registry holding the instance records to search.
     * @param prefabAssetId Source prefab asset to find instances of.
     * @param prefabSubAssetKey Optional sub-asset filter; empty matches every sub-asset.
     * @return Live instance roots in registration order.
     */
    std::vector<NLS::Engine::GameObject*> FindAllInstancesOfPrefab(
        PrefabInstanceRegistry& registry,
        const NLS::Core::AssetId& prefabAssetId,
        const std::string& prefabSubAssetKey = {}) const;
    /**
     * @brief Creates an empty prefab asset holding a single empty GameObject.
     * @param destinationAssetId Asset id assigned to the new prefab asset.
     * @param destinationPath Destination asset path recorded on the result.
     * @return Committed result carrying the artifact and its source text; the caller writes the asset file.
 * @note CreateEmptyPrefab is obsolete in newer editor versions; this keeps the equivalent
 * one-call convenience.
     */
    PrefabOperationResult CreateEmptyPrefab(
        NLS::Core::AssetId destinationAssetId,
        const std::filesystem::path& destinationPath) const;
    /**
     * @brief Lists an instance's current property modifications.
     * @param prefab Current source prefab artifact.
     * @param instance Connected instance to inspect.
     * @param includeDefaultOverrides Whether default (unchanged) overrides are included.
     * @return Modifications in discovery order.
     */
    std::vector<NLS::Engine::PrefabPropertyModification> GetPropertyModifications(
        const NLS::Engine::PrefabArtifact& prefab,
        const PrefabInstanceRecord& instance,
        bool includeDefaultOverrides) const;
    /**
     * @brief Replaces an instance's property modifications and rebuilds it from the source.
     * @param instance Connected instance to modify.
     * @param prefab Current source prefab artifact.
     * @param modifications Modifications to store as the instance's local patches.
     * @return Committed result when the refreshed instance matches the modifications.
     */
    PrefabOperationResult SetPropertyModifications(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& prefab,
        const std::vector<NLS::Engine::PrefabPropertyModification>& modifications) const;
    /**
     * @brief Records the instance's current live values as its property modifications.
     * @param instance Connected instance whose local patches are replaced by the live diff.
     * @param prefab Current source prefab artifact to diff against.
     * @return Committed result carrying the updated instance record.
     */
    PrefabOperationResult RecordPrefabInstancePropertyModifications(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& prefab) const;
    /**
     * @brief Drops overrides whose source object no longer exists in the source prefab.
     * @param instance Connected instance to clean.
     * @param currentPrefab Current source prefab artifact to validate patch targets against.
     * @return Committed result carrying the cleaned instance record.
     */
    PrefabOperationResult RemoveUnusedOverrides(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& currentPrefab) const;
    /**
     * @brief Drops unused overrides from several instances.
     * @param instances Connected instances to clean; null entries are rejected.
     * @param currentPrefab Current source prefab artifact to validate patch targets against.
     * @return Aggregated result; committed only when every instance was cleaned.
     */
    PrefabOperationResult RemoveUnusedOverrides(
        std::span<PrefabInstanceRecord* const> instances,
        const NLS::Engine::PrefabArtifact& currentPrefab) const;
    /**
     * @brief Reconnects an instance to a different prefab by hierarchy matching.
     * @param instance Connected instance to reconnect; updated in place.
     * @param newPrefab Replacement prefab artifact.
     * @param newPrefabAssetId Asset id of the replacement prefab.
     * @param newPrefabSubAssetKey Sub-asset key of the replacement prefab.
     * @param settings Match mode and override retention flags; only ByHierarchy is supported.
     * @return Committed result carrying the reconnected instance record.
     */
    PrefabOperationResult ReplacePrefabAssetOfPrefabInstance(
        PrefabInstanceRecord& instance,
        const NLS::Engine::PrefabArtifact& newPrefab,
        const NLS::Core::AssetId& newPrefabAssetId,
        const std::string& newPrefabSubAssetKey,
        const PrefabReplacingSettings& settings = {}) const;
    /**
     * @brief Reconnects several instances to a different prefab by hierarchy matching.
     * @param instances Connected instances to reconnect; null entries are rejected.
     * @param newPrefab Replacement prefab artifact.
     * @param newPrefabAssetId Asset id of the replacement prefab.
     * @param newPrefabSubAssetKey Sub-asset key of the replacement prefab.
     * @param settings Match mode and override retention flags; only ByHierarchy is supported.
     * @return Aggregated result; committed only when every instance was reconnected.
     */
    PrefabOperationResult ReplacePrefabAssetOfPrefabInstances(
        std::span<PrefabInstanceRecord* const> instances,
        const NLS::Engine::PrefabArtifact& newPrefab,
        const NLS::Core::AssetId& newPrefabAssetId,
        const std::string& newPrefabSubAssetKey,
        const PrefabReplacingSettings& settings = {}) const;
    /**
     * @brief Connects a plain GameObject hierarchy to a prefab by hierarchy matching.
     * @param root Plain GameObject root to connect.
     * @param prefab Target prefab artifact.
     * @param prefabAssetId Asset id of the target prefab.
     * @param prefabSubAssetKey Sub-asset key of the target prefab.
     * @param sceneAssetId Owning scene asset, used for dependency tracking.
     * @param settings Match mode and unmatched-object handling; only ByHierarchy is supported.
     * @return Committed result carrying the new instance record.
     */
    PrefabOperationResult ConvertToPrefabInstance(
        NLS::Engine::GameObject& root,
        const NLS::Engine::PrefabArtifact& prefab,
        const NLS::Core::AssetId& prefabAssetId,
        const std::string& prefabSubAssetKey,
        const NLS::Core::AssetId& sceneAssetId,
        const ConvertToPrefabInstanceSettings& settings = {}) const;
    /**
     * @brief Connects several plain GameObject hierarchies to a prefab by hierarchy matching.
     * @param roots Plain GameObject roots to connect; null entries are rejected.
     * @param prefab Target prefab artifact.
     * @param prefabAssetId Asset id of the target prefab.
     * @param prefabSubAssetKey Sub-asset key of the target prefab.
     * @param sceneAssetId Owning scene asset, used for dependency tracking.
     * @param settings Match mode and unmatched-object handling; only ByHierarchy is supported.
     * @return Aggregated result; committed only when every root was connected.
     */
    PrefabOperationResult ConvertToPrefabInstances(
        std::span<NLS::Engine::GameObject* const> roots,
        const NLS::Engine::PrefabArtifact& prefab,
        const NLS::Core::AssetId& prefabAssetId,
        const std::string& prefabSubAssetKey,
        const NLS::Core::AssetId& sceneAssetId,
        const ConvertToPrefabInstanceSettings& settings = {}) const;
    /**
     * @brief Builds the drag-onto-object replace menu items for a single dropped-upon object.
     * @param droppedUpon Object the prefab was dragged upon.
     * @param prefab Dragged prefab artifact.
     * @param registry Registry used to classify the target as instance root, instance part, or plain object.
 * @return Menu items mirroring PrefabReplaceUtility; empty when the target is part of an
 * instance but not its root.
     */
    std::vector<PrefabDragReplaceMenuItem> GetDragReplaceMenuItems(
        NLS::Engine::GameObject& droppedUpon,
        const NLS::Engine::PrefabArtifact& prefab,
        PrefabInstanceRegistry& registry) const;
    /**
     * @brief Executes one drag-replace menu action against the dropped-upon object.
     * @param action Menu action to execute; AddAsChild and Cancel are handled by the caller.
     * @param droppedUpon Object the prefab was dragged upon.
     * @param prefab Dragged prefab artifact.
     * @param prefabAssetId Asset id of the dragged prefab.
     * @param prefabSubAssetKey Sub-asset key of the dragged prefab.
     * @param registry Registry updated with the resulting instance record.
     * @param sceneAssetId Owning scene asset, used for dependency tracking.
     * @return Operation result; AddAsChild and Cancel return Rejected here.
     */
    PrefabOperationResult ExecuteDragReplaceAction(
        PrefabDragReplaceAction action,
        NLS::Engine::GameObject& droppedUpon,
        const NLS::Engine::PrefabArtifact& prefab,
        const NLS::Core::AssetId& prefabAssetId,
        const std::string& prefabSubAssetKey,
        PrefabInstanceRegistry& registry,
        const NLS::Core::AssetId& sceneAssetId) const;
    std::optional<NLS::Engine::ObjectId> GetCorrespondingObjectFromSource(
        const PrefabInstanceRecord& instance,
        const NLS::Engine::GameObject& instanceObject) const;
    std::optional<NLS::Engine::ObjectId> GetOriginalSourceObject(
        const PrefabInstanceRecord& instance,
        const NLS::Engine::GameObject& instanceObject) const;
    NLS::Engine::GameObject* GetNearestPrefabInstanceRoot(
        const PrefabInstanceRecord& instance,
        const NLS::Engine::GameObject& instanceObject) const;
    NLS::Engine::GameObject* GetOutermostPrefabInstanceRoot(
        const PrefabInstanceRecord& instance,
        const NLS::Engine::GameObject& instanceObject) const;

    PrefabOperationResult ValidateNestedPrefabs(
        const std::vector<NLS::Engine::PrefabArtifact>& prefabs) const;
    MissingPrefabRecoveryRecord BuildMissingPrefabRecoveryRecord(
        const PrefabInstanceRecord& instance) const;
    MissingPrefabRecoveryRecord BuildMissingPrefabRecoveryRecord(
        const PrefabInstanceRecord& instance,
        const std::vector<PrefabOverrideDescriptor>& overrides) const;
    PrefabOperationResult UnpackPrefabInstance(
        PrefabInstanceRecord& instance,
        PrefabUnpackMode mode) const;
    void AnnotateSceneDocumentWithPrefabInstances(
        NLS::Engine::ObjectGraphDocument& sceneDocument,
        const NLS::Engine::Scene& scene,
        const PrefabInstanceRegistry& instanceRegistry) const;
    void NormalizeSceneDocumentPrefabAssetReferences(
        NLS::Engine::ObjectGraphDocument& sceneDocument,
        const PrefabInstanceRegistry& instanceRegistry) const;
    PrefabOperationResult RestorePrefabInstancesFromSceneDocument(
        const NLS::Engine::ObjectGraphDocument& sceneDocument,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId,
        PrefabInstanceRegistry& instanceRegistry,
        const std::function<std::optional<NLS::Engine::PrefabArtifact>(
            NLS::Core::AssetId,
            const std::string&)>& prefabResolver,
        bool synchronousAssetReferencePrewarm = true) const;
    PrefabOperationResult RestorePrefabInstancesFromSceneDocument(
        const NLS::Engine::ObjectGraphDocument& sceneDocument,
        NLS::Engine::Scene& scene,
        NLS::Core::AssetId sceneAssetId,
        PrefabInstanceRegistry& instanceRegistry,
        const std::function<std::shared_ptr<const NLS::Engine::PrefabArtifact>(
            NLS::Core::AssetId,
            const std::string&)>& prefabResolver,
        bool synchronousAssetReferencePrewarm = true) const;
};
}
