#include "Assets/PrefabUtilityFacade.h"
#include "Undo/EditorUndoService.h"
#include <ServiceLocator.h>

#include <algorithm>
#include <memory>
#include <unordered_map>
#include <unordered_set>

#include "Assets/EditorAssetPath.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Components/TransformComponent.h"
#include "Serialize/ObjectGraphWriter.h"

namespace NLS::Editor
{
namespace
{
using NLS::Engine::PrefabArtifact;
using NLS::Engine::PrefabOverridePatchKind;
using NLS::Engine::PrefabResolvedAsset;
using NLS::Engine::ObjectIdentifier;

std::string NormalizePrefabIdentityAssetPath(const std::string& sourceAssetPath)
{
    if (sourceAssetPath.empty() || sourceAssetPath.front() == ':')
        return {};

    auto normalized = NormalizeEditorAssetPath(sourceAssetPath);
    if (normalized == "Assets" || normalized.rfind("Assets/", 0u) == 0u)
        return normalized;
    return NormalizeEditorAssetPath(std::filesystem::path("Assets") / normalized);
}

PrefabOperationStatus ConvertStatus(PrefabEditorOperationStatus status)
{
    switch (status)
    {
    case PrefabEditorOperationStatus::Rejected:
        return PrefabOperationStatus::Rejected;
    case PrefabEditorOperationStatus::Failed:
        return PrefabOperationStatus::Failed;
    case PrefabEditorOperationStatus::Committed:
        return PrefabOperationStatus::Committed;
    default:
        return PrefabOperationStatus::Failed;
    }
}

PrefabOperationResult ConvertResult(PrefabEditorOperationResult result)
{
    PrefabOperationResult converted;
    converted.status = ConvertStatus(result.status);
    converted.artifact = std::move(result.artifact);
    converted.instance = std::move(result.instance);
    converted.stage = std::move(result.stage);
    converted.unpack = std::move(result.unpack);
    converted.createdPrefabAssetId = result.createdPrefabAssetId;
    converted.createdPrefabPath = std::move(result.createdPrefabPath);
    converted.prefabSourceText = std::move(result.prefabSourceText);
    converted.dependencyChanges = std::move(result.dependencyChanges);
    converted.dependencyRefreshRequests = std::move(result.dependencyRefreshRequests);

    converted.diagnostics.reserve(result.diagnostics.size());
    for (auto& diagnostic : result.diagnostics)
        converted.diagnostics.push_back({std::move(diagnostic.code), std::move(diagnostic.message)});
    return converted;
}

void AddDiagnostic(
    PrefabOperationResult& result,
    std::string code,
    std::string message)
{
    result.diagnostics.push_back({std::move(code), std::move(message)});
}

void AddDiagnostic(
    PrefabEditorState& state,
    std::string code,
    std::string message)
{
    state.diagnostics.push_back({std::move(code), std::move(message)});
}

const PrefabResolvedAsset* FindResolvedAssetForSerializedReference(
    const std::vector<PrefabResolvedAsset>& resolvedAssets,
    const ObjectIdentifier& reference)
{
    const auto assetId = NLS::Core::AssetId(reference.guid);
    for (const auto& resolved : resolvedAssets)
    {
        if (resolved.assetId != assetId || resolved.subAssetKey.empty())
            continue;

        const auto expectedFileId = NLS::Engine::MakeLocalIdentifierInFile(
            reference.guid,
            resolved.subAssetKey);
        if (expectedFileId != reference.localIdentifierInFile)
            continue;

        return &resolved;
    }
    return nullptr;
}

void NormalizeAssetReferenceValue(
    NLS::Engine::PropertyValue& value,
    const std::vector<PrefabResolvedAsset>& resolvedAssets)
{
    switch (value.GetKind())
    {
    case NLS::Engine::PropertyValue::Kind::ObjectReference:
    {
        auto reference = value.GetObjectReference();
        if (!reference.guid.IsValid())
            return;

        const auto* resolved = FindResolvedAssetForSerializedReference(resolvedAssets, reference);
        if (resolved == nullptr || reference.filePath == resolved->subAssetKey)
            return;

        reference.filePath = resolved->subAssetKey;
        value = NLS::Engine::PropertyValue::ObjectReference(std::move(reference));
        break;
    }
    case NLS::Engine::PropertyValue::Kind::Array:
    {
        auto items = value.GetArray();
        for (auto& item : items)
            NormalizeAssetReferenceValue(item, resolvedAssets);
        value = NLS::Engine::PropertyValue::Array(std::move(items));
        break;
    }
    case NLS::Engine::PropertyValue::Kind::Object:
    {
        auto properties = value.GetObject();
        for (auto& property : properties)
            NormalizeAssetReferenceValue(property.second, resolvedAssets);
        value = NLS::Engine::PropertyValue::Object(std::move(properties));
        break;
    }
    default:
        break;
    }
}

void NormalizeAssetReferencesInDocument(
    NLS::Engine::ObjectGraphDocument& document,
    const std::vector<PrefabResolvedAsset>& resolvedAssets)
{
    if (resolvedAssets.empty())
        return;

    for (auto& object : document.objects)
    {
        for (auto& property : object.properties)
            NormalizeAssetReferenceValue(property.value, resolvedAssets);
    }
}

void NormalizePrefabInstanceAssetReferences(
    NLS::Engine::ObjectGraphDocument& document,
    const PrefabInstanceRecord& instance)
{
    NormalizeAssetReferencesInDocument(document, instance.preservedResolvedAssets);
    for (const auto& nested : instance.nestedInstances)
        NormalizePrefabInstanceAssetReferences(document, nested);
}

PrefabOverrideKind ConvertOverrideKind(PrefabOverridePatchKind kind)
{
    switch (kind)
    {
    case PrefabOverridePatchKind::Property:
        return PrefabOverrideKind::Property;
    case PrefabOverridePatchKind::DefaultOverride:
        return PrefabOverrideKind::DefaultOverride;
    case PrefabOverridePatchKind::AddedComponent:
        return PrefabOverrideKind::AddedComponent;
    case PrefabOverridePatchKind::RemovedComponent:
        return PrefabOverrideKind::RemovedComponent;
    case PrefabOverridePatchKind::ReorderedComponent:
        return PrefabOverrideKind::ReorderedComponent;
    case PrefabOverridePatchKind::AddedGameObject:
        return PrefabOverrideKind::AddedGameObject;
    case PrefabOverridePatchKind::RemovedGameObject:
    case PrefabOverridePatchKind::RemovedObject:
        return PrefabOverrideKind::RemovedGameObject;
    case PrefabOverridePatchKind::ReorderedGameObject:
        return PrefabOverrideKind::ReorderedGameObject;
    case PrefabOverridePatchKind::NestedPrefab:
        return PrefabOverrideKind::NestedPrefab;
    default:
        return PrefabOverrideKind::Unknown;
    }
}

PrefabOverrideKind ClassifyOverrideKind(
    const PrefabOverrideRecord& overrideRecord,
    bool includeDefaultOverrides)
{
    return ConvertOverrideKind(NLS::Engine::ClassifyPrefabOverridePatch(
        overrideRecord.patch,
        includeDefaultOverrides));
}

std::vector<PrefabOverrideDescriptor> DescribeEditorOverrides(
    const PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    const std::vector<PrefabOverrideRecord>& editorOverrides,
    const bool includeDefaultOverrides)
{
    std::vector<PrefabOverrideDescriptor> overrides;
    overrides.reserve(editorOverrides.size());

    for (const auto& editorOverride : editorOverrides)
    {
        PrefabOverrideDescriptor overrideRecord;
        overrideRecord.kind = ClassifyOverrideKind(editorOverride, includeDefaultOverrides);
        if (!includeDefaultOverrides && overrideRecord.kind == PrefabOverrideKind::DefaultOverride)
            continue;

        overrideRecord.sourceObject = editorOverride.sourceObject;
        overrideRecord.instanceObject = editorOverride.instanceObject;
        overrideRecord.propertyPath = editorOverride.propertyPath;
        overrideRecord.patch = editorOverride.patch;
        overrideRecord.objectRecord = editorOverride.objectRecord;
        overrideRecord.objectRecords = editorOverride.objectRecords;
        overrideRecord.owningPrefabLayer = editorOverride.owningPrefabLayer;
        const auto propertyModification = NLS::Engine::BuildPrefabPropertyModification(
            prefab,
            editorOverride.sourceObject,
            editorOverride.instanceObject,
            editorOverride.propertyPath,
            editorOverride.patch,
            editorOverride.owningPrefabLayer,
            includeDefaultOverrides);
        overrideRecord.defaultOverride = propertyModification.defaultOverride;
        overrideRecord.canApply = instance.prefabAssetId.IsValid();
        overrideRecord.canRevert = true;
        overrideRecord.baseValue = propertyModification.baseValue;
        overrideRecord.localValue = propertyModification.localValue;

        overrides.push_back(std::move(overrideRecord));
    }
    return overrides;
}

// Inspector markers only need the override identity and kind. Resolving
// base/local values copies arbitrary property payloads (arrays and nested
// objects included) and performs a full source-graph lookup per override, so
// marker refresh deliberately skips it.
std::vector<PrefabOverrideDescriptor> DescribeEditorOverrideMarkers(
    const PrefabInstanceRecord& instance,
    const std::vector<PrefabOverrideRecord>& editorOverrides,
    const bool includeDefaultOverrides)
{
    std::vector<PrefabOverrideDescriptor> overrides;
    overrides.reserve(editorOverrides.size());

    for (const auto& editorOverride : editorOverrides)
    {
        PrefabOverrideDescriptor overrideRecord;
        overrideRecord.kind = ClassifyOverrideKind(editorOverride, includeDefaultOverrides);
        if (!includeDefaultOverrides && overrideRecord.kind == PrefabOverrideKind::DefaultOverride)
            continue;

        overrideRecord.sourceObject = editorOverride.sourceObject;
        overrideRecord.instanceObject = editorOverride.instanceObject;
        overrideRecord.propertyPath = editorOverride.propertyPath;
        overrideRecord.patch = editorOverride.patch;
        overrideRecord.objectRecord = editorOverride.objectRecord;
        overrideRecord.objectRecords = editorOverride.objectRecords;
        overrideRecord.owningPrefabLayer = editorOverride.owningPrefabLayer;
        overrideRecord.defaultOverride = overrideRecord.kind == PrefabOverrideKind::DefaultOverride;
        overrideRecord.canApply = instance.prefabAssetId.IsValid();
        overrideRecord.canRevert = true;

        overrides.push_back(std::move(overrideRecord));
    }
    return overrides;
}

PrefabOverrideRecord ToEditorOverride(const PrefabOverrideDescriptor& overrideRecord)
{
    PrefabOverrideRecord editorOverride;
    editorOverride.sourceObject = overrideRecord.sourceObject;
    editorOverride.instanceObject = overrideRecord.instanceObject;
    editorOverride.propertyPath = overrideRecord.propertyPath;
    editorOverride.patch = overrideRecord.patch;
    editorOverride.objectRecord = overrideRecord.objectRecord;
    editorOverride.objectRecords = overrideRecord.objectRecords;
    editorOverride.owningPrefabLayer = overrideRecord.owningPrefabLayer;
    return editorOverride;
}

std::vector<PrefabOverrideRecord> ToEditorOverrides(
    const std::vector<PrefabOverrideDescriptor>& overrides)
{
    std::vector<PrefabOverrideRecord> converted;
    converted.reserve(overrides.size());
    for (const auto& overrideRecord : overrides)
        converted.push_back(ToEditorOverride(overrideRecord));
    return converted;
}

bool IsGeneratedModelPrefab(const PrefabArtifact& prefab)
{
    return prefab.generatedModelPrefab;
}

const NLS::Engine::PropertyRecord* FindProperty(
    const NLS::Engine::ObjectRecord& record,
    const char* name)
{
    for (const auto& property : record.properties)
    {
        if (property.name == name)
            return &property;
    }
    return nullptr;
}

NLS::Engine::PropertyRecord* FindMutableProperty(
    NLS::Engine::ObjectRecord& record,
    const char* name)
{
    for (auto& property : record.properties)
    {
        if (property.name == name)
            return &property;
    }
    return nullptr;
}

const NLS::Engine::ObjectRecord* FindObjectRecord(
    const NLS::Engine::ObjectGraphDocument& graph,
    const NLS::Engine::ObjectId& id)
{
    for (const auto& record : graph.objects)
    {
        if (record.id == id)
            return &record;
    }
    return nullptr;
}

NLS::Engine::ObjectRecord* FindMutableObjectRecord(
    NLS::Engine::ObjectGraphDocument& graph,
    const NLS::Engine::ObjectId& id)
{
    for (auto& record : graph.objects)
    {
        if (record.id == id)
            return &record;
    }
    return nullptr;
}

bool ScenePrefabRecordIsGeneratedReadOnly(
    const NLS::Engine::ObjectRecord& record)
{
    if (const auto* property = FindProperty(record, "scenePrefabGeneratedReadOnly");
        property != nullptr &&
        property->value.GetKind() == NLS::Engine::PropertyValue::Kind::Bool)
    {
        return property->value.GetBool();
    }
    return true;
}

void RegisterScenePrefabRecoveryInstance(
    PrefabInstanceRegistry& instanceRegistry,
    NLS::Engine::GameObject& sceneRoot,
    NLS::Core::AssetId sceneAssetId,
    NLS::Core::AssetId prefabAssetId,
    const std::string& prefabSubAssetKey,
    const bool generatedReadOnly,
    const NLS::Engine::PrefabInstanceRecord* preservedPrefabInstance = nullptr)
{
    constexpr std::string_view kMissingSuffix = " (missing)";
    if (!sceneRoot.GetName().ends_with(kMissingSuffix))
        sceneRoot.SetName(sceneRoot.GetName() + std::string(kMissingSuffix));

    std::function<void(NLS::Engine::GameObject&)> suppressStaleRendering =
        [&](NLS::Engine::GameObject& object)
    {
        if (auto* meshFilter = object.GetComponent<NLS::Engine::MeshFilter>())
            meshFilter->SetMeshReference({});
        if (auto* meshRenderer = object.GetComponent<NLS::Engine::MeshRenderer>())
        {
            meshRenderer->RemoveAllMaterials();
            meshRenderer->SetTransientRenderingSuppressed(true);
        }

        for (auto* child : object.GetChildren())
        {
            if (child)
                suppressStaleRendering(*child);
        }
    };
    suppressStaleRendering(sceneRoot);

    PrefabInstanceRecord recoveryInstance;
    recoveryInstance.prefabAssetId = prefabAssetId;
    recoveryInstance.sceneAssetId = sceneAssetId;
    recoveryInstance.prefabSubAssetKey = prefabSubAssetKey;
    recoveryInstance.generatedReadOnly = generatedReadOnly;
    recoveryInstance.instanceRoot = &sceneRoot;
    if (preservedPrefabInstance)
    {
        recoveryInstance.localPatches = preservedPrefabInstance->modifications;
        recoveryInstance.preservedInstanceRootObject = preservedPrefabInstance->instanceRoot;
        recoveryInstance.preservedAddedObjects = preservedPrefabInstance->addedObjects;
        recoveryInstance.preservedCorrespondence = preservedPrefabInstance->correspondence;
        recoveryInstance.preservedAddedCorrespondence = preservedPrefabInstance->addedCorrespondence;
    }
    instanceRegistry.Register(std::move(recoveryInstance));
    instanceRegistry.MarkAssetMissing(prefabAssetId, prefabSubAssetKey, true);
}

void RegisterScenePrefabRecoveryInstance(
    PrefabInstanceRegistry& instanceRegistry,
    NLS::Engine::GameObject& sceneRoot,
    NLS::Core::AssetId sceneAssetId,
    NLS::Core::AssetId prefabAssetId,
    const std::string& prefabSubAssetKey,
    const NLS::Engine::ObjectRecord& rootRecord)
{
    RegisterScenePrefabRecoveryInstance(
        instanceRegistry,
        sceneRoot,
        sceneAssetId,
        prefabAssetId,
        prefabSubAssetKey,
        ScenePrefabRecordIsGeneratedReadOnly(rootRecord));
}

std::unordered_map<const NLS::Engine::GameObject*, NLS::Engine::ObjectId> BuildSceneObjectIdsByObject(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    const NLS::Engine::Scene& scene)
{
    std::unordered_map<const NLS::Engine::GameObject*, NLS::Engine::ObjectId> idsByObject;
    idsByObject.reserve(scene.GetGameObjects().size());
    for (const auto* sceneObject : scene.GetGameObjects())
    {
        if (sceneObject == nullptr)
            continue;

        const auto id = NLS::Engine::PersistentManager::Instance().FindObjectGraphId(
            scene,
            *sceneObject);
        if (!id.has_value())
            continue;

        const auto* record = FindObjectRecord(sceneDocument, *id);
        if (record == nullptr || !NLS::Engine::IsReferenceableRecordState(record->state))
            continue;

        idsByObject.emplace(sceneObject, *id);
    }
    return idsByObject;
}

std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*> BuildSceneObjectsByObjectId(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    NLS::Engine::Scene& scene)
{
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*> objectsById;
    objectsById.reserve(scene.GetGameObjects().size());
    for (auto* sceneObject : scene.GetGameObjects())
    {
        if (sceneObject == nullptr)
            continue;

        const auto id = NLS::Engine::PersistentManager::Instance().FindObjectGraphId(
            scene,
            *sceneObject);
        if (!id.has_value())
            continue;

        const auto* record = FindObjectRecord(sceneDocument, *id);
        if (record == nullptr || !NLS::Engine::IsReferenceableRecordState(record->state))
            continue;

        objectsById.emplace(*id, sceneObject);
    }
    return objectsById;
}

std::vector<NLS::Engine::PrefabInstanceObjectCorrespondence> BuildPrefabInstanceCorrespondence(
    const PrefabInstanceRecord& instance,
    const std::unordered_map<const NLS::Engine::GameObject*, NLS::Engine::ObjectId>& sceneObjectIdsByObject)
{
    std::vector<NLS::Engine::PrefabInstanceObjectCorrespondence> correspondence;
    correspondence.reserve(instance.sourceByInstanceObject.size());
    for (const auto& mapping : instance.sourceByInstanceObject)
    {
        const auto sceneObject = sceneObjectIdsByObject.find(mapping.first);
        if (sceneObject == sceneObjectIdsByObject.end())
            continue;

        correspondence.push_back({mapping.second, sceneObject->second});
    }

    std::sort(
        correspondence.begin(),
        correspondence.end(),
        [](const auto& lhs, const auto& rhs)
        {
            return lhs.sourceObject < rhs.sourceObject;
        });
    return correspondence;
}

std::optional<std::string> ReadStringProperty(
    const NLS::Engine::ObjectRecord& record,
    const char* propertyName)
{
    const auto* property = FindProperty(record, propertyName);
    if (!property || property->value.GetKind() != NLS::Engine::PropertyValue::Kind::String)
        return std::nullopt;

    return property->value.GetString();
}

void CollectOwnedObjectIds(
    const NLS::Engine::PropertyValue& value,
    std::vector<NLS::Engine::ObjectId>& ownedObjects)
{
    switch (value.GetKind())
    {
    case NLS::Engine::PropertyValue::Kind::OwnedReference:
        ownedObjects.push_back(value.GetObjectId());
        break;
    case NLS::Engine::PropertyValue::Kind::Array:
        for (const auto& item : value.GetArray())
            CollectOwnedObjectIds(item, ownedObjects);
        break;
    case NLS::Engine::PropertyValue::Kind::Object:
        for (const auto& property : value.GetObject())
            CollectOwnedObjectIds(property.second, ownedObjects);
        break;
    default:
        break;
    }
}

std::vector<NLS::Engine::ObjectId> ReadOwnedReferences(
    const NLS::Engine::ObjectRecord& record,
    const char* propertyName)
{
    const auto* property = FindProperty(record, propertyName);
    if (!property || property->value.GetKind() != NLS::Engine::PropertyValue::Kind::Array)
        return {};

    std::vector<NLS::Engine::ObjectId> references;
    for (const auto& value : property->value.GetArray())
    {
        if (value.GetKind() == NLS::Engine::PropertyValue::Kind::OwnedReference)
            references.push_back(value.GetObjectId());
    }
    return references;
}

nlohmann::json ConvertPropertyValueToJson(
    const NLS::Engine::PropertyValue& value)
{
    using NLS::Engine::PropertyValue;

    switch (value.GetKind())
    {
    case PropertyValue::Kind::Null:
        return nullptr;
    case PropertyValue::Kind::Bool:
        return value.GetBool();
    case PropertyValue::Kind::Integer:
        return value.GetInteger();
    case PropertyValue::Kind::Number:
        return value.GetNumber();
    case PropertyValue::Kind::String:
        return value.GetString();
    case PropertyValue::Kind::Guid:
        return value.GetGuid().ToString();
    case PropertyValue::Kind::Array:
    {
        nlohmann::json output = nlohmann::json::array();
        for (const auto& item : value.GetArray())
            output.push_back(ConvertPropertyValueToJson(item));
        return output;
    }
    case PropertyValue::Kind::Object:
    {
        nlohmann::json output = nlohmann::json::object();
        for (const auto& property : value.GetObject())
            output[property.first] = ConvertPropertyValueToJson(property.second);
        return output;
    }
    default:
        return nullptr;
    }
}

bool IsTransformProperty(const std::string& propertyName)
{
    return propertyName == "localPosition" ||
        propertyName == "localRotation" ||
        propertyName == "localScale";
}

void ApplyTransformProperty(
    NLS::Engine::TransformComponent& transform,
    const std::string& propertyName,
    const NLS::Engine::PropertyValue& value)
{
    if (!IsTransformProperty(propertyName))
        return;

    const auto field = transform.GetType().GetField(propertyName);
    if (!field.IsValid() || field.IsReadOnly())
        return;

    auto instance = NLS::meta::Variant(&transform, NLS::meta::variant_policy::WrapObject {});
    auto fieldValue = field.GetType().DeserializeJson(NLS::Json(ConvertPropertyValueToJson(value)));
    field.SetValue(instance, fieldValue);
}

std::optional<NLS::Engine::ObjectId> ApplySceneTransformRecord(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    const NLS::Engine::ObjectRecord& rootRecord,
    NLS::Engine::TransformComponent& transform)
{
    static const std::string transformTypeName =
        NLS_TYPEOF(NLS::Engine::TransformComponent).GetName();

    for (const auto& componentId : ReadOwnedReferences(rootRecord, "components"))
    {
        const auto* componentRecord = FindObjectRecord(sceneDocument, componentId);
        if (!componentRecord || componentRecord->typeName != transformTypeName)
            continue;

        for (const auto& property : componentRecord->properties)
            ApplyTransformProperty(transform, property.name, property.value);
        return componentRecord->id;
    }
    return std::nullopt;
}

void ApplyMissingPrefabTransformModifications(
    const NLS::Engine::PrefabInstanceRecord& prefabInstance,
    const NLS::Engine::ObjectId& rootTransformRecordId,
    NLS::Engine::TransformComponent& transform)
{
    for (const auto& modification : prefabInstance.modifications)
    {
        if (modification.type != NLS::Engine::PatchOperationType::ReplaceProperty)
            continue;
        if (modification.target != rootTransformRecordId)
            continue;

        ApplyTransformProperty(transform, modification.property, modification.value);
    }
}

std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectId> BuildSourceToSceneObjectMap(
    const NLS::Engine::PrefabInstanceRecord& prefabInstance)
{
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectId> sceneBySource;
    sceneBySource.emplace(prefabInstance.instanceRoot, prefabInstance.instanceRoot);
    for (const auto& mapping : prefabInstance.correspondence)
        sceneBySource.emplace(mapping.sourceObject, mapping.instanceObject);
    return sceneBySource;
}

std::optional<NLS::Engine::ObjectId> FindMatchingSceneAddedObject(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectRecord*>& recordsById,
    const NLS::Engine::PrefabInstanceRecord& prefabInstance,
    const NLS::Engine::PatchOperation& operation)
{
    if (operation.type != NLS::Engine::PatchOperationType::InsertOwned)
        return std::nullopt;

    const auto sourceToScene = BuildSourceToSceneObjectMap(prefabInstance);
    const auto sceneOwner = sourceToScene.find(operation.target);
    if (sceneOwner == sourceToScene.end())
        return std::nullopt;

    const auto sceneOwnerRecord = recordsById.find(sceneOwner->second);
    if (sceneOwnerRecord == recordsById.end() || !sceneOwnerRecord->second)
        return std::nullopt;

    const auto addedObject = std::find_if(
        prefabInstance.addedObjects.begin(),
        prefabInstance.addedObjects.end(),
        [&operation](const auto& record)
        {
            return record.id == operation.object;
        });
    if (addedObject == prefabInstance.addedObjects.end())
        return std::nullopt;

    std::vector<NLS::Engine::ObjectId> candidates;
    if (operation.property == "children")
    {
        for (const auto& sceneObject : sceneDocument.objects)
        {
            const auto* parentProperty = FindProperty(sceneObject, "parent");
            if (!parentProperty ||
                parentProperty->value.GetKind() != NLS::Engine::PropertyValue::Kind::ObjectReference)
            {
                continue;
            }

            const auto parentId = sceneDocument.ResolveObjectReference(parentProperty->value.GetObjectReference());
            if (parentId.has_value() && *parentId == sceneOwner->second)
                candidates.push_back(sceneObject.id);
        }
    }
    else
    {
        candidates = ReadOwnedReferences(*sceneOwnerRecord->second, operation.property.c_str());
    }

    const auto expectedName = ReadStringProperty(*addedObject, "name").value_or(addedObject->debugName);
    for (const auto& candidateId : candidates)
    {
        const auto candidate = recordsById.find(candidateId);
        if (candidate == recordsById.end() || !candidate->second)
            continue;

        if (candidate->second->typeName != addedObject->typeName)
            continue;

        const auto candidateName = ReadStringProperty(*candidate->second, "name").value_or(candidate->second->debugName);
        if (candidateName == expectedName)
            return candidateId;
    }

    if (operation.hasIndex && operation.index < candidates.size())
        return candidates[operation.index];
    return std::nullopt;
}

void MarkOwnedPlaceholderSubtreeStripped(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectRecord*>& recordsById,
    const NLS::Engine::ObjectId& objectId,
    std::unordered_set<NLS::Engine::ObjectId>& visitedObjects)
{
    if (!visitedObjects.insert(objectId).second)
        return;

    const auto foundRecord = recordsById.find(objectId);
    if (foundRecord == recordsById.end() || !foundRecord->second)
        return;

    auto* record = foundRecord->second;
    record->state = NLS::Engine::ObjectRecordState::Stripped;

    std::vector<NLS::Engine::ObjectId> ownedObjects;
    for (const auto& property : record->properties)
        CollectOwnedObjectIds(property.value, ownedObjects);

    for (const auto& ownedObject : ownedObjects)
        MarkOwnedPlaceholderSubtreeStripped(sceneDocument, recordsById, ownedObject, visitedObjects);

    for (const auto& candidate : recordsById)
    {
        if (!candidate.second)
            continue;

        const auto* parentProperty = FindProperty(*candidate.second, "parent");
        if (!parentProperty ||
            parentProperty->value.GetKind() != NLS::Engine::PropertyValue::Kind::ObjectReference)
        {
            continue;
        }

        const auto parentId = sceneDocument.ResolveObjectReference(parentProperty->value.GetObjectReference());
        if (parentId.has_value() && *parentId == objectId)
            MarkOwnedPlaceholderSubtreeStripped(sceneDocument, recordsById, candidate.first, visitedObjects);
    }
}

void MarkPrefabInstancePlaceholdersStripped(
    NLS::Engine::ObjectGraphDocument& sceneDocument,
    const NLS::Engine::PrefabInstanceRecord& prefabInstance)
{
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectRecord*> recordsById;
    recordsById.reserve(sceneDocument.objects.size());
    for (auto& record : sceneDocument.objects)
        recordsById.emplace(record.id, &record);

    std::unordered_set<NLS::Engine::ObjectId> strippedObjects;
    strippedObjects.insert(prefabInstance.instanceRoot);
    for (const auto& mapping : prefabInstance.correspondence)
        strippedObjects.insert(mapping.instanceObject);
    for (const auto& mapping : prefabInstance.addedCorrespondence)
        strippedObjects.insert(mapping.instanceObject);
    for (const auto& addedObject : prefabInstance.addedObjects)
        strippedObjects.insert(addedObject.id);
    for (const auto& operation : prefabInstance.modifications)
    {
        const auto sceneAddedObject = FindMatchingSceneAddedObject(
            sceneDocument,
            recordsById,
            prefabInstance,
            operation);
        if (sceneAddedObject.has_value())
            strippedObjects.insert(*sceneAddedObject);
    }

    std::unordered_set<NLS::Engine::ObjectId> visitedObjects;
    visitedObjects.reserve(strippedObjects.size());
    for (const auto& objectId : strippedObjects)
        MarkOwnedPlaceholderSubtreeStripped(sceneDocument, recordsById, objectId, visitedObjects);
}

std::vector<NLS::Engine::PatchOperation> BuildPrefabInstanceModifications(
    const PrefabInstanceRecord& instance,
    std::vector<NLS::Engine::ObjectRecord>& addedObjects,
    std::vector<std::pair<NLS::Engine::ObjectId, NLS::Engine::GameObject*>>* addedObjectMappings = nullptr)
{
    PrefabArtifact prefab;
    prefab.assetId = instance.prefabAssetId;
    prefab.graph = instance.SourceGraph();
    prefab.generatedModelPrefab = instance.generatedReadOnly;

    auto overrides = PrefabEditorWorkflow().DiscoverOverrides(prefab, instance);
    std::vector<NLS::Engine::PatchOperation> modifications;
    modifications.reserve(overrides.size());
    std::unordered_set<NLS::Engine::ObjectId> addedObjectIds;
    for (auto& overrideRecord : overrides)
    {
        modifications.push_back(std::move(overrideRecord.patch));
        if (addedObjectMappings != nullptr &&
            overrideRecord.liveAddedObject != nullptr &&
            overrideRecord.patch.type == NLS::Engine::PatchOperationType::InsertOwned)
        {
            addedObjectMappings->push_back({
                overrideRecord.patch.object,
                overrideRecord.liveAddedObject});
        }
        for (auto& objectRecord : overrideRecord.objectRecords)
        {
            if (addedObjectIds.insert(objectRecord.id).second)
                addedObjects.push_back(std::move(objectRecord));
        }
    }
    return modifications;
}

void UpsertObjectRecord(
    NLS::Engine::ObjectGraphDocument& graph,
    const NLS::Engine::ObjectRecord& record)
{
    auto* existing = FindMutableObjectRecord(graph, record.id);
    if (existing)
    {
        *existing = record;
        return;
    }

    graph.objects.push_back(record);
}

std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectRecord*> BuildMutableObjectRecordIndex(
    NLS::Engine::ObjectGraphDocument& graph)
{
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectRecord*> recordsById;
    recordsById.reserve(graph.objects.size());
    for (auto& record : graph.objects)
        recordsById.emplace(record.id, &record);
    return recordsById;
}

void MarkObjectRecordRemovedRecursive(
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectRecord*>& recordsById,
    const NLS::Engine::ObjectId& objectId,
    std::unordered_set<NLS::Engine::ObjectId>& visitedObjects)
{
    if (!visitedObjects.insert(objectId).second)
        return;

    const auto foundRecord = recordsById.find(objectId);
    if (foundRecord == recordsById.end() || !foundRecord->second)
        return;

    auto* record = foundRecord->second;
    std::vector<NLS::Engine::ObjectId> ownedObjects;
    for (const auto& property : record->properties)
        CollectOwnedObjectIds(property.value, ownedObjects);

    record->state = NLS::Engine::ObjectRecordState::Removed;
    for (const auto& ownedObject : ownedObjects)
        MarkObjectRecordRemovedRecursive(recordsById, ownedObject, visitedObjects);
}

void ApplyPrefabInstanceModificationForInstantiation(
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectRecord*>& recordsById,
    const NLS::Engine::PatchOperation& operation)
{
    const auto foundRecord = recordsById.find(operation.target);
    if (foundRecord == recordsById.end() || !foundRecord->second)
        return;

    auto* record = foundRecord->second;
    if (operation.type == NLS::Engine::PatchOperationType::ReplaceProperty)
    {
        if (auto* property = FindMutableProperty(*record, operation.property.c_str()))
            property->value = operation.value;
        else
            record->properties.push_back({operation.property, operation.value});
        return;
    }

    if (operation.type == NLS::Engine::PatchOperationType::RemoveObject)
    {
        std::unordered_set<NLS::Engine::ObjectId> visitedObjects;
        MarkObjectRecordRemovedRecursive(recordsById, operation.target, visitedObjects);
        return;
    }

    auto* property = FindMutableProperty(*record, operation.property.c_str());
    if (!property || property->value.GetKind() != NLS::Engine::PropertyValue::Kind::Array)
        return;

    auto values = property->value.GetArray();
    const auto isTargetObject = [&operation](const auto& value)
    {
        return value.GetKind() == NLS::Engine::PropertyValue::Kind::OwnedReference &&
            value.GetObjectId() == operation.object;
    };

    switch (operation.type)
    {
    case NLS::Engine::PatchOperationType::InsertOwned:
    {
        values.erase(std::remove_if(values.begin(), values.end(), isTargetObject), values.end());
        const auto index = operation.hasIndex && operation.index < values.size()
            ? operation.index
            : values.size();
        values.insert(
            values.begin() + static_cast<std::ptrdiff_t>(index),
            NLS::Engine::PropertyValue::OwnedReference(operation.object));
        break;
    }
    case NLS::Engine::PatchOperationType::RemoveOwned:
        values.erase(std::remove_if(values.begin(), values.end(), isTargetObject), values.end());
        break;
    case NLS::Engine::PatchOperationType::MoveOwned:
    {
        const auto found = std::find_if(values.begin(), values.end(), isTargetObject);
        if (found == values.end())
            return;

        auto moved = *found;
        values.erase(found);
        const auto index = operation.hasIndex && operation.index < values.size()
            ? operation.index
            : values.size();
        values.insert(values.begin() + static_cast<std::ptrdiff_t>(index), std::move(moved));
        break;
    }
    default:
        return;
    }

    property->value = NLS::Engine::PropertyValue::Array(std::move(values));
}

std::unordered_map<int64_t,int64_t> BuildPrefabInstanceFileIdRemap(
    const NLS::Engine::ObjectGraphDocument& source,
    const NLS::Engine::ObjectGraphDocument& scene,
    const NLS::Engine::PrefabInstanceRecord& instance,
    bool toSource)
{
    std::unordered_map<int64_t,int64_t> remap;
    const auto add=[&](const auto& sourceId,const auto& sceneId)
    {
        const auto* from=FindObjectRecord(source,sourceId);
        const auto* to=FindObjectRecord(scene,sceneId);
        if(from&&to&&from->localIdentifierInFile&&to->localIdentifierInFile)
            remap.emplace(toSource?to->localIdentifierInFile:from->localIdentifierInFile,
                toSource?from->localIdentifierInFile:to->localIdentifierInFile);
    };
    add(source.root,instance.instanceRoot);
    for(const auto& pair:instance.correspondence)add(pair.sourceObject,pair.instanceObject);
    for (const auto& pair : instance.addedCorrespondence)
    {
        const auto from = std::find_if(
            instance.addedObjects.begin(),
            instance.addedObjects.end(),
            [&](const auto& object)
            {
                return object.id == pair.sourceObject;
            });
        const auto* to = FindObjectRecord(scene, pair.instanceObject);
        if (from != instance.addedObjects.end() && to != nullptr &&
            from->localIdentifierInFile != 0 && to->localIdentifierInFile != 0)
        {
            remap.emplace(
                toSource ? to->localIdentifierInFile : from->localIdentifierInFile,
                toSource ? from->localIdentifierInFile : to->localIdentifierInFile);
        }
    }
    return remap;
}

NLS::Engine::PropertyValue RemapLocalObjectReferenceFileId(
    const NLS::Engine::PropertyValue& value,
    const std::unordered_map<int64_t,int64_t>& fileIdRemap);

void MaterializePrefabInstanceModificationsForInstantiation(
    NLS::Engine::ObjectGraphDocument& graph,
    const NLS::Engine::PrefabInstanceRecord& prefabInstance,
    const NLS::Engine::ObjectGraphDocument& sceneDocument)
{
    const auto fileIdRemap=BuildPrefabInstanceFileIdRemap(graph,sceneDocument,prefabInstance,true);
    for (const auto& addedObject : prefabInstance.addedObjects)
    {
        auto restored=addedObject;
        for(auto& property:restored.properties)
            property.value=RemapLocalObjectReferenceFileId(property.value,fileIdRemap);
        UpsertObjectRecord(graph, restored);
    }
    auto recordsById = BuildMutableObjectRecordIndex(graph);
    for (const auto& modification : prefabInstance.modifications)
        ApplyPrefabInstanceModificationForInstantiation(recordsById, modification);
    graph.overrides.clear();
}

NLS::Engine::PropertyValue RemapLocalObjectReferenceFileId(
    const NLS::Engine::PropertyValue& value,
    const std::unordered_map<int64_t, int64_t>& fileIdRemap)
{
    NLS::Engine::ObjectGraphReferenceRemap remap;
    remap.localIdentifiers = fileIdRemap;
    return NLS::Engine::ObjectGraphReferenceRemapper::RemapValue(value, remap);
}

void RemapPreservedAddedObjectLocalReferenceFileId(
    std::vector<NLS::Engine::ObjectRecord>& addedObjects,
    const std::unordered_map<int64_t, int64_t>& fileIdRemap)
{
    if (fileIdRemap.empty())
        return;

    for (auto& addedObject : addedObjects)
    {
        for (auto& property : addedObject.properties)
            property.value = RemapLocalObjectReferenceFileId(property.value, fileIdRemap);
    }
}

void RemoveSceneLocalAddedObjectMappings(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabInstanceRecord& prefabInstance)
{
    std::unordered_set<NLS::Engine::ObjectId> addedObjectIds;
    for (const auto& addedObject : prefabInstance.addedObjects)
        addedObjectIds.insert(addedObject.id);

    for (const auto& addedObjectId : addedObjectIds)
        instance.sourceToInstance.erase(addedObjectId);

    std::erase_if(
        instance.preservedAddedCorrespondence,
        [&](const auto& correspondence)
        {
            return addedObjectIds.find(correspondence.sourceObject) != addedObjectIds.end();
        });

    for (auto it = instance.sourceByInstanceObject.begin(); it != instance.sourceByInstanceObject.end();)
    {
        if (addedObjectIds.find(it->second) != addedObjectIds.end())
            it = instance.sourceByInstanceObject.erase(it);
        else
            ++it;
    }
}

void AddEngineStylePrefabInstanceRecord(
    NLS::Engine::ObjectGraphDocument& sceneDocument,
    const PrefabInstanceRecord& instance,
    const std::unordered_map<const NLS::Engine::GameObject*, NLS::Engine::ObjectId>& sceneObjectIdsByObject)
{
    if (!instance.instanceRoot || !instance.prefabAssetId.IsValid())
        return;

    const auto rootId = sceneObjectIdsByObject.find(instance.instanceRoot);
    if (rootId == sceneObjectIdsByObject.end())
        return;

    NLS::Engine::PrefabInstanceRecord record;
    record.instanceRoot = rootId->second;
    record.sourcePrefab = NLS::Engine::ObjectIdentifier::Asset(
        NLS::Engine::AssetId(instance.prefabAssetId.GetGuid()),
        NLS::Engine::MakeLocalIdentifierInFile(
            instance.prefabAssetId.GetGuid(),
        instance.prefabSubAssetKey),
        instance.prefabSubAssetKey);
    record.generatedReadOnly = instance.generatedReadOnly;
    if (!instance.preservedAddedObjects.empty() ||
        !instance.preservedCorrespondence.empty() ||
        !instance.preservedAddedCorrespondence.empty())
    {
        std::unordered_set<NLS::Engine::ObjectId> sceneObjectIds;
        sceneObjectIds.reserve(sceneDocument.objects.size());
        for (const auto& object : sceneDocument.objects)
            sceneObjectIds.insert(object.id);

        record.modifications = instance.localPatches;
        record.addedObjects = instance.preservedAddedObjects;
        record.addedCorrespondence = instance.preservedAddedCorrespondence;
        std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectId> currentSceneObjectBySource;
        currentSceneObjectBySource.reserve(instance.sourceByInstanceObject.size());
        for (const auto& sourceMapping : instance.sourceByInstanceObject)
        {
            const auto sceneObject = sceneObjectIdsByObject.find(sourceMapping.first);
            if (sceneObject != sceneObjectIdsByObject.end())
                currentSceneObjectBySource.emplace(sourceMapping.second, sceneObject->second);
        }

        if (const auto* currentRootRecord = FindObjectRecord(sceneDocument, record.instanceRoot);
            instance.preservedInstanceRootObject.IsValid() && currentRootRecord != nullptr)
        {
            std::unordered_map<int64_t, int64_t> fileIdRemap;
            const auto preservedRootFileId =
                NLS::Engine::MakeLocalIdentifierInFile(instance.preservedInstanceRootObject);
            if (preservedRootFileId != 0 &&
                currentRootRecord->localIdentifierInFile != 0 &&
                preservedRootFileId != currentRootRecord->localIdentifierInFile)
            {
                fileIdRemap.emplace(preservedRootFileId, currentRootRecord->localIdentifierInFile);
            }

            for (const auto& correspondence : instance.preservedCorrespondence)
            {
                const auto currentObject = currentSceneObjectBySource.find(correspondence.sourceObject);
                if (currentObject == currentSceneObjectBySource.end())
                    continue;

                const auto* currentRecord = FindObjectRecord(sceneDocument, currentObject->second);
                if (currentRecord == nullptr || currentRecord->localIdentifierInFile == 0)
                    continue;

                const auto preservedFileId =
                    NLS::Engine::MakeLocalIdentifierInFile(correspondence.instanceObject);
                if (preservedFileId != 0 && preservedFileId != currentRecord->localIdentifierInFile)
                    fileIdRemap.emplace(preservedFileId, currentRecord->localIdentifierInFile);
            }

            for (const auto& correspondence : record.addedCorrespondence)
            {
                const auto added = std::find_if(
                    record.addedObjects.begin(),
                    record.addedObjects.end(),
                    [&](const auto& object)
                    {
                        return object.id == correspondence.sourceObject;
                    });
                const auto* currentRecord = FindObjectRecord(sceneDocument, correspondence.instanceObject);
                if (added == record.addedObjects.end() || currentRecord == nullptr ||
                    added->localIdentifierInFile == 0 || currentRecord->localIdentifierInFile == 0)
                    continue;

                fileIdRemap.emplace(added->localIdentifierInFile, currentRecord->localIdentifierInFile);
            }

            RemapPreservedAddedObjectLocalReferenceFileId(record.addedObjects, fileIdRemap);
        }
        record.correspondence.reserve(instance.preservedCorrespondence.size());
        for (auto correspondence : instance.preservedCorrespondence)
        {
            if (const auto currentObject = currentSceneObjectBySource.find(correspondence.sourceObject);
                currentObject != currentSceneObjectBySource.end())
            {
                correspondence.instanceObject = currentObject->second;
            }
            else if (correspondence.instanceObject == instance.preservedInstanceRootObject)
            {
                correspondence.instanceObject = record.instanceRoot;
            }

            if (sceneObjectIds.find(correspondence.instanceObject) == sceneObjectIds.end())
                continue;

            record.correspondence.push_back(std::move(correspondence));
        }

        record.addedCorrespondence.erase(
            std::remove_if(
                record.addedCorrespondence.begin(),
                record.addedCorrespondence.end(),
                [&](const auto& correspondence)
                {
                    return sceneObjectIds.find(correspondence.instanceObject) == sceneObjectIds.end();
                }),
            record.addedCorrespondence.end());
    }
    else
    {
        std::vector<std::pair<NLS::Engine::ObjectId, NLS::Engine::GameObject*>> addedObjectMappings;
        record.modifications = BuildPrefabInstanceModifications(
            instance,
            record.addedObjects,
            &addedObjectMappings);
        record.correspondence = BuildPrefabInstanceCorrespondence(instance, sceneObjectIdsByObject);
        for (const auto& [sourceObject, liveObject] : addedObjectMappings)
        {
            const auto sceneObject = sceneObjectIdsByObject.find(liveObject);
            if (sceneObject != sceneObjectIdsByObject.end())
            {
                record.addedCorrespondence.push_back({sourceObject, sceneObject->second});
            }
        }
        // Embedded additions live in the saved Scene's reference namespace.
        // Convert source-prefab parent/peer references before validating it;
        // materialization converts those references back for the source graph.
        RemapPreservedAddedObjectLocalReferenceFileId(record.addedObjects,
            BuildPrefabInstanceFileIdRemap(instance.SourceGraph(),sceneDocument,record,false));
    }

    MarkPrefabInstancePlaceholdersStripped(sceneDocument, record);
    sceneDocument.prefabInstances.push_back(std::move(record));
}

NLS::Engine::GameObject* ResolveStrippedPlaceholderParent(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    const NLS::Engine::PrefabInstanceRecord& prefabInstance,
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>& sceneObjectsById)
{
    const auto* rootRecord = FindObjectRecord(sceneDocument, prefabInstance.instanceRoot);
    if (!rootRecord)
        return nullptr;

    const auto* parentProperty = FindProperty(*rootRecord, "parent");
    if (!parentProperty || parentProperty->value.GetKind() != NLS::Engine::PropertyValue::Kind::ObjectReference)
        return nullptr;

    const auto parentId = sceneDocument.ResolveObjectReference(parentProperty->value.GetObjectReference());
    if (!parentId.has_value())
        return nullptr;

    const auto parent = sceneObjectsById.find(*parentId);
    return parent != sceneObjectsById.end() ? parent->second : nullptr;
}

std::vector<NLS::Engine::ObjectId> ReadSceneDocumentObjectOrder(
    const NLS::Engine::ObjectGraphDocument& sceneDocument)
{
    const auto* sceneRecord = FindObjectRecord(sceneDocument, sceneDocument.root);
    if (!sceneRecord)
        return {};

    return ReadOwnedReferences(*sceneRecord, "gameObjects");
}

std::optional<NLS::Engine::ObjectId> ResolveRecordParentId(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    const NLS::Engine::ObjectRecord& record)
{
    const auto* parentProperty = FindProperty(record, "parent");
    if (!parentProperty || parentProperty->value.GetKind() != NLS::Engine::PropertyValue::Kind::ObjectReference)
        return std::nullopt;

    return sceneDocument.ResolveObjectReference(parentProperty->value.GetObjectReference());
}

void ReorderLiveObjectsBySceneDocumentOrder(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    NLS::Engine::Scene& scene,
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>& liveObjectsBySceneId)
{
    const auto order = ReadSceneDocumentObjectOrder(sceneDocument);
    std::unordered_map<NLS::Engine::GameObject*, size_t> orderByObject;
    orderByObject.reserve(liveObjectsBySceneId.size());

    for (size_t index = 0u; index < order.size(); ++index)
    {
        const auto live = liveObjectsBySceneId.find(order[index]);
        if (live != liveObjectsBySceneId.end() && live->second)
            orderByObject.emplace(live->second, index);
    }

    const auto unknownOrder = static_cast<size_t>(-1);
    const auto compareBySceneOrder = [&](NLS::Engine::GameObject* lhs, NLS::Engine::GameObject* rhs)
    {
        const auto lhsOrder = orderByObject.find(lhs);
        const auto rhsOrder = orderByObject.find(rhs);
        const auto lhsIndex = lhsOrder != orderByObject.end() ? lhsOrder->second : unknownOrder;
        const auto rhsIndex = rhsOrder != orderByObject.end() ? rhsOrder->second : unknownOrder;
        return lhsIndex < rhsIndex;
    };

    auto& sceneObjects = scene.GetGameObjects();
    std::stable_sort(sceneObjects.begin(), sceneObjects.end(), compareBySceneOrder);

    std::unordered_map<NLS::Engine::GameObject*, std::unordered_map<NLS::Engine::GameObject*, size_t>> childOrderByParent;
    for (size_t index = 0u; index < order.size(); ++index)
    {
        const auto* record = FindObjectRecord(sceneDocument, order[index]);
        if (!record)
            continue;

        const auto parentId = ResolveRecordParentId(sceneDocument, *record);
        if (!parentId.has_value())
            continue;

        const auto parent = liveObjectsBySceneId.find(*parentId);
        const auto child = liveObjectsBySceneId.find(order[index]);
        if (parent == liveObjectsBySceneId.end() ||
            child == liveObjectsBySceneId.end() ||
            !parent->second ||
            !child->second)
        {
            continue;
        }

        childOrderByParent[parent->second].emplace(child->second, index);
    }

    for (auto& parentOrder : childOrderByParent)
    {
        auto& children = parentOrder.first->GetChildren();
        std::stable_sort(
            children.begin(),
            children.end(),
            [&](NLS::Engine::GameObject* lhs, NLS::Engine::GameObject* rhs)
            {
                const auto lhsOrder = parentOrder.second.find(lhs);
                const auto rhsOrder = parentOrder.second.find(rhs);
                const auto lhsIndex = lhsOrder != parentOrder.second.end() ? lhsOrder->second : unknownOrder;
                const auto rhsIndex = rhsOrder != parentOrder.second.end() ? rhsOrder->second : unknownOrder;
                return lhsIndex < rhsIndex;
            });
    }
}

std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*> BuildRestoredLiveObjectsBySceneId(
    const NLS::Engine::PrefabInstanceRecord& prefabInstance,
    const PrefabInstanceRecord& restoredInstance)
{
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*> liveObjectsBySceneId;
    if (restoredInstance.instanceRoot)
        liveObjectsBySceneId.emplace(prefabInstance.instanceRoot, restoredInstance.instanceRoot);

    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectId> sceneObjectBySource;
    for (const auto& mapping : prefabInstance.correspondence)
        sceneObjectBySource.emplace(mapping.sourceObject, mapping.instanceObject);

    for (const auto& mapping : restoredInstance.sourceByInstanceObject)
    {
        const auto sceneObject = sceneObjectBySource.find(mapping.second);
        if (sceneObject != sceneObjectBySource.end())
            liveObjectsBySceneId.emplace(sceneObject->second, const_cast<NLS::Engine::GameObject*>(mapping.first));
    }

    return liveObjectsBySceneId;
}

std::string ReadStringPropertyOr(
    const NLS::Engine::ObjectRecord& record,
    const char* propertyName,
    std::string fallback)
{
    const auto* property = FindProperty(record, propertyName);
    if (!property || property->value.GetKind() != NLS::Engine::PropertyValue::Kind::String)
        return fallback;

    return property->value.GetString();
}

bool ReadBoolPropertyOr(
    const NLS::Engine::ObjectRecord& record,
    const char* propertyName,
    const bool fallback)
{
    const auto* property = FindProperty(record, propertyName);
    if (!property || property->value.GetKind() != NLS::Engine::PropertyValue::Kind::Bool)
        return fallback;

    return property->value.GetBool();
}

NLS::Engine::GameObject* RestoreStrippedRecoveryRoot(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    const NLS::Engine::PrefabInstanceRecord& prefabInstance,
    NLS::Engine::Scene& scene,
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>& sceneObjectsById)
{
    const auto* rootRecord = FindObjectRecord(sceneDocument, prefabInstance.instanceRoot);
    if (!rootRecord)
        return nullptr;

    auto& root = scene.CreateGameObject(
        ReadStringPropertyOr(*rootRecord, "name", rootRecord->debugName.empty() ? "Missing Prefab" : rootRecord->debugName),
        ReadStringPropertyOr(*rootRecord, "tag", "Untagged"));
    root.SetActive(ReadBoolPropertyOr(*rootRecord, "active", true));
    if (auto* transform = root.GetTransform())
    {
        const auto rootTransformRecordId = ApplySceneTransformRecord(sceneDocument, *rootRecord, *transform);
        if (rootTransformRecordId.has_value())
            ApplyMissingPrefabTransformModifications(prefabInstance, *rootTransformRecordId, *transform);
    }

    if (auto* parent = ResolveStrippedPlaceholderParent(sceneDocument, prefabInstance, sceneObjectsById))
        root.SetParent(*parent);

    return &root;
}

PrefabOperationResult InstantiateStrippedPrefabInstance(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    const NLS::Engine::PrefabInstanceRecord& prefabInstance,
    std::shared_ptr<const PrefabArtifact> sourcePrefab,
    NLS::Core::AssetId prefabAssetId,
    const std::string& prefabSubAssetKey,
    NLS::Core::AssetId sceneAssetId,
    NLS::Engine::Scene& scene,
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>& sceneObjectsById,
    const bool synchronousAssetReferencePrewarm)
{
    if (!sourcePrefab)
        return {};

    const bool hasSceneLocalInstantiationEdits =
        !prefabInstance.modifications.empty() || !prefabInstance.addedObjects.empty();
    std::optional<PrefabArtifact> materializedPrefab;
    const PrefabArtifact* prefabForInstantiation = sourcePrefab.get();
    if (hasSceneLocalInstantiationEdits)
    {
        materializedPrefab = *sourcePrefab;
        MaterializePrefabInstanceModificationsForInstantiation(materializedPrefab->graph, prefabInstance, sceneDocument);
        prefabForInstantiation = &*materializedPrefab;
    }

    InstantiatePrefabRequest request;
    request.constPrefab = prefabForInstantiation;
    request.prefabAssetId = prefabAssetId;
    request.prefabSubAssetKey = prefabSubAssetKey;
    request.sceneAssetId = sceneAssetId;
    const bool deferGeneratedModelResources = sourcePrefab->generatedModelPrefab;
    request.deferAssetReferenceResolution = deferGeneratedModelResources;
    request.synchronousAssetReferencePrewarm = synchronousAssetReferencePrewarm;
    request.skipDeferredAssetReferenceCacheLookup = deferGeneratedModelResources;

    auto instantiate = ConvertResult(PrefabEditorWorkflow().InstantiatePrefab({
        request.prefab,
        request.prefabAssetId,
        request.prefabSubAssetKey,
        request.sceneAssetId,
        request.deferAssetReferenceResolution,
        request.constPrefab,
        request.synchronousAssetReferencePrewarm,
        request.skipDeferredAssetReferenceCacheLookup
    }, scene));

    if (instantiate.status != PrefabOperationStatus::Committed || !instantiate.instance.has_value())
        return instantiate;

    instantiate.instance->UseSharedSourcePrefab(sourcePrefab);
    instantiate.instance->generatedReadOnly = prefabInstance.generatedReadOnly || sourcePrefab->generatedModelPrefab;
    instantiate.instance->localPatches = prefabInstance.modifications;
    if (!deferGeneratedModelResources)
        instantiate.instance->preservedAssetReferences = NLS::Engine::CollectPrefabAssetReferences(sourcePrefab->graph);
    instantiate.instance->preservedResolvedAssets = sourcePrefab->resolvedAssets;
    RemoveSceneLocalAddedObjectMappings(*instantiate.instance, prefabInstance);

    if (auto* parent = ResolveStrippedPlaceholderParent(sceneDocument, prefabInstance, sceneObjectsById);
        parent != nullptr && instantiate.instance->instanceRoot != nullptr)
    {
        instantiate.instance->instanceRoot->SetParent(*parent);
    }

    return instantiate;
}

PrefabOperationResult RestoreEngineStylePrefabInstancesFromSceneDocument(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    NLS::Engine::Scene& scene,
    NLS::Core::AssetId sceneAssetId,
    PrefabInstanceRegistry& instanceRegistry,
    const std::function<std::shared_ptr<const NLS::Engine::PrefabArtifact>(
        NLS::Core::AssetId,
        const std::string&)>& prefabResolver,
    const bool synchronousAssetReferencePrewarm)
{
    PrefabOperationResult result;
    result.status = PrefabOperationStatus::Committed;

    auto sceneObjectsById = BuildSceneObjectsByObjectId(sceneDocument, scene);
    bool restoredLiveObjectOrderDirty = false;
    for (const auto& prefabInstance : sceneDocument.prefabInstances)
    {
        const auto sceneRoot = sceneObjectsById.find(prefabInstance.instanceRoot);
        auto* liveSceneRoot = sceneRoot != sceneObjectsById.end() ? sceneRoot->second : nullptr;

        if (!prefabInstance.sourcePrefab.guid.IsValid())
        {
            result.status = PrefabOperationStatus::Failed;
            AddDiagnostic(
                result,
                "prefab-instance-source-invalid",
                "Scene prefab instance could not be restored because its source prefab reference was invalid.");
            continue;
        }

        const auto prefabAssetId = NLS::Core::AssetId(prefabInstance.sourcePrefab.guid);
        const auto prefabSubAssetKey = prefabInstance.sourcePrefab.filePath;
        auto prefab = prefabResolver ? prefabResolver(prefabAssetId, prefabSubAssetKey) : nullptr;
        if (!prefab)
        {
            if (!liveSceneRoot)
            {
                liveSceneRoot = RestoreStrippedRecoveryRoot(
                    sceneDocument,
                    prefabInstance,
                    scene,
                    sceneObjectsById);
            }

            if (liveSceneRoot)
            {
                sceneObjectsById.emplace(prefabInstance.instanceRoot, liveSceneRoot);
                restoredLiveObjectOrderDirty = true;
                RegisterScenePrefabRecoveryInstance(
                    instanceRegistry,
                    *liveSceneRoot,
                    sceneAssetId,
                    prefabAssetId,
                    prefabSubAssetKey,
                    prefabInstance.generatedReadOnly,
                    &prefabInstance);
            }
            result.status = PrefabOperationStatus::Failed;
            AddDiagnostic(
                result,
                "prefab-instance-restore-missing-artifact",
                "Scene prefab instance could not be restored because the prefab artifact was not available.");
            continue;
        }

        if (!liveSceneRoot)
        {
            auto instantiate = InstantiateStrippedPrefabInstance(
                sceneDocument,
                prefabInstance,
                prefab,
                prefabAssetId,
                prefabSubAssetKey,
                sceneAssetId,
                scene,
                sceneObjectsById,
                synchronousAssetReferencePrewarm);
            result.diagnostics.insert(result.diagnostics.end(), instantiate.diagnostics.begin(), instantiate.diagnostics.end());

            if (instantiate.status != PrefabOperationStatus::Committed || !instantiate.instance.has_value())
            {
                liveSceneRoot = RestoreStrippedRecoveryRoot(
                    sceneDocument,
                    prefabInstance,
                    scene,
                    sceneObjectsById);
                if (liveSceneRoot)
                {
                    sceneObjectsById.emplace(prefabInstance.instanceRoot, liveSceneRoot);
                    restoredLiveObjectOrderDirty = true;
                    RegisterScenePrefabRecoveryInstance(
                        instanceRegistry,
                        *liveSceneRoot,
                        sceneAssetId,
                        prefabAssetId,
                        prefabSubAssetKey,
                        prefabInstance.generatedReadOnly,
                        &prefabInstance);
                }

                result.status = PrefabOperationStatus::Failed;
                AddDiagnostic(
                    result,
                    "prefab-instance-restore-instantiate-failed",
                    "Scene prefab instance could not be restored from its stripped prefab instance record.");
                continue;
            }

            auto restoredLiveObjects = BuildRestoredLiveObjectsBySceneId(prefabInstance, *instantiate.instance);
            sceneObjectsById.insert(restoredLiveObjects.begin(), restoredLiveObjects.end());
            restoredLiveObjectOrderDirty = true;
            instanceRegistry.Register(static_cast<PrefabInstanceRecord&&>(*instantiate.instance));
            continue;
        }

        std::optional<NLS::Engine::PrefabArtifact> instantiationPrefab;
        const auto* connectPrefab = prefab.get();
        if (!prefabInstance.addedObjects.empty() || !prefabInstance.modifications.empty())
        {
            instantiationPrefab = *prefab;
            MaterializePrefabInstanceModificationsForInstantiation(instantiationPrefab->graph, prefabInstance, sceneDocument);
            connectPrefab = &*instantiationPrefab;
        }

        InstantiatePrefabRequest request;
        request.constPrefab = connectPrefab;
        request.prefabAssetId = prefabAssetId;
        request.prefabSubAssetKey = prefabSubAssetKey;
        request.sceneAssetId = sceneAssetId;
        request.synchronousAssetReferencePrewarm = synchronousAssetReferencePrewarm;

        auto connect = ConvertResult(
            PrefabEditorWorkflow().ConnectExistingPrefabInstance(request, *liveSceneRoot));
        result.diagnostics.insert(result.diagnostics.end(), connect.diagnostics.begin(), connect.diagnostics.end());

        if (connect.status != PrefabOperationStatus::Committed || !connect.instance.has_value())
        {
            RegisterScenePrefabRecoveryInstance(
                instanceRegistry,
                *liveSceneRoot,
                sceneAssetId,
                prefabAssetId,
                prefabSubAssetKey,
                prefabInstance.generatedReadOnly,
                &prefabInstance);
            result.status = PrefabOperationStatus::Failed;
            AddDiagnostic(
                result,
                "prefab-instance-restore-connect-failed",
                "Scene prefab instance metadata was preserved because the prefab artifact could not be reconnected to the scene root.");
            continue;
        }

        connect.instance->UseSharedSourcePrefab(prefab);
        connect.instance->generatedReadOnly = prefabInstance.generatedReadOnly || prefab->generatedModelPrefab;
        connect.instance->localPatches = prefabInstance.modifications;
        connect.instance->preservedAssetReferences = NLS::Engine::CollectPrefabAssetReferences(prefab->graph);
        connect.instance->preservedResolvedAssets = prefab->resolvedAssets;
        connect.instance->preservedInstanceRootObject = prefabInstance.instanceRoot;
        connect.instance->preservedAddedObjects = prefabInstance.addedObjects;
        connect.instance->preservedCorrespondence = prefabInstance.correspondence;
        connect.instance->preservedAddedCorrespondence = prefabInstance.addedCorrespondence;
        instanceRegistry.Register(static_cast<PrefabInstanceRecord&&>(*connect.instance));
    }

    if (restoredLiveObjectOrderDirty)
    {
        ReorderLiveObjectsBySceneDocumentOrder(sceneDocument, scene, sceneObjectsById);
        scene.RebuildRuntimeCachesAfterLoad();
    }

    return result;
}
}

PrefabSourceIdentity NormalizePrefabSourceIdentity(
    const std::filesystem::path& projectRoot,
    const std::string& sourceAssetPath,
    const std::string& prefabSubAssetKey,
    NLS::Core::AssetId sourceAssetId,
    NLS::Core::AssetType assetType)
{
    PrefabSourceIdentity identity;
    identity.projectRootId = projectRoot.lexically_normal().generic_string();
    identity.sourceAssetPath = NormalizePrefabIdentityAssetPath(sourceAssetPath);
    identity.prefabSubAssetKey = prefabSubAssetKey;

    const auto absolutePath = identity.sourceAssetPath.empty()
        ? std::filesystem::path {}
        : (projectRoot / std::filesystem::path(identity.sourceAssetPath)).lexically_normal();
    auto meta = absolutePath.empty()
        ? std::optional<NLS::Core::AssetMeta> {}
        : NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(absolutePath));

    if (meta.has_value())
    {
        if (!sourceAssetId.IsValid())
            sourceAssetId = meta->id;
        if (assetType == NLS::Core::AssetType::Unknown)
            assetType = meta->assetType;
        identity.importerId = meta->importerId;
        identity.importerVersion = std::max(
            meta->importerVersion,
            NLS::Core::GetCurrentImporterVersion(meta->assetType));
    }

    if (assetType == NLS::Core::AssetType::Unknown && !absolutePath.empty())
        assetType = NLS::Core::InferAssetType(absolutePath);
    if (identity.importerId.empty())
        identity.importerId = NLS::Core::InferImporterId(assetType);
    if (identity.importerVersion == 0u)
        identity.importerVersion = NLS::Core::GetCurrentImporterVersion(assetType);

    identity.sourceAssetId = sourceAssetId;
    identity.assetType = assetType;
    return identity;
}

PrefabAssetType PrefabUtilityFacade::GetPrefabAssetType(
    const PrefabAssetQuery& query) const
{
    if (query.missingAsset)
        return PrefabAssetType::MissingAsset;
    if (query.corrupt)
        return PrefabAssetType::Corrupt;
    if (!query.prefab)
        return PrefabAssetType::NotAPrefab;
    if (query.prefab->Validate().HasErrors())
        return PrefabAssetType::Corrupt;
    if (query.generatedModelPrefab || IsGeneratedModelPrefab(*query.prefab))
    {
        return PrefabAssetType::Model;
    }
    if (query.prefab->graph.basePrefab.has_value() || !query.prefab->baseChain.empty())
        return PrefabAssetType::Variant;
    return PrefabAssetType::Regular;
}

PrefabInstanceStatus PrefabUtilityFacade::GetPrefabInstanceStatus(
    const PrefabInstanceQuery& query) const
{
    if (!query.instance)
        return PrefabInstanceStatus::NotAPrefab;
    if (query.corrupt || !query.instance->instanceRoot)
        return PrefabInstanceStatus::Invalid;
    if (!query.instance->prefabAssetId.IsValid())
        return PrefabInstanceStatus::Disconnected;
    if (!query.assetExists)
        return PrefabInstanceStatus::MissingAsset;
    return PrefabInstanceStatus::Connected;
}

PrefabEditorState PrefabUtilityFacade::GetPrefabEditorState(
    const PrefabEditorStateQuery& query) const
{
    PrefabEditorState state;
    if (!query.instance)
        return state;

    state.generatedReadOnly = query.instance->generatedReadOnly ||
        (query.prefab && IsGeneratedModelPrefab(*query.prefab));
    const bool instanceUnpacked = query.instance->unpacked || query.unpacked;

    if (query.sourceCorrupt || !query.instance->instanceRoot)
    {
        state.connectionState = PrefabEditorConnectionState::Invalid;
        state.applyAvailability = PrefabEditorApplyAvailability::Unavailable;
        AddDiagnostic(
            state,
            "prefab-instance-invalid",
            "Prefab instance metadata is invalid or corrupt.");
    }
    else if (instanceUnpacked || !query.instance->prefabAssetId.IsValid())
    {
        state.connectionState = instanceUnpacked
            ? PrefabEditorConnectionState::Unpacked
            : PrefabEditorConnectionState::Disconnected;
        state.applyAvailability = PrefabEditorApplyAvailability::Unavailable;
        AddDiagnostic(
            state,
            instanceUnpacked ? "prefab-instance-unpacked" : "prefab-instance-disconnected",
            instanceUnpacked
                ? "Prefab instance has been unpacked and is no longer connected to a source prefab."
                : "Prefab instance is disconnected from its source prefab.");
    }
    else if (!query.sourceAssetExists)
    {
        state.connectionState = PrefabEditorConnectionState::MissingSource;
        state.applyAvailability = PrefabEditorApplyAvailability::Unavailable;
        state.missingSource = true;
        AddDiagnostic(
            state,
            "prefab-source-missing",
            "Prefab source asset is missing; scene-local recovery data is preserved.");
    }
    else
    {
        state.connectionState = PrefabEditorConnectionState::Connected;
        if (state.generatedReadOnly)
        {
            state.applyAvailability = PrefabEditorApplyAvailability::ReadOnlyRejected;
            AddDiagnostic(
                state,
                "prefab-generated-read-only",
                "Generated model prefab assets are read-only; apply overrides to an editable variant.");
        }
        else
        {
            state.applyAvailability = PrefabEditorApplyAvailability::Allowed;
        }
    }

    if (state.applyAvailability == PrefabEditorApplyAvailability::Allowed &&
        !query.editableSourceArtifactContext)
    {
        state.applyAvailability = PrefabEditorApplyAvailability::Unavailable;
        AddDiagnostic(
            state,
            "prefab-apply-source-context-missing",
            "Prefab Apply requires an editable source prefab artifact context.");
    }

    if (query.resourcesCancelled)
    {
        state.resourceState = PrefabEditorResourceState::Cancelled;
        AddDiagnostic(
            state,
            "prefab-resources-cancelled",
            "Prefab renderer resource loading was cancelled.");
    }
    else if (query.resourcesFailed)
    {
        state.resourceState = PrefabEditorResourceState::Failed;
        AddDiagnostic(
            state,
            "prefab-resources-failed",
            "Prefab renderer resources failed to load.");
    }
    else if (query.resourcesPending)
    {
        state.resourceState = PrefabEditorResourceState::Pending;
        state.pendingResources = true;
        AddDiagnostic(
            state,
            "prefab-resources-pending",
            "Prefab renderer resources are still loading; mesh, material, and textures will appear together when ready.");
    }

    if (query.prefab &&
        state.connectionState != PrefabEditorConnectionState::Invalid &&
        state.connectionState != PrefabEditorConnectionState::Unpacked)
    {
        state.overrideCount = GetPrefabOverrides(
            *query.prefab,
            *query.instance,
            query.includeDefaultOverrides).size();
    }
    else if (state.connectionState != PrefabEditorConnectionState::Invalid &&
        state.connectionState != PrefabEditorConnectionState::Unpacked)
    {
        state.overrideCount = query.instance->localPatches.size();
    }

    state.hasOverrides = state.overrideCount > 0u;
    state.canRevert = state.hasOverrides &&
        state.connectionState != PrefabEditorConnectionState::MissingSource &&
        state.connectionState != PrefabEditorConnectionState::Disconnected;

    if (!state.hasOverrides && state.applyAvailability == PrefabEditorApplyAvailability::Allowed)
        state.applyAvailability = PrefabEditorApplyAvailability::Unavailable;

    return state;
}

PrefabOperationResult PrefabUtilityFacade::SaveAsPrefabAsset(
    NLS::Engine::GameObject& root,
    NLS::Core::AssetId destinationAssetId,
    std::filesystem::path destinationPath) const
{
    return ConvertResult(PrefabEditorWorkflow().CreatePrefabFromSelection({
        &root,
        {},
        destinationAssetId,
        std::move(destinationPath)
    }));
}

PrefabOperationResult PrefabUtilityFacade::SaveAsPrefabAssetAndConnect(
    NLS::Engine::GameObject& root,
    NLS::Core::AssetId destinationAssetId,
    std::filesystem::path destinationPath,
    NLS::Engine::Scene& scene,
    NLS::Core::AssetId sceneAssetId) const
{
    // The importer keys Prefab artifacts by source filename, independently of
    // the hierarchy root's display name.
    const auto prefabSubAssetKey = "prefab:" + destinationPath.stem().string();
    auto save = SaveAsPrefabAsset(root, destinationAssetId, std::move(destinationPath));
    if (save.status != PrefabOperationStatus::Committed || !save.artifact.has_value())
        return save;

    auto connect = ConvertResult(PrefabEditorWorkflow().ConnectExistingPrefabInstance({
        &*save.artifact,
        destinationAssetId,
        prefabSubAssetKey,
        sceneAssetId
    }, root));

    connect.artifact = std::move(save.artifact);
    connect.createdPrefabAssetId = save.createdPrefabAssetId;
    connect.createdPrefabPath = std::move(save.createdPrefabPath);
    connect.prefabSourceText = std::move(save.prefabSourceText);
    connect.diagnostics.insert(connect.diagnostics.end(), save.diagnostics.begin(), save.diagnostics.end());

    (void)scene;
    return connect;
}

PrefabOperationResult PrefabUtilityFacade::InstantiatePrefab(
    const PrefabInstantiateRequest& request,
    NLS::Engine::Scene& scene) const
{
    return ConvertResult(PrefabEditorWorkflow().InstantiatePrefab({
        request.prefab,
        request.prefabAssetId,
        request.prefabSubAssetKey,
        request.sceneAssetId,
        request.deferAssetReferenceResolution,
        request.constPrefab,
        request.synchronousAssetReferencePrewarm,
        request.skipDeferredAssetReferenceCacheLookup
    }, scene));
}

PrefabOperationResult PrefabUtilityFacade::LoadPrefabContents(
    const LoadPrefabContentsRequest& request) const
{
    return ConvertResult(PrefabEditorWorkflow().OpenPrefabStage({
        request.prefab,
        request.prefabAssetId,
        request.prefabSubAssetKey,
        request.generatedReadOnly || (request.prefab && IsGeneratedModelPrefab(*request.prefab)),
        request.prefabAssetPath
    }));
}

void PrefabUtilityFacade::MarkPrefabContentsDirty(PrefabStageState& stage) const
{
    PrefabEditorWorkflow().MarkStageDirty(stage);
}

PrefabOperationResult PrefabUtilityFacade::SavePrefabContents(
    PrefabStageState& stage,
    PrefabArtifact& prefab,
    PrefabInstanceRegistry* instanceRegistry) const
{
    auto result = ConvertResult(PrefabEditorWorkflow().SavePrefabStage(stage, prefab, instanceRegistry));
    if (result.status == PrefabOperationStatus::Committed && result.artifact.has_value())
        result.prefabSourceText = NLS::Engine::ObjectGraphWriter::Write(result.artifact->graph);
    return result;
}

PrefabOperationResult PrefabUtilityFacade::UnloadPrefabContents(
    PrefabStageState& stage,
    const bool saveBeforeUnload,
    PrefabArtifact* prefab) const
{
    if (saveBeforeUnload)
    {
        if (!prefab)
        {
            PrefabOperationResult result;
            result.status = PrefabOperationStatus::Rejected;
            AddDiagnostic(
                result,
                "prefab-unload-save-missing-artifact",
                "Saving before unload requires a prefab artifact.");
            return result;
        }

        auto save = SavePrefabContents(stage, *prefab);
        if (save.status != PrefabOperationStatus::Committed)
            return save;
    }

    stage.stageScene.reset();
    stage.stageRoot = nullptr;
    stage.loaded = false;
    stage.dirty = false;

    PrefabOperationResult result;
    result.status = PrefabOperationStatus::Committed;
    return result;
}

void PrefabUtilityFacade::AnnotateSceneDocumentWithPrefabInstances(
    NLS::Engine::ObjectGraphDocument& sceneDocument,
    const NLS::Engine::Scene& scene,
    const PrefabInstanceRegistry& instanceRegistry) const
{
    auto* sceneRecord = FindMutableObjectRecord(sceneDocument, sceneDocument.root);
    if (!sceneRecord)
        return;

    const auto* gameObjects = FindProperty(*sceneRecord, "gameObjects");
    if (!gameObjects || gameObjects->value.GetKind() != NLS::Engine::PropertyValue::Kind::Array)
        return;

    const auto sceneObjectIdsByObject = BuildSceneObjectIdsByObject(sceneDocument, scene);
    std::unordered_set<const PrefabInstanceRecord*> emittedInstances;
    const auto& sceneObjects = scene.GetGameObjects();
    for (size_t sceneObjectIndex = 0u; sceneObjectIndex < sceneObjects.size(); ++sceneObjectIndex)
    {
        auto* sceneObject = sceneObjects[sceneObjectIndex];
        if (!sceneObject)
            continue;

        const auto* instance = instanceRegistry.FindInstance(*sceneObject);
        if (!instance ||
            instance->instanceRoot != sceneObject ||
            !instance->prefabAssetId.IsValid())
        {
            continue;
        }

        if (emittedInstances.insert(instance).second)
            AddEngineStylePrefabInstanceRecord(sceneDocument, *instance, sceneObjectIdsByObject);
    }
}

void PrefabUtilityFacade::NormalizeSceneDocumentPrefabAssetReferences(
    NLS::Engine::ObjectGraphDocument& sceneDocument,
    const PrefabInstanceRegistry& instanceRegistry) const
{
    for (const auto& instance : instanceRegistry.GetInstances())
        NormalizePrefabInstanceAssetReferences(sceneDocument, instance);
}

PrefabOperationResult PrefabUtilityFacade::RestorePrefabInstancesFromSceneDocument(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    NLS::Engine::Scene& scene,
    NLS::Core::AssetId sceneAssetId,
    PrefabInstanceRegistry& instanceRegistry,
    const std::function<std::optional<NLS::Engine::PrefabArtifact>(
        NLS::Core::AssetId,
        const std::string&)>& prefabResolver,
    const bool synchronousAssetReferencePrewarm) const
{
    std::unordered_map<std::string, std::shared_ptr<const NLS::Engine::PrefabArtifact>> sharedResolverCache;
    return RestorePrefabInstancesFromSceneDocument(
        sceneDocument,
        scene,
        sceneAssetId,
        instanceRegistry,
        [&prefabResolver, &sharedResolverCache](
            NLS::Core::AssetId assetId,
            const std::string& subAssetKey)
            -> std::shared_ptr<const NLS::Engine::PrefabArtifact>
        {
            if (!prefabResolver)
                return nullptr;

            const auto cacheKey = assetId.ToString() + "\n" + subAssetKey;
            const auto cached = sharedResolverCache.find(cacheKey);
            if (cached != sharedResolverCache.end())
                return cached->second;

            auto prefab = prefabResolver(assetId, subAssetKey);
            if (!prefab.has_value())
            {
                sharedResolverCache.emplace(cacheKey, nullptr);
                return nullptr;
            }

            auto shared = std::make_shared<NLS::Engine::PrefabArtifact>(std::move(*prefab));
            sharedResolverCache.emplace(cacheKey, shared);
            return shared;
        },
        synchronousAssetReferencePrewarm);
}

PrefabOperationResult PrefabUtilityFacade::RestorePrefabInstancesFromSceneDocument(
    const NLS::Engine::ObjectGraphDocument& sceneDocument,
    NLS::Engine::Scene& scene,
    NLS::Core::AssetId sceneAssetId,
    PrefabInstanceRegistry& instanceRegistry,
    const std::function<std::shared_ptr<const NLS::Engine::PrefabArtifact>(
        NLS::Core::AssetId,
        const std::string&)>& prefabResolver,
    const bool synchronousAssetReferencePrewarm) const
{
    PrefabOperationResult result;
    result.status = PrefabOperationStatus::Committed;

    const auto* sceneRecord = FindObjectRecord(sceneDocument, sceneDocument.root);
    if (!sceneRecord)
        return result;

    const auto* gameObjects = FindProperty(*sceneRecord, "gameObjects");
    if (!gameObjects || gameObjects->value.GetKind() != NLS::Engine::PropertyValue::Kind::Array)
        return result;

    const auto& rootValues = gameObjects->value.GetArray();
    const auto legacySceneObjectsById = BuildSceneObjectsByObjectId(sceneDocument, scene);

    if (!sceneDocument.prefabInstances.empty())
    {
        auto engineStyleRestore = RestoreEngineStylePrefabInstancesFromSceneDocument(
            sceneDocument,
            scene,
            sceneAssetId,
            instanceRegistry,
            prefabResolver,
            synchronousAssetReferencePrewarm);
        result.status = engineStyleRestore.status;
        result.diagnostics.insert(
            result.diagnostics.end(),
            engineStyleRestore.diagnostics.begin(),
            engineStyleRestore.diagnostics.end());
    }

    for (const auto& rootValue : rootValues)
    {
        if (rootValue.GetKind() != NLS::Engine::PropertyValue::Kind::OwnedReference)
            continue;

        const auto* rootRecord = FindObjectRecord(sceneDocument, rootValue.GetObjectId());
        if (!rootRecord)
            continue;

        const auto liveRoot = legacySceneObjectsById.find(rootRecord->id);
        if (liveRoot == legacySceneObjectsById.end() || !liveRoot->second)
            continue;

        auto* sceneRoot = liveRoot->second;

        const auto* scenePrefab = FindProperty(*rootRecord, "scenePrefab");
        if (!scenePrefab || scenePrefab->value.GetKind() != NLS::Engine::PropertyValue::Kind::ObjectReference)
        {
            continue;
        }

        const auto& reference = scenePrefab->value.GetObjectReference();
        if (!reference.guid.IsValid())
            continue;

        const auto prefabAssetId = NLS::Core::AssetId(reference.guid);
        const auto prefabSubAssetKey = reference.filePath;
        auto prefab = prefabResolver ? prefabResolver(prefabAssetId, prefabSubAssetKey) : nullptr;
        if (!prefab)
        {
            RegisterScenePrefabRecoveryInstance(
                instanceRegistry,
                *sceneRoot,
                sceneAssetId,
                prefabAssetId,
                prefabSubAssetKey,
                *rootRecord);
            result.status = PrefabOperationStatus::Failed;
            AddDiagnostic(
                result,
                "scene-prefab-restore-missing-artifact",
                "Scene prefab instance could not be restored because the prefab artifact was not available.");
            continue;
        }

        InstantiatePrefabRequest request;
        request.constPrefab = prefab.get();
        request.prefabAssetId = prefabAssetId;
        request.prefabSubAssetKey = prefabSubAssetKey;
        request.sceneAssetId = sceneAssetId;

        auto connect = ConvertResult(
            PrefabEditorWorkflow().ConnectExistingPrefabInstance(request, *sceneRoot));

        result.diagnostics.insert(result.diagnostics.end(), connect.diagnostics.begin(), connect.diagnostics.end());

        if (connect.status != PrefabOperationStatus::Committed || !connect.instance.has_value())
        {
            RegisterScenePrefabRecoveryInstance(
                instanceRegistry,
                *sceneRoot,
                sceneAssetId,
                prefabAssetId,
                prefabSubAssetKey,
                *rootRecord);
            result.status = PrefabOperationStatus::Failed;
            AddDiagnostic(
                result,
                "scene-prefab-restore-connect-failed",
                "Scene prefab instance metadata was preserved because the prefab artifact could not be reconnected to the scene root.");
            continue;
        }

        instanceRegistry.Register(static_cast<PrefabInstanceRecord&&>(*connect.instance));
    }

    return result;
}

PrefabOperationResult PrefabUtilityFacade::CreateVariant(
    const CreateEditableVariantRequest& request) const
{
    return ConvertResult(PrefabEditorWorkflow().CreateEditableVariant(request));
}

std::vector<PrefabOverrideDescriptor> PrefabUtilityFacade::GetPrefabOverrides(
    const PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    const bool includeDefaultOverrides) const
{
    const auto editorOverrides = PrefabEditorWorkflow().DiscoverOverrides(prefab, instance);
    return DescribeEditorOverrides(prefab, instance, editorOverrides, includeDefaultOverrides);
}

std::vector<PrefabOverrideDescriptor> PrefabUtilityFacade::GetPrefabOverridesForObject(
    const PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    NLS::Engine::GameObject& liveObject,
    const bool includeDefaultOverrides) const
{
    const auto editorOverrides = PrefabEditorWorkflow().DiscoverOverridesForObject(
        prefab,
        instance,
        liveObject);
    return DescribeEditorOverrides(prefab, instance, editorOverrides, includeDefaultOverrides);
}

std::vector<PrefabOverrideDescriptor> PrefabUtilityFacade::GetPrefabOverrideMarkersForObject(
    const PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    NLS::Engine::GameObject& liveObject,
    const bool includeDefaultOverrides) const
{
    auto markers = DescribeEditorOverrideMarkers(
        instance,
        PrefabEditorWorkflow().DiscoverOverridesForObject(
            prefab,
            instance,
            liveObject,
            false),
        includeDefaultOverrides);

    // Stored patches are already authoritative override identities. The full
    // discovery path copies every patch payload and de-duplicates them against
    // the discovered set; markers only need identity and kind, so index them
    // directly without materializing values.
    markers.reserve(markers.size() + instance.localPatches.size());
    for (const auto& patch : instance.localPatches)
    {
        if (patch.type != NLS::Engine::PatchOperationType::ReplaceProperty)
            continue;

        PrefabOverrideDescriptor marker;
        marker.kind = ConvertOverrideKind(NLS::Engine::ClassifyPrefabOverridePatch(
            patch,
            includeDefaultOverrides));
        if (!includeDefaultOverrides && marker.kind == PrefabOverrideKind::DefaultOverride)
            continue;

        marker.sourceObject = patch.target;
        marker.propertyPath = patch.property;
        marker.patch.type = patch.type;
        marker.patch.target = patch.target;
        marker.patch.property = patch.property;
        marker.patch.object = patch.object;
        marker.patch.index = patch.index;
        marker.patch.hasIndex = patch.hasIndex;
        marker.defaultOverride = marker.kind == PrefabOverrideKind::DefaultOverride;
        marker.canApply = instance.prefabAssetId.IsValid();
        marker.canRevert = true;
        markers.push_back(std::move(marker));
    }
    return markers;
}

PrefabOperationResult PrefabUtilityFacade::ApplySingleOverride(
    PrefabArtifact& prefab,
    const PrefabOverrideDescriptor& overrideRecord,
    const bool targetGeneratedReadOnly) const
{
    return ApplyOverrideGroup(prefab, {overrideRecord}, targetGeneratedReadOnly);
}

PrefabOperationResult PrefabUtilityFacade::ApplyOverrideGroup(
    PrefabArtifact& prefab,
    const std::vector<PrefabOverrideDescriptor>& overrides,
    const bool targetGeneratedReadOnly) const
{
    if(NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>() &&
        NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>().GetPlayDomainId())
    {
        PrefabOperationResult result;result.status=PrefabOperationStatus::Rejected;
        AddDiagnostic(result,"prefab-apply-disabled-during-play","Stop Play before applying prefab overrides.");return result;
    }
    if (targetGeneratedReadOnly || IsGeneratedModelPrefab(prefab))
    {
        PrefabOperationResult result;
        result.status = PrefabOperationStatus::Rejected;
        AddDiagnostic(
            result,
            "prefab-generated-read-only",
            "Generated model prefab assets are read-only; apply overrides to an editable variant.");
        return result;
    }

    return ConvertResult(PrefabEditorWorkflow().ApplyAllOverrides(prefab, ToEditorOverrides(overrides)));
}

PrefabOperationResult PrefabUtilityFacade::MaterializeOverrideView(
    PrefabArtifact& prefab,
    const std::vector<PrefabOverrideDescriptor>& overrides) const
{
    return ConvertResult(PrefabEditorWorkflow().ApplyAllOverrides(prefab, ToEditorOverrides(overrides)));
}

PrefabOperationResult PrefabUtilityFacade::ApplyPrefabInstance(
    PrefabArtifact& prefab,
    const std::vector<PrefabOverrideDescriptor>& overrides,
    const bool targetGeneratedReadOnly) const
{
    return ApplyOverrideGroup(prefab, overrides, targetGeneratedReadOnly);
}

PrefabApplyTarget PrefabUtilityFacade::ResolveNearestEditableApplyTarget(
    PrefabArtifact& candidatePrefab,
    const PrefabOverrideDescriptor& overrideRecord) const
{
    PrefabApplyTarget target;
    target.prefabLayer = overrideRecord.owningPrefabLayer;

    if (IsGeneratedModelPrefab(candidatePrefab))
    {
        target.rejected = true;
        target.diagnostics.push_back({
            "prefab-generated-read-only",
            "Generated model prefab assets are read-only; route apply to an editable variant layer."
        });
        return target;
    }

    target.editablePrefab = &candidatePrefab;
    if (target.prefabLayer.empty())
        target.prefabLayer = candidatePrefab.graph.basePrefab.has_value()
            ? candidatePrefab.graph.basePrefab->filePath
            : std::string {};
    return target;
}

PrefabOperationResult PrefabUtilityFacade::RevertSingleOverride(
    PrefabInstanceRecord& instance,
    const PrefabOverrideDescriptor& overrideRecord) const
{
    return ConvertResult(PrefabEditorWorkflow().RevertSelectedOverride(instance, overrideRecord.patch));
}

PrefabOperationResult PrefabUtilityFacade::RevertOverrideGroup(
    PrefabInstanceRecord& instance,
    const std::vector<PrefabOverrideDescriptor>& overrides) const
{
    PrefabOperationResult result;
    result.status = PrefabOperationStatus::Committed;
    for (const auto& overrideRecord : overrides)
    {
        auto revert = RevertSingleOverride(instance, overrideRecord);
        result.diagnostics.insert(result.diagnostics.end(), revert.diagnostics.begin(), revert.diagnostics.end());
        result.dependencyRefreshRequests.insert(
            result.dependencyRefreshRequests.end(),
            revert.dependencyRefreshRequests.begin(),
            revert.dependencyRefreshRequests.end());
        if (revert.status != PrefabOperationStatus::Committed)
            result.status = revert.status;
    }
    result.instance = instance;
    return result;
}

PrefabOperationResult PrefabUtilityFacade::RevertPrefabInstance(
    PrefabInstanceRecord& instance) const
{
    return ConvertResult(PrefabEditorWorkflow().RevertAllOverrides(instance));
}

Event<PrefabInstanceRecord&> PrefabUtilityFacade::PrefabInstanceUpdatedEvent;

PrefabOperationResult PrefabUtilityFacade::RefreshConnectedInstance(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& prefab) const
{
    auto result = ConvertResult(PrefabEditorWorkflow().RefreshConnectedInstance(instance, prefab));
    if (result.status == PrefabOperationStatus::Committed)
        PrefabInstanceUpdatedEvent.Invoke(instance);
    return result;
}

std::vector<NLS::Engine::GameObject*> PrefabUtilityFacade::FindAllInstancesOfPrefab(
    PrefabInstanceRegistry& registry,
    const NLS::Core::AssetId& prefabAssetId,
    const std::string& prefabSubAssetKey) const
{
    std::vector<NLS::Engine::GameObject*> roots;
    for (auto* instance : registry.FindInstancesForPrefab(prefabAssetId, prefabSubAssetKey))
    {
        if (instance && instance->instanceRoot)
            roots.push_back(instance->instanceRoot);
    }
    return roots;
}

PrefabOperationResult PrefabUtilityFacade::CreateEmptyPrefab(
    NLS::Core::AssetId destinationAssetId,
    const std::filesystem::path& destinationPath) const
{
    NLS::Engine::GameObject empty("EmptyPrefab");
    return SaveAsPrefabAsset(empty, destinationAssetId, destinationPath);
}

std::vector<NLS::Engine::PrefabPropertyModification> PrefabUtilityFacade::GetPropertyModifications(
    const NLS::Engine::PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    const bool includeDefaultOverrides) const
{
    std::vector<NLS::Engine::PrefabPropertyModification> modifications;
    for (const auto& descriptor : GetPrefabOverrides(prefab, instance, includeDefaultOverrides))
    {
        modifications.push_back(NLS::Engine::BuildPrefabPropertyModification(
            prefab,
            descriptor.sourceObject,
            descriptor.instanceObject,
            descriptor.propertyPath,
            descriptor.patch,
            descriptor.owningPrefabLayer,
            includeDefaultOverrides));
    }
    return modifications;
}

PrefabOperationResult PrefabUtilityFacade::SetPropertyModifications(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& prefab,
    const std::vector<NLS::Engine::PrefabPropertyModification>& modifications) const
{
    auto result = ConvertResult(
        PrefabEditorWorkflow().SetPrefabInstancePropertyModifications(instance, prefab, modifications));
    if (result.status == PrefabOperationStatus::Committed)
        PrefabInstanceUpdatedEvent.Invoke(instance);
    return result;
}

PrefabOperationResult PrefabUtilityFacade::RecordPrefabInstancePropertyModifications(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& prefab) const
{
    return ConvertResult(
        PrefabEditorWorkflow().RecordPrefabInstancePropertyModifications(instance, prefab));
}

PrefabOperationResult PrefabUtilityFacade::RemoveUnusedOverrides(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& currentPrefab) const
{
    return ConvertResult(PrefabEditorWorkflow().RemoveUnusedOverrides(instance, currentPrefab));
}

PrefabOperationResult PrefabUtilityFacade::RemoveUnusedOverrides(
    const std::span<PrefabInstanceRecord* const> instances,
    const NLS::Engine::PrefabArtifact& currentPrefab) const
{
    PrefabOperationResult result;
    result.status = PrefabOperationStatus::Committed;
    for (auto* instance : instances)
    {
        if (!instance)
        {
            result.status = PrefabOperationStatus::Rejected;
            AddDiagnostic(
                result,
                "prefab-remove-unused-instance-null",
                "Removing unused prefab overrides does not accept null instances.");
            continue;
        }

        auto cleaned = RemoveUnusedOverrides(*instance, currentPrefab);
        result.diagnostics.insert(result.diagnostics.end(), cleaned.diagnostics.begin(), cleaned.diagnostics.end());
        result.dependencyRefreshRequests.insert(
            result.dependencyRefreshRequests.end(),
            cleaned.dependencyRefreshRequests.begin(),
            cleaned.dependencyRefreshRequests.end());
        if (cleaned.status != PrefabOperationStatus::Committed)
            result.status = cleaned.status;
    }
    return result;
}

PrefabOperationResult PrefabUtilityFacade::ReplacePrefabAssetOfPrefabInstance(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& newPrefab,
    const NLS::Core::AssetId& newPrefabAssetId,
    const std::string& newPrefabSubAssetKey,
    const PrefabReplacingSettings& settings) const
{
    if (settings.objectMatchMode != PrefabObjectMatchMode::ByHierarchy)
    {
        PrefabOperationResult result;
        result.status = PrefabOperationStatus::Rejected;
        AddDiagnostic(
            result,
            "prefab-replace-match-mode-unsupported",
            "Replacing a prefab instance by this matching mode is not supported; use ByHierarchy.");
        return result;
    }

    const auto flags = static_cast<uint32_t>(settings.prefabOverridesOptions);
    const auto cleared = [&flags](const PrefabOverridesOptions option)
    {
        return (flags & static_cast<uint32_t>(option)) != 0;
    };
    const PrefabReplaceSettings workflowSettings{
        !cleared(PrefabOverridesOptions::ClearNonDefaultPropertyOverrides),
        !cleared(PrefabOverridesOptions::ClearAddedComponents),
        !cleared(PrefabOverridesOptions::ClearRemovedComponents),
        !cleared(PrefabOverridesOptions::ClearAddedGameObjects),
        !cleared(PrefabOverridesOptions::ClearRemovedGameObjects),
        settings.changeRootNameToAssetName};

    auto result = ConvertResult(PrefabEditorWorkflow().ReplacePrefabInstance(
        instance,
        {&newPrefab, newPrefabAssetId, newPrefabSubAssetKey},
        workflowSettings));
    if (result.status == PrefabOperationStatus::Committed)
        PrefabInstanceUpdatedEvent.Invoke(instance);
    return result;
}

PrefabOperationResult PrefabUtilityFacade::ReplacePrefabAssetOfPrefabInstances(
    const std::span<PrefabInstanceRecord* const> instances,
    const NLS::Engine::PrefabArtifact& newPrefab,
    const NLS::Core::AssetId& newPrefabAssetId,
    const std::string& newPrefabSubAssetKey,
    const PrefabReplacingSettings& settings) const
{
    PrefabOperationResult result;
    result.status = PrefabOperationStatus::Committed;
    for (auto* instance : instances)
    {
        if (!instance)
        {
            result.status = PrefabOperationStatus::Rejected;
            AddDiagnostic(
                result,
                "prefab-replace-instance-null",
                "Replacing prefab instances does not accept null instances.");
            continue;
        }

        auto replaced = ReplacePrefabAssetOfPrefabInstance(
            *instance, newPrefab, newPrefabAssetId, newPrefabSubAssetKey, settings);
        result.diagnostics.insert(result.diagnostics.end(), replaced.diagnostics.begin(), replaced.diagnostics.end());
        result.dependencyChanges.insert(
            result.dependencyChanges.end(), replaced.dependencyChanges.begin(), replaced.dependencyChanges.end());
        result.dependencyRefreshRequests.insert(
            result.dependencyRefreshRequests.end(),
            replaced.dependencyRefreshRequests.begin(),
            replaced.dependencyRefreshRequests.end());
        if (replaced.status != PrefabOperationStatus::Committed)
            result.status = replaced.status;
        else
            result.instance = *instance;
    }
    return result;
}

PrefabOperationResult PrefabUtilityFacade::ConvertToPrefabInstance(
    NLS::Engine::GameObject& root,
    const NLS::Engine::PrefabArtifact& prefab,
    const NLS::Core::AssetId& prefabAssetId,
    const std::string& prefabSubAssetKey,
    const NLS::Core::AssetId& sceneAssetId,
    const ConvertToPrefabInstanceSettings& settings) const
{
    if (settings.objectMatchMode != PrefabObjectMatchMode::ByHierarchy)
    {
        PrefabOperationResult result;
        result.status = PrefabOperationStatus::Rejected;
        AddDiagnostic(
            result,
            "prefab-convert-match-mode-unsupported",
            "Converting to a prefab instance by this matching mode is not supported; use ByHierarchy.");
        return result;
    }

    const PrefabConvertSettings workflowSettings{
        settings.componentsNotMatchedBecomesOverride,
        settings.gameObjectsNotMatchedBecomesOverride,
        settings.recordPropertyOverridesOfMatches,
        settings.changeRootNameToAssetName};
    auto result = ConvertResult(PrefabEditorWorkflow().ConvertToPrefabInstance(
        {&prefab, prefabAssetId, prefabSubAssetKey, sceneAssetId, &root, {}},
        workflowSettings));
    if (result.status == PrefabOperationStatus::Committed && result.instance.has_value())
        PrefabInstanceUpdatedEvent.Invoke(*result.instance);
    return result;
}

PrefabOperationResult PrefabUtilityFacade::ConvertToPrefabInstances(
    const std::span<NLS::Engine::GameObject* const> roots,
    const NLS::Engine::PrefabArtifact& prefab,
    const NLS::Core::AssetId& prefabAssetId,
    const std::string& prefabSubAssetKey,
    const NLS::Core::AssetId& sceneAssetId,
    const ConvertToPrefabInstanceSettings& settings) const
{
    PrefabOperationResult result;
    result.status = PrefabOperationStatus::Committed;
    for (auto* root : roots)
    {
        if (!root)
        {
            result.status = PrefabOperationStatus::Rejected;
            AddDiagnostic(
                result,
                "prefab-convert-root-null",
                "Converting plain objects to prefab instances does not accept null roots.");
            continue;
        }

        auto converted = ConvertToPrefabInstance(
            *root, prefab, prefabAssetId, prefabSubAssetKey, sceneAssetId, settings);
        result.diagnostics.insert(result.diagnostics.end(), converted.diagnostics.begin(), converted.diagnostics.end());
        result.dependencyChanges.insert(
            result.dependencyChanges.end(), converted.dependencyChanges.begin(), converted.dependencyChanges.end());
        result.dependencyRefreshRequests.insert(
            result.dependencyRefreshRequests.end(),
            converted.dependencyRefreshRequests.begin(),
            converted.dependencyRefreshRequests.end());
        if (converted.status != PrefabOperationStatus::Committed)
            result.status = converted.status;
        else
            result.instance = converted.instance;
    }
    return result;
}

std::vector<PrefabDragReplaceMenuItem> PrefabUtilityFacade::GetDragReplaceMenuItems(
    NLS::Engine::GameObject& droppedUpon,
    const NLS::Engine::PrefabArtifact& prefab,
    PrefabInstanceRegistry& registry) const
{
    std::vector<PrefabDragReplaceMenuItem> items;

    if (auto* record = registry.FindRootInstance(droppedUpon))
    {
        const bool hasOverrides = !GetPrefabOverrides(prefab, *record, false).empty();
        items.push_back({"Replace", PrefabDragReplaceAction::Replace, true, false});
        if (hasOverrides)
        {
            items.push_back({"Replace and Keep Overrides", PrefabDragReplaceAction::ReplaceAndKeepOverrides, true, false});
        }
        else
        {
            items.push_back({"Replace and Keep Overrides", PrefabDragReplaceAction::ReplaceAndKeepOverrides, false, false});
        }
    }
    else if (registry.FindInstance(droppedUpon) == nullptr)
    {
        items.push_back({"Replace", PrefabDragReplaceAction::Replace, true, false});
        items.push_back({"Reconnect Prefab", PrefabDragReplaceAction::Reconnect, true, false});
    }
    else
    {
        // Part of a prefab instance but not its root: no menu is shown for this target.
        return items;
    }

    items.push_back({{}, PrefabDragReplaceAction::Cancel, true, true});
    items.push_back({"Add as Child", PrefabDragReplaceAction::AddAsChild, true, false});
    items.push_back({{}, PrefabDragReplaceAction::Cancel, true, true});
    items.push_back({"Cancel", PrefabDragReplaceAction::Cancel, true, false});
    return items;
}

PrefabOperationResult PrefabUtilityFacade::ExecuteDragReplaceAction(
    const PrefabDragReplaceAction action,
    NLS::Engine::GameObject& droppedUpon,
    const NLS::Engine::PrefabArtifact& prefab,
    const NLS::Core::AssetId& prefabAssetId,
    const std::string& prefabSubAssetKey,
    PrefabInstanceRegistry& registry,
    const NLS::Core::AssetId& sceneAssetId) const
{
    switch (action)
    {
        case PrefabDragReplaceAction::Replace:
        case PrefabDragReplaceAction::ReplaceAndKeepOverrides:
        {
            if (auto* record = registry.FindRootInstance(droppedUpon))
            {
                PrefabReplacingSettings settings;
                if (action == PrefabDragReplaceAction::ReplaceAndKeepOverrides)
                {
                    settings.prefabOverridesOptions = PrefabOverridesOptions::KeepAllPossibleOverrides;
                }
                else
                {
                    settings.prefabOverridesOptions = GetPrefabOverrides(prefab, *record, false).empty() ? PrefabOverridesOptions::KeepAllPossibleOverrides : PrefabOverridesOptions::ClearAllNonDefaultOverrides;
                }
                return ReplacePrefabAssetOfPrefabInstance(
                    *record, prefab, prefabAssetId, prefabSubAssetKey, settings);
            }

            ConvertToPrefabInstanceSettings convertSettings;
            const bool createOverrides = action == PrefabDragReplaceAction::ReplaceAndKeepOverrides;
            convertSettings.componentsNotMatchedBecomesOverride = createOverrides;
            convertSettings.gameObjectsNotMatchedBecomesOverride = createOverrides;
            convertSettings.recordPropertyOverridesOfMatches = createOverrides;
            auto converted = ConvertToPrefabInstance(
                droppedUpon, prefab, prefabAssetId, prefabSubAssetKey, sceneAssetId, convertSettings);
            if (converted.status == PrefabOperationStatus::Committed && converted.instance.has_value())
                registry.Register(*converted.instance);
            return converted;
        }
        case PrefabDragReplaceAction::Reconnect:
        {
            ConvertToPrefabInstanceSettings convertSettings;
            convertSettings.componentsNotMatchedBecomesOverride = true;
            convertSettings.gameObjectsNotMatchedBecomesOverride = true;
            convertSettings.recordPropertyOverridesOfMatches = true;
            auto converted = ConvertToPrefabInstance(
                droppedUpon, prefab, prefabAssetId, prefabSubAssetKey, sceneAssetId, convertSettings);
            if (converted.status == PrefabOperationStatus::Committed && converted.instance.has_value())
                registry.Register(*converted.instance);
            return converted;
        }
        case PrefabDragReplaceAction::AddAsChild:
        case PrefabDragReplaceAction::Cancel:
            break;
    }

    PrefabOperationResult result;
    result.status = PrefabOperationStatus::Rejected;
    AddDiagnostic(
        result,
        "prefab-drag-replace-caller-handled",
        "This drag-replace action is executed by the caller through the Undo creation path.");
    return result;
}

std::optional<NLS::Engine::ObjectId> PrefabUtilityFacade::GetCorrespondingObjectFromSource(
    const PrefabInstanceRecord& instance,
    const NLS::Engine::GameObject& instanceObject) const
{
    const auto found = instance.sourceByInstanceObject.find(&instanceObject);
    if (found == instance.sourceByInstanceObject.end())
        return std::nullopt;
    return found->second;
}

std::optional<NLS::Engine::ObjectId> PrefabUtilityFacade::GetOriginalSourceObject(
    const PrefabInstanceRecord& instance,
    const NLS::Engine::GameObject& instanceObject) const
{
    return GetCorrespondingObjectFromSource(instance, instanceObject);
}

NLS::Engine::GameObject* PrefabUtilityFacade::GetNearestPrefabInstanceRoot(
    const PrefabInstanceRecord& instance,
    const NLS::Engine::GameObject& instanceObject) const
{
    if (!instance.instanceRoot)
        return nullptr;

    if (&instanceObject == instance.instanceRoot || instanceObject.IsDescendantOf(instance.instanceRoot))
        return instance.instanceRoot;
    return nullptr;
}

NLS::Engine::GameObject* PrefabUtilityFacade::GetOutermostPrefabInstanceRoot(
    const PrefabInstanceRecord& instance,
    const NLS::Engine::GameObject& instanceObject) const
{
    return GetNearestPrefabInstanceRoot(instance, instanceObject);
}

PrefabOperationResult PrefabUtilityFacade::ValidateNestedPrefabs(
    const std::vector<PrefabArtifact>& prefabs) const
{
    return ConvertResult(PrefabEditorWorkflow().ValidateNestedPrefabs(prefabs));
}

MissingPrefabRecoveryRecord PrefabUtilityFacade::BuildMissingPrefabRecoveryRecord(
    const PrefabInstanceRecord& instance) const
{
    return BuildMissingPrefabRecoveryRecord(instance, {});
}

MissingPrefabRecoveryRecord PrefabUtilityFacade::BuildMissingPrefabRecoveryRecord(
    const PrefabInstanceRecord& instance,
    const std::vector<PrefabOverrideDescriptor>& overrides) const
{
    MissingPrefabRecoveryRecord recovery;
    recovery.missingPrefabAssetId = instance.prefabAssetId;
    recovery.missingPrefabSubAssetKey = instance.prefabSubAssetKey;
    recovery.preservedInstanceRoot = instance.instanceRoot;
    recovery.preservedOverrides = instance.localPatches;
    recovery.preservedOverrideRecords = overrides;
    recovery.preservedSourceToInstance = instance.sourceToInstance;
    recovery.preservedSourceByInstanceObject = instance.sourceByInstanceObject;
    return recovery;
}

PrefabOperationResult PrefabUtilityFacade::UnpackPrefabInstance(
    PrefabInstanceRecord& instance,
    const PrefabUnpackMode mode) const
{
    auto nestedReferences = instance.preservedAssetReferences;
    auto nestedInstances = instance.nestedInstances;
    nestedReferences.erase(
        std::remove_if(
            nestedReferences.begin(),
            nestedReferences.end(),
            [](const ObjectIdentifier& reference)
            {
                return !reference.guid.IsValid();
            }),
        nestedReferences.end());

    auto result = ConvertResult(PrefabEditorWorkflow().UnpackPrefabInstance(instance));
    if (result.status != PrefabOperationStatus::Committed)
        return result;

    if (mode == PrefabUnpackMode::OutermostRoot)
    {
        result.preservedNestedPrefabLinks = std::move(nestedReferences);
        instance.nestedInstances = std::move(nestedInstances);
        if (result.instance.has_value())
            result.instance->nestedInstances = instance.nestedInstances;
    }
    else
    {
        result.detachedNestedPrefabLinks = std::move(nestedReferences);
    }
    return result;
}

}
