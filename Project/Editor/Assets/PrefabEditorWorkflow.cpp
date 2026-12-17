#include "Assets/PrefabEditorWorkflow.h"

#include "Assets/AssetThumbnailService.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/ResidentPrefabPreviewRegistry.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Profiling/PerformanceStageStats.h"
#include "Reflection/Type.h"
#include "Reflection/TypeCreator.h"
#include "Serialize/ObjectGraphInstantiator.h"
#include "Serialize/ObjectGraphObjectRef.h"
#include "Serialize/ObjectReferenceResolver.h"
#include "Serialize/ObjectGraphSerializer.h"
#include "Serialize/ObjectGraphWriter.h"
#include "Core/EditorActions.h"
#include <ServiceLocator.h>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace NLS::Editor
{
namespace
{
using NLS::Engine::GameObject;
using NLS::Engine::PrefabArtifact;
using NLS::Engine::PrefabResolvedAsset;
using NLS::Engine::ObjectGraphDocument;
using NLS::Engine::ObjectId;
using NLS::Engine::ObjectIdentifier;
using NLS::Engine::ObjectRecord;
using NLS::Engine::PatchOperation;
using NLS::Engine::PatchOperationType;
using NLS::Engine::PropertyRecord;
using NLS::Engine::PropertyValue;

const std::string& GameObjectTypeName()
{
    static const std::string name = NLS_TYPEOF(GameObject).GetName();
    return name;
}

bool IsGameObjectRecord(const ObjectRecord& record)
{
    return record.typeName == GameObjectTypeName();
}

ObjectId MakePrefabInstanceObjectId(
    const std::string& instanceSeed,
    const ObjectId& sourceObject)
{
    return ObjectId(NLS::Guid::NewDeterministic(
        "Prefab.Instance:" + instanceSeed + ":" + sourceObject.GetGuid().ToString()));
}

std::vector<PrefabInstanceRecord> BuildNestedInstanceRecords(
    const PrefabArtifact& artifact,
    const std::vector<NLS::Engine::ObjectIdentifier>& references,
    NLS::Core::AssetId sceneAssetId,
    GameObject* parentRoot);

void AddDiagnostic(
    PrefabEditorOperationResult& result,
    std::string code,
    std::string message)
{
    result.diagnostics.push_back({std::move(code), std::move(message)});
}

void PublishResidentPreviewForLiveInstance(
    const InstantiatePrefabRequest& request,
    const PrefabArtifact& prefab,
    const std::unordered_map<const GameObject*, ObjectId>& sourceByInstanceObject)
{
    if (sourceByInstanceObject.empty() ||
        !NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
    {
        return;
    }

    auto& context = NLS::Core::ServiceLocator::Get<
        NLS::Editor::EditorActions>().GetContext();
    if (context.residentPrefabPreviewRegistry == nullptr)
        return;

    const auto loadedKey = TryGetImportedPrefabLoadKeyForArtifact(prefab);
    auto sourceAssetPath = request.prefabAssetPath;
    if (sourceAssetPath.empty() && loadedKey.has_value())
        sourceAssetPath = loadedKey->source.sourceAssetPath;
    const auto artifactPath = loadedKey.has_value()
        ? loadedKey->prefabArtifactPath
        : std::string {};
    const auto runtimeCacheIdentity = loadedKey.has_value()
        ? loadedKey->runtimeCacheIdentity
        : std::string {};

    if (auto sceneLease = context.residentPrefabPreviewRegistry->EnsureLivePrefabSnapshotForScene(
            std::filesystem::path(context.projectPath),
            request.prefabAssetId,
            sourceAssetPath,
            request.prefabSubAssetKey,
            artifactPath,
            runtimeCacheIdentity,
            prefab,
            sourceByInstanceObject,
            context.meshManager,
            context.materialManager,
            &context.textureManager,
            context.resourceLifetimeRegistry);
        sceneLease.has_value())
    {
        context.sceneResidentPrefabPreviewLeases.push_back(std::move(*sceneLease));
    }
}

void AddDependencyRefreshRequest(
    PrefabEditorOperationResult& result,
    NLS::Core::AssetDependencyRecord dependency)
{
    result.dependencyRefreshRequests.push_back(std::move(dependency));
}

void AddDependencyChange(
    PrefabEditorOperationResult& result,
    NLS::Core::AssetDependencyChangeKind change,
    NLS::Core::AssetId owner,
    NLS::Core::AssetDependencyRecord dependency)
{
    result.dependencyChanges.push_back({change, owner, std::move(dependency)});
}

void AddSerializationDiagnostics(
    PrefabEditorOperationResult& result,
    const NLS::Engine::SerializationDiagnosticList& diagnostics)
{
    for (const auto& diagnostic : diagnostics.GetItems())
        result.diagnostics.push_back({"prefab-serialization-diagnostic", diagnostic.GetMessage()});
}

bool HasMultipleSelectedRoots(const CreatePrefabFromSelectionRequest& request)
{
    return request.selectedRoots.size() > 1u;
}

const ObjectRecord* FindObjectRecord(
    const ObjectGraphDocument& graph,
    const ObjectId& id)
{
    for (const auto& object : graph.objects)
    {
        if (object.id == id)
            return &object;
    }
    return nullptr;
}

ObjectRecord* FindMutableObjectRecord(
    ObjectGraphDocument& graph,
    const ObjectId& id)
{
    for (auto& object : graph.objects)
    {
        if (object.id == id)
            return &object;
    }
    return nullptr;
}

std::optional<std::string> ReadStringProperty(
    const ObjectRecord* record,
    const std::string& propertyName)
{
    if (!record)
        return std::nullopt;

    for (const auto& property : record->properties)
    {
        if (property.name == propertyName &&
            property.value.GetKind() == NLS::Engine::PropertyValue::Kind::String)
        {
            return property.value.GetString();
        }
    }

    return std::nullopt;
}

const PropertyRecord* FindProperty(const ObjectRecord& record, const std::string& propertyName)
{
    for (const auto& property : record.properties)
    {
        if (property.name == propertyName)
            return &property;
    }
    return nullptr;
}

PropertyRecord* FindMutableProperty(ObjectRecord& record, const std::string& propertyName)
{
    for (auto& property : record.properties)
    {
        if (property.name == propertyName)
            return &property;
    }
    return nullptr;
}

std::vector<ObjectId> ReadOwnedArray(
    const ObjectRecord& record,
    const std::string& propertyName)
{
    std::vector<ObjectId> ids;
    const auto* property = FindProperty(record, propertyName);
    if (!property || property->value.GetKind() != PropertyValue::Kind::Array)
        return ids;

    for (const auto& value : property->value.GetArray())
    {
        if (value.GetKind() == PropertyValue::Kind::OwnedReference)
            ids.push_back(value.GetObjectId());
    }
    return ids;
}

std::optional<PropertyValue> ReadPropertyValue(
    const ObjectRecord& record,
    const std::string& propertyName)
{
    const auto* property = FindProperty(record, propertyName);
    if (!property)
        return std::nullopt;
    return property->value;
}

bool PropertyValuesEqual(
    const PropertyValue& lhs,
    const PropertyValue& rhs)
{
    if (lhs.GetKind() != rhs.GetKind())
        return false;

    switch (lhs.GetKind())
    {
    case PropertyValue::Kind::Null:
        return true;
    case PropertyValue::Kind::Bool:
        return lhs.GetBool() == rhs.GetBool();
    case PropertyValue::Kind::Integer:
        return lhs.GetInteger() == rhs.GetInteger();
    case PropertyValue::Kind::Number:
        return lhs.GetNumber() == rhs.GetNumber();
    case PropertyValue::Kind::String:
        return lhs.GetString() == rhs.GetString();
    case PropertyValue::Kind::Guid:
        return lhs.GetGuid() == rhs.GetGuid();
    case PropertyValue::Kind::OwnedReference:
        return lhs.GetObjectId() == rhs.GetObjectId();
    case PropertyValue::Kind::ObjectReference:
        return lhs.GetObjectReference() == rhs.GetObjectReference() &&
            lhs.GetObjectReference().filePath == rhs.GetObjectReference().filePath;
    case PropertyValue::Kind::Array:
    {
        const auto& lhsArray = lhs.GetArray();
        const auto& rhsArray = rhs.GetArray();
        if (lhsArray.size() != rhsArray.size())
            return false;

        for (size_t index = 0; index < lhsArray.size(); ++index)
        {
            if (!PropertyValuesEqual(lhsArray[index], rhsArray[index]))
                return false;
        }
        return true;
    }
    case PropertyValue::Kind::Object:
    {
        const auto& lhsObject = lhs.GetObject();
        const auto& rhsObject = rhs.GetObject();
        if (lhsObject.size() != rhsObject.size())
            return false;

        for (size_t index = 0; index < lhsObject.size(); ++index)
        {
            if (lhsObject[index].first != rhsObject[index].first ||
                !PropertyValuesEqual(lhsObject[index].second, rhsObject[index].second))
            {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

bool ContainsAssetReferenceValue(const PropertyValue& value)
{
    switch (value.GetKind())
    {
    case PropertyValue::Kind::ObjectReference:
        return value.GetObjectReference().guid.IsValid();
    case PropertyValue::Kind::Array:
        return std::any_of(
            value.GetArray().begin(),
            value.GetArray().end(),
            ContainsAssetReferenceValue);
    case PropertyValue::Kind::Object:
        return std::any_of(
            value.GetObject().begin(),
            value.GetObject().end(),
            [](const auto& property)
            {
                return ContainsAssetReferenceValue(property.second);
            });
    default:
        return false;
    }
}

nlohmann::json ConvertPropertyValueToJson(const PropertyValue& value)
{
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
    case PropertyValue::Kind::ObjectReference:
    {
        const auto& reference = value.GetObjectReference();
        return reference.guid.IsValid() ? nlohmann::json(reference.filePath) : nlohmann::json(nullptr);
    }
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

void ApplyLiveComponentRecordFields(
    NLS::Engine::Component& component,
    const ObjectRecord& record)
{
    auto componentInstance = NLS::meta::Variant(&component, NLS::meta::variant_policy::WrapObject {});
    const auto type = component.GetType();
    if (!type.IsValid())
        return;

    for (const auto& property : record.properties)
    {
        if (ContainsAssetReferenceValue(property.value))
            continue;

        const auto field = type.GetField(property.name);
        if (!field.IsValid() || field.IsReadOnly())
            continue;

        const auto json = ConvertPropertyValueToJson(property.value);
        auto value = field.GetType().DeserializeJson(NLS::Json(json));
        field.SetValue(componentInstance, value);
    }
}

std::optional<std::string> ReadStringPropertyValue(
    const ObjectRecord& record,
    const std::string& propertyName)
{
    const auto value = ReadPropertyValue(record, propertyName);
    if (!value.has_value() || value->GetKind() != PropertyValue::Kind::String)
        return std::nullopt;
    return value->GetString();
}

const ObjectRecord* FindComponentRecordByType(
    const ObjectGraphDocument& graph,
    const std::vector<ObjectId>& componentIds,
    const std::string& typeName)
{
    for (const auto& componentId : componentIds)
    {
        const auto* record = FindObjectRecord(graph, componentId);
        if (record && record->typeName == typeName)
            return record;
    }
    return nullptr;
}

const ObjectRecord* FindNextUnmatchedComponentRecordByType(
    const ObjectGraphDocument& graph,
    const std::vector<ObjectId>& componentIds,
    const std::string& typeName,
    const std::unordered_set<ObjectId>& matchedIds)
{
    for (const auto& componentId : componentIds)
    {
        if (matchedIds.find(componentId) != matchedIds.end())
            continue;

        const auto* record = FindObjectRecord(graph, componentId);
        if (record && record->typeName == typeName)
            return record;
    }
    return nullptr;
}

ObjectId FindSourceObjectForInstance(
    const PrefabInstanceRecord& instance,
    const GameObject* instanceObject)
{
    const auto found = instance.sourceByInstanceObject.find(instanceObject);
    if (found != instance.sourceByInstanceObject.end())
        return found->second;
    return {};
}

ObjectId GetMappedInstanceId(
    const PrefabInstanceRecord& instance,
    const ObjectId& sourceObject)
{
    const auto found = instance.sourceToInstance.find(sourceObject);
    return found != instance.sourceToInstance.end() ? found->second : ObjectId {};
}

ObjectId MakeAddedObjectId(
    const PrefabInstanceRecord& instance,
    const std::string& propertyName,
    const std::string& typeName,
    const std::string& localName,
    size_t index)
{
    return ObjectId(NLS::Guid::NewDeterministic(
        "Prefab.LocalOverride:" +
        instance.prefabAssetId.GetGuid().ToString() + ":" +
        instance.prefabSubAssetKey + ":" +
        propertyName + ":" +
        typeName + ":" +
        localName + ":" +
        std::to_string(index)));
}

PrefabOverrideRecord MakeOverrideRecord(
    const PrefabInstanceRecord& instance,
    const ObjectId& sourceObject,
    const std::string& propertyPath,
    PatchOperation patch)
{
    PrefabOverrideRecord record;
    record.sourceObject = sourceObject;
    record.instanceObject = GetMappedInstanceId(instance, sourceObject);
    record.propertyPath = propertyPath;
    record.patch = std::move(patch);
    record.owningPrefabLayer = instance.prefabSubAssetKey;
    return record;
}

bool IsSameOwnedSequence(const std::vector<ObjectId>& lhs, const std::vector<ObjectId>& rhs)
{
    return lhs == rhs;
}

void AddMovedOwnedOverrides(
    const PrefabInstanceRecord& instance,
    const ObjectId& owner,
    const std::string& propertyName,
    const std::vector<ObjectId>& sourceOrder,
    const std::vector<ObjectId>& liveSourceOrder,
    std::vector<PrefabOverrideRecord>& overrides)
{
    if (IsSameOwnedSequence(sourceOrder, liveSourceOrder))
        return;

    for (size_t index = 0; index < liveSourceOrder.size(); ++index)
    {
        const auto& sourceObject = liveSourceOrder[index];
        if (index < sourceOrder.size() && sourceOrder[index] == sourceObject)
            continue;

        overrides.push_back(MakeOverrideRecord(
            instance,
            owner,
            propertyName,
            PatchOperation::MoveOwned(owner, propertyName, sourceObject, index)));
        return;
    }
}

ObjectRecord SerializeAddedComponent(
    NLS::Engine::Component& component,
    const ObjectId& objectId)
{
    auto record = NLS::Engine::ObjectGraphSerializer::SerializeObjectRecord(component, objectId);
    record.localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(objectId);
    record.debugName = component.GetType().GetName();
    return record;
}

void DiscoverMatchedComponentPropertyOverrides(
    const PrefabInstanceRecord& instance,
    const ObjectRecord& sourceComponent,
    NLS::Engine::Component& liveComponent,
    std::vector<PrefabOverrideRecord>& overrides)
{
    auto liveRecord = NLS::Engine::ObjectGraphSerializer::SerializeObjectRecord(
        liveComponent,
        sourceComponent.id);

    // Property counts on script/component payloads can be large enough that a
    // linear source lookup per live property dominates override discovery.
    std::unordered_map<std::string_view, const PropertyRecord*> sourceProperties;
    sourceProperties.reserve(sourceComponent.properties.size());
    for (const auto& sourceProperty : sourceComponent.properties)
        sourceProperties.emplace(sourceProperty.name, &sourceProperty);

    for (const auto& liveProperty : liveRecord.properties)
    {
        const auto sourceProperty = sourceProperties.find(liveProperty.name);
        if (sourceProperty != sourceProperties.end() &&
            PropertyValuesEqual(sourceProperty->second->value, liveProperty.value))
            continue;

        overrides.push_back(MakeOverrideRecord(
            instance,
            sourceComponent.id,
            liveProperty.name,
            PatchOperation::ReplaceProperty(
                sourceComponent.id,
                liveProperty.name,
                liveProperty.value)));
    }
}

std::vector<ObjectRecord> SerializeAddedGameObjectSubtree(GameObject& root, const ObjectId& rootId)
{
    auto prefab = NLS::Engine::ObjectGraphSerializer::SerializePrefab(root);
    std::vector<ObjectRecord> records = std::move(prefab.graph.objects);
    for (auto& record : records)
    {
        if (record.id == prefab.graph.root)
        {
            const auto oldRootId = record.id;
            const auto oldRootLocalIdentifierInFile = record.localIdentifierInFile;
            record.id = rootId;
            record.localIdentifierInFile = NLS::Engine::MakeLocalIdentifierInFile(rootId);
            for (auto& other : records)
            {
                for (auto& property : other.properties)
                {
                    if (property.value.GetKind() == PropertyValue::Kind::ObjectReference &&
                        !property.value.GetObjectReference().guid.IsValid() &&
                        property.value.GetObjectReference().localIdentifierInFile == oldRootLocalIdentifierInFile)
                    {
                        property.value = PropertyValue::ObjectReference(ObjectIdentifier::LocalObject(record.localIdentifierInFile));
                    }
                }
            }
            break;
        }
    }
    return records;
}

bool SetSerializedRootParent(
    std::vector<ObjectRecord>& records,
    const ObjectId& rootId,
    const ObjectId& parentId,
    const ObjectGraphDocument& referenceGraph)
{
    for (auto& record : records)
    {
        if (record.id != rootId)
            continue;

        const auto parentReference = referenceGraph.TryMakeObjectReference(parentId);
        if (!parentReference.has_value())
            return false;

        if (auto* parent = FindMutableProperty(record, "parent"))
            parent->value = PropertyValue::ObjectReference(*parentReference);
        else
            record.properties.push_back({
                "parent",
                PropertyValue::ObjectReference(*parentReference)
            });
        return true;
    }
    return false;
}

std::string ComponentTypeName(const NLS::Engine::Component& component)
{
    return component.GetType().GetName();
}

void MapInstanceHierarchy(
    const PrefabArtifact& prefab,
    const ObjectRecord& sourceRecord,
    GameObject& instanceObject,
    PrefabInstanceRecord& instance)
{
    const auto instanceSeed = instance.instanceRoot != nullptr
        ? std::to_string(instance.instanceRoot->GetInstanceID())
        : NLS::Guid::New().ToString();
    instance.sourceByInstanceObject.emplace(&instanceObject, sourceRecord.id);
    instance.sourceToInstance.emplace(
        sourceRecord.id,
        MakePrefabInstanceObjectId(instanceSeed, sourceRecord.id));

    const auto sourceComponents = ReadOwnedArray(sourceRecord, "components");
    const auto& liveComponents = instanceObject.GetComponents();
    const auto componentCount = std::min(sourceComponents.size(), liveComponents.size());
    for (size_t index = 0; index < componentCount; ++index)
    {
        const auto* component = liveComponents[index].get();
        const auto* componentRecord = FindObjectRecord(prefab.graph, sourceComponents[index]);
        if (!component || !componentRecord)
            continue;

        instance.sourceToInstance.emplace(
            componentRecord->id,
            MakePrefabInstanceObjectId(instanceSeed, componentRecord->id));
    }

    const auto sourceChildren = ReadOwnedArray(sourceRecord, "children");
    auto& liveChildren = instanceObject.GetChildren();
    const auto childCount = std::min(sourceChildren.size(), liveChildren.size());
    for (size_t index = 0; index < childCount; ++index)
    {
        auto* child = liveChildren[index];
        const auto* childRecord = FindObjectRecord(prefab.graph, sourceChildren[index]);
        if (child && childRecord)
            MapInstanceHierarchy(prefab, *childRecord, *child, instance);
    }
}

void ApplyRecordToLiveGameObject(GameObject& gameObject, const ObjectRecord& record)
{
    if (auto name = ReadStringPropertyValue(record, "name"))
        gameObject.SetName(*name);
    if (auto tag = ReadStringPropertyValue(record, "tag"))
        gameObject.SetTag(*tag);
    if (auto active = ReadPropertyValue(record, "active");
        active.has_value() && active->GetKind() == PropertyValue::Kind::Bool)
    {
        gameObject.SetActive(active->GetBool());
    }
}

GameObject* CreateLiveGameObjectFromRecord(const ObjectRecord& record)
{
    return new GameObject(
        ReadStringPropertyValue(record, "name").value_or(record.debugName),
        ReadStringPropertyValue(record, "tag").value_or(std::string {}));
}

NLS::Engine::Component* EnsureLiveComponentFromRecord(
    GameObject& owner,
    const ObjectRecord& record)
{
    const auto type = NLS::meta::Type::GetFromName(record.typeName);
    if (!type.IsValid() || !type.DerivesFrom(NLS_TYPEOF(NLS::Engine::Component)))
        return nullptr;

    for (const auto& component : owner.GetComponents())
    {
        if (component && component->GetType() == type)
            return component.get();
    }

    return owner.AddComponent(type);
}

// Reverting a removed component must add a fresh instance even when the owner already has another
// component of the same type (for example a second Box Collider).
NLS::Engine::Component* AddLiveComponentFromRecord(
    GameObject& owner,
    const ObjectRecord& record)
{
    const auto type = NLS::meta::Type::GetFromName(record.typeName);
    if (!type.IsValid() || !type.DerivesFrom(NLS_TYPEOF(NLS::Engine::Component)))
        return nullptr;
    return owner.AddComponent(type);
}

NLS::Engine::Component* EnsureLiveComponentFromRecordAtIndex(
    GameObject& owner,
    const ObjectRecord& record,
    const size_t index,
    const std::unordered_set<NLS::Engine::Component*>& consumedComponents)
{
    const auto type = NLS::meta::Type::GetFromName(record.typeName);
    if (!type.IsValid() || !type.DerivesFrom(NLS_TYPEOF(NLS::Engine::Component)))
        return nullptr;

    if (index < owner.GetComponents().size())
    {
        auto* existing = owner.GetComponents()[index].get();
        if (existing &&
            existing->GetType() == type &&
            consumedComponents.find(existing) == consumedComponents.end())
        {
            return existing;
        }
    }

    for (const auto& component : owner.GetComponents())
    {
        if (component &&
            component->GetType() == type &&
            consumedComponents.find(component.get()) == consumedComponents.end())
        {
            owner.MoveComponent(component.get(), index);
            return component.get();
        }
    }

    return owner.AddComponent(type);
}

void ApplyDeferredAssetReferenceHintsIfMissing(
    NLS::Engine::Component& component,
    const ObjectRecord& record)
{
    if (!record.typeName.empty() &&
        meta::MakeTypeKey(record.typeName.c_str()) == NLS_TYPEOF(NLS::Engine::MeshFilter).GetKey() &&
        component.GetType() == NLS_TYPEOF(NLS::Engine::MeshFilter))
    {
        auto& meshFilter = static_cast<NLS::Engine::MeshFilter&>(component);
        // SetMeshObjectIdentifier clears transient preview meshes; prefab graph tasks keep the canonical path.
        if (!meshFilter.GetModelPath().empty() || meshFilter.HasResolvedTransientMesh())
            return;

        const auto mesh = ReadPropertyValue(record, "mesh");
        if (mesh.has_value() &&
            mesh->GetKind() == PropertyValue::Kind::ObjectReference &&
            mesh->GetObjectReference().guid.IsValid())
        {
            meshFilter.SetMeshObjectIdentifier(mesh->GetObjectReference());
        }
        return;
    }

    if (!record.typeName.empty() &&
        meta::MakeTypeKey(record.typeName.c_str()) == NLS_TYPEOF(NLS::Engine::MeshRenderer).GetKey() &&
        component.GetType() == NLS_TYPEOF(NLS::Engine::MeshRenderer))
    {
        auto& meshRenderer = static_cast<NLS::Engine::MeshRenderer&>(component);
        const auto materials = ReadPropertyValue(record, "materials");
        if (!materials.has_value() || materials->GetKind() != PropertyValue::Kind::Array)
            return;

        const auto existingPaths = meshRenderer.GetMaterialPaths();
        NLS::Array<std::string> paths;
        paths.reserve(materials->GetArray().size());
        bool changed = false;
        size_t index = 0u;
        for (const auto& value : materials->GetArray())
        {
            std::string path;
            if (value.GetKind() == PropertyValue::Kind::ObjectReference &&
                value.GetObjectReference().guid.IsValid())
            {
                path = NLS::Engine::ResolveAssetReferencePath(value.GetObjectReference());
            }

            if (path.empty() && index < existingPaths.size())
                path = existingPaths[index];
            if (path.empty())
            {
                if (auto* material = meshRenderer.GetMaterialAtIndex(static_cast<uint32_t>(index));
                    material != nullptr)
                {
                    path = material->path;
                }
            }

            if (index >= existingPaths.size() || existingPaths[index] != path)
                changed = true;
            paths.push_back(std::move(path));
            ++index;
        }

        if (changed)
            meshRenderer.SetMaterialPathHints(paths);
    }
}

GameObject* FindLiveChildForSourceRecord(
    GameObject& owner,
    const ObjectRecord& childRecord,
    const std::unordered_set<GameObject*>& consumedChildren)
{
    const auto childName = ReadStringPropertyValue(childRecord, "name").value_or(childRecord.debugName);
    const auto childTag = ReadStringPropertyValue(childRecord, "tag").value_or(std::string {});
    for (auto* child : owner.GetChildren())
    {
        if (!child)
            continue;
        if (consumedChildren.find(child) != consumedChildren.end())
            continue;
        if (child->GetName() == childName && (childTag.empty() || child->GetTag() == childTag))
            return child;
    }
    return nullptr;
}

void CompleteLiveGameObjectSubtreeFromPrefab(
    const ObjectGraphDocument& graph,
    const ObjectRecord& sourceRecord,
    GameObject& liveObject,
    PrefabInstanceRecord& instance)
{
    const auto instanceSeed = instance.instanceRoot != nullptr
        ? std::to_string(instance.instanceRoot->GetInstanceID())
        : NLS::Guid::New().ToString();
    ApplyRecordToLiveGameObject(liveObject, sourceRecord);
    instance.sourceByInstanceObject.emplace(&liveObject, sourceRecord.id);
    instance.sourceToInstance.emplace(
        sourceRecord.id,
        MakePrefabInstanceObjectId(instanceSeed, sourceRecord.id));

    const auto sourceComponents = ReadOwnedArray(sourceRecord, "components");
    std::unordered_set<NLS::Engine::Component*> consumedComponents;
    for (size_t index = 0u; index < sourceComponents.size(); ++index)
    {
        const auto* componentRecord = FindObjectRecord(graph, sourceComponents[index]);
        if (!componentRecord)
            continue;

        auto* component = EnsureLiveComponentFromRecordAtIndex(
            liveObject,
            *componentRecord,
            index,
            consumedComponents);
        if (!component)
            continue;

        consumedComponents.insert(component);
        ApplyLiveComponentRecordFields(*component, *componentRecord);
        ApplyDeferredAssetReferenceHintsIfMissing(*component, *componentRecord);
        instance.sourceToInstance.emplace(
            componentRecord->id,
            MakePrefabInstanceObjectId(instanceSeed, componentRecord->id));
    }

    // A refresh must reconcile the live instance with the source graph before
    // local overrides are replayed. Leaving unconsumed components here turns a
    // structural override from a temporary undo overlay into permanent state.
    std::vector<NLS::Engine::Component*> extraComponents;
    for (const auto& component : liveObject.GetComponents())
    {
        auto* candidate = component.get();
        if (candidate != nullptr &&
            candidate != liveObject.GetTransform() &&
            consumedComponents.find(candidate) == consumedComponents.end())
        {
            extraComponents.push_back(candidate);
        }
    }
    for (auto* component : extraComponents)
        liveObject.RemoveComponent(component);

    std::unordered_set<GameObject*> consumedChildren;
    for (const auto& childId : ReadOwnedArray(sourceRecord, "children"))
    {
        const auto* childRecord = FindObjectRecord(graph, childId);
        if (!childRecord || !IsGameObjectRecord(*childRecord))
            continue;

        auto* child = FindLiveChildForSourceRecord(liveObject, *childRecord, consumedChildren);
        if (!child)
        {
            child = CreateLiveGameObjectFromRecord(*childRecord);
            if (!child)
                continue;
            child->SetParent(liveObject);
        }

        consumedChildren.insert(child);
        CompleteLiveGameObjectSubtreeFromPrefab(graph, *childRecord, *child, instance);
    }

    // Children are scene-owned, so detach unmatched local children instead of
    // deleting them. Their structural patch will reattach/recreate them when a
    // retained override is replayed below.
    std::vector<GameObject*> extraChildren;
    for (auto* child : liveObject.GetChildren())
    {
        if (child != nullptr && consumedChildren.find(child) == consumedChildren.end())
            extraChildren.push_back(child);
    }
    for (auto* child : extraChildren)
        child->DetachFromParent();
}

void RestoreLiveGameObjectSubtree(
    const ObjectGraphDocument& graph,
    const ObjectRecord& sourceRecord,
    GameObject& liveObject,
    PrefabInstanceRecord& instance)
{
    const auto instanceSeed = instance.instanceRoot != nullptr
        ? std::to_string(instance.instanceRoot->GetInstanceID())
        : NLS::Guid::New().ToString();
    ApplyRecordToLiveGameObject(liveObject, sourceRecord);
    instance.sourceByInstanceObject.emplace(&liveObject, sourceRecord.id);
    instance.sourceToInstance.emplace(
        sourceRecord.id,
        MakePrefabInstanceObjectId(instanceSeed, sourceRecord.id));

    for (const auto& componentId : ReadOwnedArray(sourceRecord, "components"))
    {
        const auto* componentRecord = FindObjectRecord(graph, componentId);
        if (!componentRecord)
            continue;

        auto* component = EnsureLiveComponentFromRecord(liveObject, *componentRecord);
        if (!component)
            continue;

        instance.sourceToInstance.emplace(
            componentRecord->id,
            MakePrefabInstanceObjectId(instanceSeed, componentRecord->id));
    }

    for (const auto& childId : ReadOwnedArray(sourceRecord, "children"))
    {
        const auto* childRecord = FindObjectRecord(graph, childId);
        if (!childRecord || !IsGameObjectRecord(*childRecord))
            continue;

        auto* child = CreateLiveGameObjectFromRecord(*childRecord);
        if (!child)
            continue;

        child->SetParent(liveObject);
        RestoreLiveGameObjectSubtree(graph, *childRecord, *child, instance);
    }
}

GameObject* FindLiveObjectForSource(
    const PrefabInstanceRecord& instance,
    const ObjectId& sourceObject)
{
    if (instance.SourceGraph().root == sourceObject)
        return instance.instanceRoot;

    for (const auto& mapping : instance.sourceByInstanceObject)
    {
        if (mapping.second == sourceObject)
            return const_cast<GameObject*>(mapping.first);
    }
    return nullptr;
}

NLS::Engine::Component* FindLiveComponentForSource(
    const PrefabInstanceRecord& instance,
    const ObjectId& sourceComponent)
{
    const auto& sourceGraph = instance.SourceGraph();
    const auto* sourceRecord = FindObjectRecord(sourceGraph, sourceComponent);
    if (!sourceRecord)
        return nullptr;

    for (const auto& mapping : instance.sourceByInstanceObject)
    {
        auto* owner = const_cast<GameObject*>(mapping.first);
        const auto* ownerRecord = FindObjectRecord(sourceGraph, mapping.second);
        if (!owner || !ownerRecord)
            continue;

        const auto sourceComponents = ReadOwnedArray(*ownerRecord, "components");
        const auto componentIt = std::find(sourceComponents.begin(), sourceComponents.end(), sourceComponent);
        if (componentIt == sourceComponents.end())
            continue;

        const auto componentIndex = static_cast<size_t>(std::distance(sourceComponents.begin(), componentIt));
        if (componentIndex >= owner->GetComponents().size())
            return nullptr;

        auto* component = owner->GetComponents()[componentIndex].get();
        if (component && ComponentTypeName(*component) == sourceRecord->typeName)
            return component;
        return nullptr;
    }

    return nullptr;
}

std::vector<NLS::Engine::Component*> FindAddedLiveComponents(
    const ObjectGraphDocument& sourceGraph,
    const ObjectRecord& sourceOwner,
    GameObject& liveOwner)
{
    std::unordered_map<std::string, size_t> remainingSourceComponentTypes;
    for (const auto& componentId : ReadOwnedArray(sourceOwner, "components"))
    {
        const auto* componentRecord = FindObjectRecord(sourceGraph, componentId);
        if (componentRecord)
            ++remainingSourceComponentTypes[componentRecord->typeName];
    }

    std::vector<NLS::Engine::Component*> addedComponents;
    for (const auto& component : liveOwner.GetComponents())
    {
        auto* liveComponent = component.get();
        if (!liveComponent)
            continue;

        const auto typeName = liveComponent->GetType().GetName();
        auto found = remainingSourceComponentTypes.find(typeName);
        if (found != remainingSourceComponentTypes.end() && found->second > 0u)
        {
            --found->second;
            continue;
        }

        addedComponents.push_back(liveComponent);
    }
    return addedComponents;
}

bool RevertLiveStructuralPatch(
    PrefabInstanceRecord& instance,
    const PatchOperation& patch)
{
    const auto& sourceGraph = instance.SourceGraph();
    if (!sourceGraph.root.IsValid())
        return true;

    switch (patch.type)
    {
    case PatchOperationType::InsertOwned:
    {
        auto* owner = FindLiveObjectForSource(instance, patch.target);
        if (!owner)
            return false;

        if (patch.property == "components")
        {
            const auto* sourceOwner = FindObjectRecord(sourceGraph, patch.target);
            if (!sourceOwner)
                return false;

            auto addedComponents = FindAddedLiveComponents(sourceGraph, *sourceOwner, *owner);
            for (auto* component : addedComponents)
                owner->RemoveComponent(component);
            return true;
        }

        if (patch.property == "children")
        {
            auto* child = FindLiveObjectForSource(instance, patch.object);
            if (!child)
                return true;

            child->DetachFromParent();
            instance.sourceByInstanceObject.erase(child);
            return true;
        }
        return true;
    }
    case PatchOperationType::RemoveOwned:
    {
        auto* owner = FindLiveObjectForSource(instance, patch.target);
        const auto* record = FindObjectRecord(sourceGraph, patch.object);
        if (!owner || !record)
            return false;

        if (patch.property == "components")
        {
            auto* restored = AddLiveComponentFromRecord(*owner, *record);
            if (!restored)
                return false;
            ApplyLiveComponentRecordFields(*restored, *record);
            ApplyDeferredAssetReferenceHintsIfMissing(*restored, *record);
            // Restore the component at its source order position; the removal patch has no index.
            const auto* sourceOwner = FindObjectRecord(sourceGraph, patch.target);
            if (sourceOwner != nullptr)
            {
                const auto sourceComponents = ReadOwnedArray(*sourceOwner, "components");
                const auto found = std::find(sourceComponents.begin(), sourceComponents.end(), patch.object);
                if (found != sourceComponents.end() && !owner->GetComponents().empty())
                {
                    const size_t destination = (std::min)(
                        static_cast<size_t>(found - sourceComponents.begin()),
                        owner->GetComponents().size() - 1u);
                    owner->MoveComponent(restored, destination);
                }
            }
            return true;
        }

        if (patch.property == "children" && IsGameObjectRecord(*record))
        {
            auto* restored = CreateLiveGameObjectFromRecord(*record);
            if (!restored)
                return false;

            restored->SetParent(*owner);
            RestoreLiveGameObjectSubtree(sourceGraph, *record, *restored, instance);
        }
        return true;
    }
    default:
        return true;
    }
}

bool ApplyLiveComponentProperty(
    NLS::Engine::Component& component,
    const std::string& property,
    const PropertyValue& value)
{
    const auto field = component.GetType().GetField(property);
    if (!field.IsValid() || field.IsReadOnly())
        return false;

    auto componentInstance = NLS::meta::Variant(&component, NLS::meta::variant_policy::WrapObject {});
    const auto fieldType = field.GetType();
    namespace References = NLS::Engine::Internal;
    if (fieldType.IsArray() && References::IsObjectRefTypeName(fieldType.GetArrayType()))
        return References::ApplyObjectRefArrayOrThrow(componentInstance, field, value) == References::ObjectRefApplyResult::Applied;
    if (References::IsObjectRefTypeName(fieldType))
        return References::ApplyObjectRefValueOrThrow(componentInstance, field, value) == References::ObjectRefApplyResult::Applied;

    auto converted = fieldType.DeserializeJson(NLS::Json(ConvertPropertyValueToJson(value)));
    return converted.IsValid() && field.SetValue(componentInstance, converted);
}

bool RevertLivePropertyToPrefabValue(
    const PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    const PatchOperation& patch)
{
    if (patch.type != PatchOperationType::ReplaceProperty)
        return true;

    const auto sourceId = patch.target;
    const auto& instanceSourceGraph = instance.SourceGraph();
    const auto& sourceGraph = instanceSourceGraph.root.IsValid()
        ? instanceSourceGraph
        : prefab.graph;
    const auto* sourceRecord = FindObjectRecord(sourceGraph, sourceId);
    if (!sourceRecord)
        return false;

    const auto baseValue = ReadPropertyValue(*sourceRecord, patch.property);
    if (!baseValue.has_value())
        return false;
    if (!IsGameObjectRecord(*sourceRecord))
    {
        auto* component = FindLiveComponentForSource(instance, sourceId);
        return component && ApplyLiveComponentProperty(*component, patch.property, *baseValue);
    }

    auto* liveObject = instance.instanceRoot;
    if (sourceId != sourceGraph.root)
    {
        liveObject = nullptr;
        for (const auto& mapping : instance.sourceByInstanceObject)
        {
            if (mapping.second == sourceId)
            {
                liveObject = const_cast<GameObject*>(mapping.first);
                break;
            }
        }
    }

    if (!liveObject)
        return false;

    if (patch.property == "name" && baseValue->GetKind() == PropertyValue::Kind::String)
    {
        liveObject->SetName(baseValue->GetString());
        return true;
    }
    if (patch.property == "tag" && baseValue->GetKind() == PropertyValue::Kind::String)
    {
        liveObject->SetTag(baseValue->GetString());
        return true;
    }
    if (patch.property == "active" && baseValue->GetKind() == PropertyValue::Kind::Bool)
    {
        liveObject->SetActive(baseValue->GetBool());
        return true;
    }
    if (patch.property == "layer" && baseValue->GetKind() == PropertyValue::Kind::Integer)
    {
        liveObject->SetLayer(static_cast<int>(baseValue->GetInteger()));
        return true;
    }

    return true;
}

bool RebuildExistingInstanceFromPrefab(
    const PrefabArtifact& prefab,
    GameObject& root,
    PrefabInstanceRecord& instance)
{
    const auto* rootRecord = FindObjectRecord(prefab.graph, prefab.graph.root);
    if (!rootRecord || !IsGameObjectRecord(*rootRecord))
        return false;

    CompleteLiveGameObjectSubtreeFromPrefab(prefab.graph, *rootRecord, root, instance);
    return true;
}

bool ApplyLiveComponentLocalPatch(PrefabInstanceRecord& instance, const PatchOperation& patch)
{
    auto* component = FindLiveComponentForSource(instance, patch.target);
    return component && ApplyLiveComponentProperty(*component, patch.property, patch.value);
}

bool ApplyLiveLocalPatch(PrefabInstanceRecord& instance, const PatchOperation& patch)
{
    if (patch.type != PatchOperationType::ReplaceProperty)
        return true;

    auto* liveObject = FindLiveObjectForSource(instance, patch.target);
    if (!liveObject)
        return ApplyLiveComponentLocalPatch(instance, patch);

    if (patch.property == "name" && patch.value.GetKind() == PropertyValue::Kind::String)
    {
        liveObject->SetName(patch.value.GetString());
        return true;
    }
    if (patch.property == "tag" && patch.value.GetKind() == PropertyValue::Kind::String)
    {
        liveObject->SetTag(patch.value.GetString());
        return true;
    }
    if (patch.property == "active" && patch.value.GetKind() == PropertyValue::Kind::Bool)
    {
        liveObject->SetActive(patch.value.GetBool());
        return true;
    }
    if (patch.property == "layer" && patch.value.GetKind() == PropertyValue::Kind::Integer)
    {
        liveObject->SetLayer(static_cast<int>(patch.value.GetInteger()));
        return true;
    }

    return true;
}

bool RefreshConnectedInstanceFromPrefab(
    PrefabInstanceRecord& instance,
    const PrefabArtifact& prefab)
{
    if (!instance.instanceRoot)
        return false;

    const auto localPatches = instance.localPatches;
    const auto previousSourceRoot = instance.SourceGraph().root;
    const auto previousRoot = instance.sourceToInstance.find(previousSourceRoot);
    const auto previousRootInstance = previousRoot != instance.sourceToInstance.end()
        ? std::optional<ObjectId>(previousRoot->second)
        : std::nullopt;
    instance.sourceGraph = prefab.graph;
    instance.sourceToInstance.clear();
    instance.sourceByInstanceObject.clear();
    // Refresh reconciles the live hierarchy but must not replace the root's
    // ObjectGraph identity while it is still the same prefab source root.
    // Undo records use this mapping to distinguish connected instances.
    if (previousRootInstance.has_value() && previousSourceRoot == instance.sourceGraph.root)
        instance.sourceToInstance.emplace(instance.sourceGraph.root, *previousRootInstance);
    instance.preservedAssetReferences = NLS::Engine::CollectPrefabAssetReferences(prefab.graph);
    instance.preservedResolvedAssets = prefab.resolvedAssets;
    instance.nestedInstances = BuildNestedInstanceRecords(
        prefab,
        instance.preservedAssetReferences,
        instance.sceneAssetId,
        instance.instanceRoot);

    if (!RebuildExistingInstanceFromPrefab(prefab, *instance.instanceRoot, instance))
        return false;

    instance.localPatches = localPatches;
    for (const auto& patch : instance.localPatches)
    {
        if (!ApplyLiveLocalPatch(instance, patch))
            return false;
    }

    return true;
}

void DiscoverComponentOverrides(
    const PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    const ObjectRecord& sourceOwner,
    GameObject& liveOwner,
    std::vector<PrefabOverrideRecord>& overrides)
{
    const auto sourceComponents = ReadOwnedArray(sourceOwner, "components");
    std::unordered_set<ObjectId> matchedSources;
    std::vector<ObjectId> liveSourceOrder;

    const auto& liveComponents = liveOwner.GetComponents();
    for (size_t index = 0; index < liveComponents.size(); ++index)
    {
        auto* component = liveComponents[index].get();
        if (!component)
            continue;

        const auto* sourceRecord = FindNextUnmatchedComponentRecordByType(
            prefab.graph,
            sourceComponents,
            ComponentTypeName(*component),
            matchedSources);
        if (sourceRecord && matchedSources.insert(sourceRecord->id).second)
        {
            liveSourceOrder.push_back(sourceRecord->id);
            DiscoverMatchedComponentPropertyOverrides(instance, *sourceRecord, *component, overrides);
            continue;
        }

        const auto objectId = MakeAddedObjectId(
            instance,
            "components",
            ComponentTypeName(*component),
            ComponentTypeName(*component),
            index);
        auto record = MakeOverrideRecord(
            instance,
            sourceOwner.id,
            "components",
            PatchOperation::InsertOwned(sourceOwner.id, "components", objectId, index));
        record.objectRecord = SerializeAddedComponent(*component, objectId);
        record.objectRecords.push_back(*record.objectRecord);
        overrides.push_back(std::move(record));
    }

    for (const auto& sourceComponent : sourceComponents)
    {
        if (matchedSources.find(sourceComponent) != matchedSources.end())
            continue;

        overrides.push_back(MakeOverrideRecord(
            instance,
            sourceOwner.id,
            "components",
            PatchOperation::RemoveOwned(sourceOwner.id, "components", sourceComponent)));
    }

    std::vector<ObjectId> matchedSourceOrder;
    for (const auto& sourceComponent : sourceComponents)
    {
        if (matchedSources.find(sourceComponent) != matchedSources.end())
            matchedSourceOrder.push_back(sourceComponent);
    }
    AddMovedOwnedOverrides(instance, sourceOwner.id, "components", matchedSourceOrder, liveSourceOrder, overrides);
}

void DiscoverChildOverrides(
    const PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    const ObjectRecord& sourceOwner,
    GameObject& liveOwner,
    std::vector<PrefabOverrideRecord>& overrides)
{
    const auto sourceChildren = ReadOwnedArray(sourceOwner, "children");
    std::unordered_set<ObjectId> matchedSources;
    std::vector<ObjectId> liveSourceOrder;

    const auto& liveChildren = liveOwner.GetChildren();
    for (size_t index = 0; index < liveChildren.size(); ++index)
    {
        auto* child = liveChildren[index];
        if (!child)
            continue;

        const auto sourceChild = FindSourceObjectForInstance(instance, child);
        if (sourceChild.IsValid() && matchedSources.insert(sourceChild).second)
        {
            liveSourceOrder.push_back(sourceChild);
            continue;
        }

        const auto matched = std::find_if(sourceChildren.begin(), sourceChildren.end(), [&](const ObjectId& candidate)
        {
            const auto* sourceRecord = FindObjectRecord(prefab.graph, candidate);
            return sourceRecord &&
                   matchedSources.find(candidate) == matchedSources.end() &&
                   ReadStringProperty(sourceRecord, "name").value_or(sourceRecord->debugName) == child->GetName();
        });

        if (matched != sourceChildren.end())
        {
            matchedSources.insert(*matched);
            liveSourceOrder.push_back(*matched);
            continue;
        }

        const auto objectId = MakeAddedObjectId(
            instance,
            "children",
            GameObjectTypeName(),
            child->GetName(),
            index);
        auto record = MakeOverrideRecord(
            instance,
            sourceOwner.id,
            "children",
            PatchOperation::InsertOwned(sourceOwner.id, "children", objectId, index));
        record.liveAddedObject = child;
        record.objectRecords = SerializeAddedGameObjectSubtree(*child, objectId);
        if (!SetSerializedRootParent(record.objectRecords, objectId, sourceOwner.id, prefab.graph))
            continue;
        for (const auto& objectRecord : record.objectRecords)
        {
            if (objectRecord.id == objectId)
            {
                record.objectRecord = objectRecord;
                break;
            }
        }
        overrides.push_back(std::move(record));
    }

    for (const auto& sourceChild : sourceChildren)
    {
        if (matchedSources.find(sourceChild) != matchedSources.end())
            continue;

        overrides.push_back(MakeOverrideRecord(
            instance,
            sourceOwner.id,
            "children",
            PatchOperation::RemoveOwned(sourceOwner.id, "children", sourceChild)));
        auto removeObject = MakeOverrideRecord(
            instance,
            sourceChild,
            "",
            PatchOperation {});
        removeObject.patch.type = PatchOperationType::RemoveObject;
        removeObject.patch.target = sourceChild;
        overrides.push_back(std::move(removeObject));
    }

    std::vector<ObjectId> matchedSourceOrder;
    for (const auto& sourceChild : sourceChildren)
    {
        if (matchedSources.find(sourceChild) != matchedSources.end())
            matchedSourceOrder.push_back(sourceChild);
    }
    AddMovedOwnedOverrides(instance, sourceOwner.id, "children", matchedSourceOrder, liveSourceOrder, overrides);
}

GameObject* FindMappedLiveChild(
    const PrefabInstanceRecord& instance,
    GameObject& liveOwner,
    const ObjectId& sourceChild)
{
    for (auto* child : liveOwner.GetChildren())
    {
        if (!child)
            continue;

        if (FindSourceObjectForInstance(instance, child) == sourceChild)
            return child;
    }
    return nullptr;
}

void DiscoverOverridesRecursive(
    const PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    const ObjectRecord& sourceOwner,
    GameObject& liveOwner,
    std::vector<PrefabOverrideRecord>& overrides)
{
    const auto baseName = ReadStringProperty(&sourceOwner, "name");
    if (baseName.has_value() && *baseName != liveOwner.GetName())
    {
        overrides.push_back(MakeOverrideRecord(
            instance,
            sourceOwner.id,
            "name",
            PatchOperation::ReplaceProperty(
                sourceOwner.id,
                "name",
                PropertyValue::String(liveOwner.GetName()))));
    }

    const auto baseTag = ReadStringProperty(&sourceOwner, "tag");
    if (baseTag && *baseTag != liveOwner.GetTag())
        overrides.push_back(MakeOverrideRecord(instance, sourceOwner.id, "tag",
            PatchOperation::ReplaceProperty(sourceOwner.id, "tag", PropertyValue::String(liveOwner.GetTag()))));
    const auto baseActive = ReadPropertyValue(sourceOwner, "active");
    if (baseActive && baseActive->GetKind() == PropertyValue::Kind::Bool && baseActive->GetBool() != liveOwner.IsSelfActive())
        overrides.push_back(MakeOverrideRecord(instance, sourceOwner.id, "active",
            PatchOperation::ReplaceProperty(sourceOwner.id, "active", PropertyValue::Bool(liveOwner.IsSelfActive()))));
    const auto baseLayer = ReadPropertyValue(sourceOwner, "layer");
    if (baseLayer && baseLayer->GetKind() == PropertyValue::Kind::Integer && baseLayer->GetInteger() != liveOwner.GetLayer())
        overrides.push_back(MakeOverrideRecord(instance, sourceOwner.id, "layer",
            PatchOperation::ReplaceProperty(sourceOwner.id, "layer", PropertyValue::Integer(liveOwner.GetLayer()))));

    DiscoverComponentOverrides(prefab, instance, sourceOwner, liveOwner, overrides);
    DiscoverChildOverrides(prefab, instance, sourceOwner, liveOwner, overrides);

    for (const auto& sourceChild : ReadOwnedArray(sourceOwner, "children"))
    {
        const auto* childRecord = FindObjectRecord(prefab.graph, sourceChild);
        if (!childRecord || !IsGameObjectRecord(*childRecord))
            continue;

        auto* liveChild = FindMappedLiveChild(instance, liveOwner, sourceChild);
        if (!liveChild)
            continue;

        DiscoverOverridesRecursive(prefab, instance, *childRecord, *liveChild, overrides);
    }
}

bool ContainsObjectRecord(const ObjectGraphDocument& graph, const ObjectId& id)
{
    return FindObjectRecord(graph, id) != nullptr;
}

void UpsertObjectRecord(ObjectGraphDocument& graph, const ObjectRecord& record)
{
    if (auto* existing = FindMutableObjectRecord(graph, record.id))
    {
        *existing = record;
        return;
    }
    graph.objects.push_back(record);
}

bool ApplyReplaceProperty(ObjectGraphDocument& graph, const PatchOperation& patch)
{
    auto* target = FindMutableObjectRecord(graph, patch.target);
    if (!target)
        return false;

    if (auto* property = FindMutableProperty(*target, patch.property))
        property->value = patch.value;
    else
        target->properties.push_back({patch.property, patch.value});
    return true;
}

bool ApplyOwnedArrayPatch(ObjectGraphDocument& graph, const PatchOperation& patch)
{
    auto* target = FindMutableObjectRecord(graph, patch.target);
    if (!target)
        return false;

    auto* property = FindMutableProperty(*target, patch.property);
    if (!property || property->value.GetKind() != PropertyValue::Kind::Array)
        return false;

    auto values = property->value.GetArray();
    const auto isTargetObject = [&patch](const PropertyValue& value)
    {
        return value.GetKind() == PropertyValue::Kind::OwnedReference && value.GetObjectId() == patch.object;
    };

    switch (patch.type)
    {
    case PatchOperationType::InsertOwned:
    {
        if (!ContainsObjectRecord(graph, patch.object))
            return false;

        values.erase(std::remove_if(values.begin(), values.end(), isTargetObject), values.end());
        const auto index = patch.hasIndex && patch.index < values.size()
            ? patch.index
            : values.size();
        values.insert(values.begin() + static_cast<std::ptrdiff_t>(index), PropertyValue::OwnedReference(patch.object));
        break;
    }
    case PatchOperationType::RemoveOwned:
        values.erase(std::remove_if(values.begin(), values.end(), isTargetObject), values.end());
        break;
    case PatchOperationType::MoveOwned:
    {
        auto found = std::find_if(values.begin(), values.end(), isTargetObject);
        if (found == values.end())
            return false;

        auto moved = *found;
        values.erase(found);
        const auto index = patch.hasIndex && patch.index < values.size()
            ? patch.index
            : values.size();
        values.insert(values.begin() + static_cast<std::ptrdiff_t>(index), std::move(moved));
        break;
    }
    default:
        return false;
    }

    property->value = PropertyValue::Array(std::move(values));
    return true;
}

bool ApplyRemoveObject(ObjectGraphDocument& graph, const PatchOperation& patch)
{
    auto* record = FindMutableObjectRecord(graph, patch.target);
    if (!record)
        return false;

    const auto ownedChildren = [&record]()
    {
        std::vector<ObjectId> children;
        for (const auto& property : record->properties)
        {
            if (property.value.GetKind() != PropertyValue::Kind::Array)
                continue;

            for (const auto& value : property.value.GetArray())
            {
                if (value.GetKind() == PropertyValue::Kind::OwnedReference)
                    children.push_back(value.GetObjectId());
            }
        }
        return children;
    }();

    record->state = NLS::Engine::ObjectRecordState::Removed;
    for (const auto& child : ownedChildren)
    {
        PatchOperation childPatch;
        childPatch.target = child;
        ApplyRemoveObject(graph, childPatch);
    }
    return true;
}

bool ApplyPatchOperation(ObjectGraphDocument& graph, const PatchOperation& patch)
{
    switch (patch.type)
    {
    case PatchOperationType::ReplaceProperty:
        return ApplyReplaceProperty(graph, patch);
    case PatchOperationType::InsertOwned:
    case PatchOperationType::RemoveOwned:
    case PatchOperationType::MoveOwned:
        return ApplyOwnedArrayPatch(graph, patch);
    case PatchOperationType::RemoveObject:
        return ApplyRemoveObject(graph, patch);
    default:
        return false;
    }
}

bool ApplyOverrideToArtifact(PrefabArtifact& artifact, const PrefabOverrideRecord& overrideRecord)
{
    for (const auto& objectRecord : overrideRecord.objectRecords)
        UpsertObjectRecord(artifact.graph, objectRecord);
    if (overrideRecord.objectRecord.has_value())
        UpsertObjectRecord(artifact.graph, *overrideRecord.objectRecord);

    if (!ApplyPatchOperation(artifact.graph, overrideRecord.patch))
        return false;

    artifact.graph.overrides.push_back(overrideRecord.patch);
    artifact.graph.overrides = NLS::Engine::NormalizePrefabOverridePatches(artifact.graph.overrides);
    return true;
}

bool IsSamePropertyValue(const PropertyValue& lhs, const PropertyValue& rhs)
{
    if (lhs.GetKind() != rhs.GetKind())
        return false;

    switch (lhs.GetKind())
    {
    case PropertyValue::Kind::Null:
        return true;
    case PropertyValue::Kind::Bool:
        return lhs.GetBool() == rhs.GetBool();
    case PropertyValue::Kind::Integer:
        return lhs.GetInteger() == rhs.GetInteger();
    case PropertyValue::Kind::Number:
        return lhs.GetNumber() == rhs.GetNumber();
    case PropertyValue::Kind::String:
        return lhs.GetString() == rhs.GetString();
    case PropertyValue::Kind::Guid:
        return lhs.GetGuid() == rhs.GetGuid();
    case PropertyValue::Kind::OwnedReference:
        return lhs.GetObjectId() == rhs.GetObjectId();
    case PropertyValue::Kind::ObjectReference:
        return lhs.GetObjectReference().guid == rhs.GetObjectReference().guid &&
            lhs.GetObjectReference().localIdentifierInFile == rhs.GetObjectReference().localIdentifierInFile &&
            lhs.GetObjectReference().fileType == rhs.GetObjectReference().fileType &&
            lhs.GetObjectReference().filePath == rhs.GetObjectReference().filePath;
    default:
        return false;
    }
}

bool IsSamePatch(const PatchOperation& lhs, const PatchOperation& rhs)
{
    if (lhs.type != rhs.type ||
        lhs.target != rhs.target ||
        lhs.property != rhs.property ||
        lhs.object != rhs.object ||
        lhs.hasIndex != rhs.hasIndex ||
        (lhs.hasIndex && lhs.index != rhs.index))
    {
        return false;
    }

    if (lhs.type == PatchOperationType::ReplaceProperty)
        return IsSamePropertyValue(lhs.value, rhs.value);

    return true;
}

bool IsSamePatchIdentity(const PatchOperation& lhs, const PatchOperation& rhs)
{
    return lhs.type == rhs.type &&
           lhs.target == rhs.target &&
           lhs.property == rhs.property &&
           lhs.object == rhs.object &&
           lhs.hasIndex == rhs.hasIndex &&
           (!lhs.hasIndex || lhs.index == rhs.index);
}

struct PatchIdentityHash
{
    size_t operator()(const PatchOperation& patch) const noexcept
    {
        size_t hash = static_cast<size_t>(patch.type);
        const auto combine = [&hash](const size_t value)
        {
            hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u);
        };
        combine(std::hash<NLS::Guid> {}(patch.target.GetGuid()));
        combine(std::hash<NLS::Guid> {}(patch.object.GetGuid()));
        combine(std::hash<std::string> {}(patch.property));
        combine(patch.hasIndex ? 1u : 0u);
        combine(patch.hasIndex ? patch.index : 0u);
        return hash;
    }
};

struct PatchIdentityEqual
{
    bool operator()(const PatchOperation& lhs, const PatchOperation& rhs) const
    {
        return IsSamePatchIdentity(lhs, rhs);
    }
};

bool CanSurfaceStoredLocalPatch(const PatchOperation& patch)
{
    return patch.type == PatchOperationType::ReplaceProperty;
}

void AddLocalPatchOverrides(
    const PrefabInstanceRecord& instance,
    std::vector<PrefabOverrideRecord>& overrides)
{
    // Identity-indexed de-duplication. Large model prefabs carry thousands of
    // stored patches, and the previous linear scan made this quadratic.
    std::unordered_set<PatchOperation, PatchIdentityHash, PatchIdentityEqual> identities;
    identities.reserve(overrides.size() + instance.localPatches.size());
    for (const auto& overrideRecord : overrides)
        identities.insert(overrideRecord.patch);

    for (const auto& patch : instance.localPatches)
    {
        if (!CanSurfaceStoredLocalPatch(patch))
            continue;

        if (!identities.insert(patch).second)
            continue;

        overrides.push_back(MakeOverrideRecord(
            instance,
            patch.target,
            patch.property,
            patch));
    }
}

void AddValidationDiagnostics(
    PrefabEditorOperationResult& result,
    const NLS::Engine::SerializationDiagnosticList& diagnostics)
{
    for (const auto& diagnostic : diagnostics.GetItems())
        result.diagnostics.push_back({"prefab-apply-validation-failed", diagnostic.GetMessage()});
}

bool IsNestedPrefabReference(
    const PrefabArtifact& artifact,
    const NLS::Engine::ObjectIdentifier& reference)
{
    if (!reference.guid.IsValid())
        return false;

    const NLS::Core::AssetId assetId(reference.guid);
    const auto referencePath = std::filesystem::path(reference.filePath).lexically_normal();
    return std::any_of(
        artifact.resolvedAssets.begin(),
        artifact.resolvedAssets.end(),
        [&](const auto& resolved)
        {
            if (resolved.expectedType != "Prefab" ||
                resolved.assetId != assetId)
            {
                return false;
            }

            if (reference.filePath.empty())
                return true;

            const auto resolvedPath = std::filesystem::path(resolved.artifactPath).lexically_normal();
            return resolved.subAssetKey == reference.filePath ||
                resolved.artifactPath == reference.filePath ||
                (!resolved.artifactPath.empty() && resolvedPath == referencePath);
        });
}

std::vector<PrefabInstanceRecord> BuildNestedInstanceRecords(
    const PrefabArtifact& artifact,
    const std::vector<NLS::Engine::ObjectIdentifier>& references,
    NLS::Core::AssetId sceneAssetId,
    GameObject* parentRoot = nullptr)
{
    std::vector<PrefabInstanceRecord> nested;
    for (const auto& reference : references)
    {
        if (!IsNestedPrefabReference(artifact, reference))
            continue;

        PrefabInstanceRecord record;
        record.prefabAssetId = NLS::Core::AssetId(reference.guid);
        record.sceneAssetId = sceneAssetId;
        record.prefabSubAssetKey = reference.filePath;
        if (parentRoot)
        {
            auto* root = new GameObject(reference.filePath.empty() ? "Nested Prefab" : reference.filePath, "Prefab");
            root->SetParent(*parentRoot);
            record.instanceRoot = root;
        }
        nested.push_back(std::move(record));
    }
    return nested;
}

bool HasResolvedAssetReference(
    const PrefabArtifact& artifact,
    const NLS::Engine::ObjectIdentifier& reference)
{
    const NLS::Core::AssetId assetId(reference.guid);
    const auto referencePath = std::filesystem::path(reference.filePath).lexically_normal();
    for (const auto& resolved : artifact.resolvedAssets)
    {
        const auto resolvedPath = std::filesystem::path(resolved.artifactPath).lexically_normal();
        if (resolved.assetId == assetId &&
            (reference.filePath.empty() ||
                resolved.subAssetKey == reference.filePath ||
                resolved.artifactPath == reference.filePath ||
                (!resolved.artifactPath.empty() && resolvedPath == referencePath)))
        {
            return true;
        }
    }
    return false;
}

void AddUnresolvedAssetReferenceDiagnostics(
    PrefabEditorOperationResult& result,
    const PrefabArtifact& artifact,
    const PropertyValue& value)
{
    switch (value.GetKind())
    {
    case PropertyValue::Kind::ObjectReference:
    {
        const auto& reference = value.GetObjectReference();
        if (reference.guid.IsValid() && !HasResolvedAssetReference(artifact, reference))
        {
            AddDiagnostic(
                result,
                "prefab-unresolved-asset-reference",
                "Prefab artifact contains an unresolved asset reference.");
        }
        break;
    }
    case PropertyValue::Kind::Array:
        for (const auto& item : value.GetArray())
            AddUnresolvedAssetReferenceDiagnostics(result, artifact, item);
        break;
    case PropertyValue::Kind::Object:
        for (const auto& property : value.GetObject())
            AddUnresolvedAssetReferenceDiagnostics(result, artifact, property.second);
        break;
    default:
        break;
    }
}

void AddArtifactDiagnostics(
    PrefabEditorOperationResult& result,
    const PrefabArtifact& artifact)
{
    for (const auto& object : artifact.graph.objects)
    {
        if (!NLS::meta::Type::GetFromName(object.typeName).IsValid())
        {
            AddDiagnostic(
                result,
                "prefab-unknown-editor-record",
                "Prefab artifact contains an unknown editor-safe object record type: " + object.typeName);
        }

        for (const auto& property : object.properties)
            AddUnresolvedAssetReferenceDiagnostics(result, artifact, property.value);
    }
}

std::string MakePrefabSourceStateKey(
    const NLS::Core::AssetId& assetId,
    const std::string& prefabSubAssetKey)
{
    if (!assetId.IsValid())
        return {};

    return assetId.GetGuid().ToString() + "|" + prefabSubAssetKey;
}
}

PrefabInstanceRecord& PrefabInstanceRegistry::Register(PrefabInstanceRecord instance)
{
    if (instance.instanceRoot)
    {
        for (auto& existing : m_instances)
        {
            if (existing.instanceRoot == instance.instanceRoot)
            {
                m_failedResourceInstanceRoots.erase(existing.instanceRoot);
                m_pendingResourceInstanceRoots.erase(existing.instanceRoot);
                existing = std::move(instance);
                BumpRevision();
                return existing;
            }
        }
    }

    m_instances.push_back(std::move(instance));
    BumpRevision();
    return m_instances.back();
}

void PrefabInstanceRegistry::BumpRevision()
{
    ++m_revision;
    if (m_revision == 0u)
        m_revision = 1u;
}

void PrefabInstanceRegistry::Clear()
{
    m_instances.clear();
    m_missingPrefabSources.clear();
    m_pendingResourcePrefabSources.clear();
    m_failedResourceInstanceRoots.clear();
    m_pendingResourceInstanceRoots.clear();
    BumpRevision();
}

PrefabInstanceRecord* PrefabInstanceRegistry::FindRootInstance(const GameObject& object)
{
    return const_cast<PrefabInstanceRecord*>(
        static_cast<const PrefabInstanceRegistry&>(*this).FindRootInstance(object));
}

const PrefabInstanceRecord* PrefabInstanceRegistry::FindRootInstance(const GameObject& object) const
{
    for (const auto& instance : m_instances)
    {
        if (instance.instanceRoot == &object)
            return &instance;
    }

    return nullptr;
}

bool PrefabInstanceRegistry::RemoveRootInstance(const GameObject& object)
{
    for (auto it = m_instances.begin(); it != m_instances.end(); ++it)
    {
        if (it->instanceRoot == &object)
        {
            m_failedResourceInstanceRoots.erase(it->instanceRoot);
            m_pendingResourceInstanceRoots.erase(it->instanceRoot);
            m_instances.erase(it);
            BumpRevision();
            return true;
        }
    }

    return false;
}

bool PrefabInstanceRegistry::RemoveObjectMapping(const GameObject& object)
{
    bool removed = false;
    for (auto& instance : m_instances)
    {
        const auto erased = instance.sourceByInstanceObject.erase(&object);
        removed = removed || erased > 0u;
    }

    if (removed)
        BumpRevision();
    return removed;
}

void PrefabInstanceRegistry::MarkAssetMissing(
    NLS::Core::AssetId assetId,
    const bool missing)
{
    if (!assetId.IsValid())
        return;

    bool markedKnownInstance = false;
    for (const auto& instance : m_instances)
    {
        if (instance.prefabAssetId != assetId)
            continue;

        MarkAssetMissing(assetId, instance.prefabSubAssetKey, missing);
        markedKnownInstance = true;
    }

    if (markedKnownInstance)
        return;

    MarkAssetMissing(assetId, std::string {}, missing);
}

void PrefabInstanceRegistry::MarkAssetMissing(
    NLS::Core::AssetId assetId,
    const std::string& prefabSubAssetKey,
    const bool missing)
{
    const auto key = MakePrefabSourceStateKey(assetId, prefabSubAssetKey);
    if (key.empty())
        return;

    if (missing)
        m_missingPrefabSources.insert(key);
    else
        m_missingPrefabSources.erase(key);
}

bool PrefabInstanceRegistry::IsAssetMissing(
    NLS::Core::AssetId assetId,
    const std::string& prefabSubAssetKey) const
{
    const auto key = MakePrefabSourceStateKey(assetId, prefabSubAssetKey);
    return !key.empty() && m_missingPrefabSources.find(key) != m_missingPrefabSources.end();
}

void PrefabInstanceRegistry::MarkAssetPendingResources(
    NLS::Core::AssetId assetId,
    const bool pending)
{
    if (!assetId.IsValid())
        return;

    bool markedKnownInstance = false;
    for (const auto& instance : m_instances)
    {
        if (instance.prefabAssetId != assetId)
            continue;

        MarkAssetPendingResources(assetId, instance.prefabSubAssetKey, pending);
        markedKnownInstance = true;
    }

    if (markedKnownInstance)
        return;

    MarkAssetPendingResources(assetId, std::string {}, pending);
}

void PrefabInstanceRegistry::MarkAssetPendingResources(
    NLS::Core::AssetId assetId,
    const std::string& prefabSubAssetKey,
    const bool pending)
{
    const auto key = MakePrefabSourceStateKey(assetId, prefabSubAssetKey);
    if (key.empty())
        return;

    if (pending)
        m_pendingResourcePrefabSources.insert(key);
    else
        m_pendingResourcePrefabSources.erase(key);
}

void PrefabInstanceRegistry::MarkInstanceResourceFailure(
    const GameObject& instanceRoot,
    const bool failed)
{
    const auto* instance = FindRootInstance(instanceRoot);
    if (!instance || instance->instanceRoot == nullptr)
        return;

    if (failed)
        m_failedResourceInstanceRoots.insert(instance->instanceRoot);
    else
        m_failedResourceInstanceRoots.erase(instance->instanceRoot);
}

void PrefabInstanceRegistry::MarkInstancePendingResources(
    const GameObject& instanceRoot,
    const bool pending)
{
    const auto* instance = FindRootInstance(instanceRoot);
    if (!instance || instance->instanceRoot == nullptr)
        return;

    if (pending)
        m_pendingResourceInstanceRoots.insert(instance->instanceRoot);
    else
        m_pendingResourceInstanceRoots.erase(instance->instanceRoot);
}

void PrefabInstanceRegistry::ClearInstancePendingResourcesForPrefab(
    NLS::Core::AssetId assetId)
{
    if (!assetId.IsValid())
        return;

    for (const auto& instance : m_instances)
    {
        if (instance.prefabAssetId == assetId && instance.instanceRoot != nullptr)
            m_pendingResourceInstanceRoots.erase(instance.instanceRoot);
    }
}

PrefabInstanceRecord* PrefabInstanceRegistry::FindInstance(const GameObject& object)
{
    return const_cast<PrefabInstanceRecord*>(
        static_cast<const PrefabInstanceRegistry&>(*this).FindInstance(object));
}

const PrefabInstanceRecord* PrefabInstanceRegistry::FindInstance(const GameObject& object) const
{
    for (const auto& instance : m_instances)
    {
        if (instance.instanceRoot == &object)
            return &instance;

        if (instance.sourceByInstanceObject.find(&object) != instance.sourceByInstanceObject.end())
            return &instance;
    }

    return nullptr;
}

std::vector<PrefabInstanceRecord*> PrefabInstanceRegistry::FindInstancesForPrefab(
    NLS::Core::AssetId prefabAssetId,
    const std::string& prefabSubAssetKey)
{
    std::vector<PrefabInstanceRecord*> result;
    for (auto& instance : m_instances)
    {
        if (instance.prefabAssetId == prefabAssetId &&
            (prefabSubAssetKey.empty() || instance.prefabSubAssetKey == prefabSubAssetKey))
        {
            result.push_back(&instance);
        }
    }

    return result;
}

PrefabHierarchyPresentation PrefabInstanceRegistry::GetPresentation(const GameObject& object) const
{
    PrefabHierarchyPresentation presentation;
    const auto* instance = FindInstance(object);
    if (!instance)
        return presentation;

    presentation.assetId = instance->prefabAssetId;
    presentation.subAssetKey = instance->prefabSubAssetKey;
    presentation.generatedReadOnly = instance->generatedReadOnly;
    const auto prefabSourceStateKey =
        MakePrefabSourceStateKey(instance->prefabAssetId, instance->prefabSubAssetKey);
    presentation.missingAsset =
        m_missingPrefabSources.find(prefabSourceStateKey) != m_missingPrefabSources.end();
    presentation.pendingResources =
        m_pendingResourcePrefabSources.find(prefabSourceStateKey) != m_pendingResourcePrefabSources.end() ||
        (instance->instanceRoot != nullptr &&
            (m_pendingResourceInstanceRoots.find(instance->instanceRoot) != m_pendingResourceInstanceRoots.end() ||
                m_failedResourceInstanceRoots.find(instance->instanceRoot) != m_failedResourceInstanceRoots.end()));
    presentation.unpacked = instance->unpacked;
    presentation.hasOverrides = !instance->localPatches.empty();
    presentation.state = instance->instanceRoot == &object
        ? PrefabHierarchyState::Root
        : PrefabHierarchyState::Child;

    if (presentation.unpacked)
        presentation.color = PrefabHierarchyColorToken::Unpacked;
    else if (presentation.missingAsset)
        presentation.color = PrefabHierarchyColorToken::Missing;
    else
    {
        presentation.color = presentation.state == PrefabHierarchyState::Root
            ? PrefabHierarchyColorToken::ConnectedRoot
            : PrefabHierarchyColorToken::ConnectedChild;
    }

    return presentation;
}

const NLS::Engine::ObjectGraphDocument& PrefabInstanceRecord::SourceGraph() const
{
    if (sharedSourcePrefab && sharedSourcePrefab->graph.root.IsValid())
        return sharedSourcePrefab->graph;
    return sourceGraph;
}

const NLS::Engine::PrefabArtifact* PrefabInstanceRecord::SharedSourcePrefab() const
{
    return sharedSourcePrefab.get();
}

void PrefabInstanceRecord::UseSharedSourcePrefab(
    std::shared_ptr<const NLS::Engine::PrefabArtifact> prefab)
{
    sharedSourcePrefab = std::move(prefab);
    if (sharedSourcePrefab)
    {
        prefabAssetId = sharedSourcePrefab->assetId;
        generatedReadOnly = sharedSourcePrefab->generatedModelPrefab;
        sourceGraph = {};
    }
}

PrefabEditorOperationResult PrefabEditorWorkflow::CreatePrefabFromSelection(
    const CreatePrefabFromSelectionRequest& request) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    if (!request.selectedRoot)
    {
        AddDiagnostic(result, "prefab-missing-selection-root", "Prefab creation requires one selected root GameObject.");
        return result;
    }

    if (HasMultipleSelectedRoots(request))
    {
        AddDiagnostic(
            result,
            "prefab-multi-root-selection",
            "Prefab creation currently requires exactly one root selection.");
        return result;
    }

    if (!request.destinationAssetId.IsValid())
    {
        AddDiagnostic(result, "prefab-invalid-destination-asset", "Prefab creation requires a valid destination asset id.");
        return result;
    }

    const auto prefab = NLS::Engine::ObjectGraphSerializer::SerializePrefab(*request.selectedRoot);
    result.prefabSourceText = NLS::Engine::ObjectGraphWriter::Write(prefab.graph);
    auto resolvedAssets = NLS::Engine::BuildPrefabResolvedAssetsFromReferences(prefab.graph);

    const auto importResult = NLS::Engine::ImportPrefabArtifact(
        result.prefabSourceText,
        request.destinationAssetId,
        std::move(resolvedAssets));
    if (importResult.diagnostics.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddSerializationDiagnostics(result, importResult.diagnostics);
        return result;
    }

    result.artifact = importResult.artifact;
    result.createdPrefabAssetId = request.destinationAssetId;
    result.createdPrefabPath = request.destinationPath;
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::InstantiatePrefab(
    const InstantiatePrefabRequest& request,
    NLS::Engine::Scene& scene) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    const auto* prefab = request.constPrefab != nullptr
        ? request.constPrefab
        : request.prefab;
    if (!prefab)
    {
        AddDiagnostic(result, "prefab-missing-artifact", "Prefab instantiation requires a prefab artifact.");
        return result;
    }

    if (!request.prefabAssetId.IsValid())
    {
        AddDiagnostic(result, "prefab-invalid-asset-id", "Prefab instantiation requires a valid prefab asset id.");
        return result;
    }

    NLS::Engine::LoadPolicy loadPolicy;
    loadPolicy.deferAssetReferenceResolution = request.deferAssetReferenceResolution;
    loadPolicy.synchronousAssetReferencePrewarm = request.synchronousAssetReferencePrewarm;
    loadPolicy.skipDeferredAssetReferenceCacheLookup = request.skipDeferredAssetReferenceCacheLookup;
    auto instantiateResult = NLS::Engine::InstantiatePrefabArtifact(*prefab, scene, loadPolicy);
    if (instantiateResult.diagnostics.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddSerializationDiagnostics(result, instantiateResult.diagnostics);
        return result;
    }

    PrefabInstanceRecord instance;
    instance.prefabAssetId = request.prefabAssetId;
    instance.sceneAssetId = request.sceneAssetId;
    instance.prefabSubAssetKey = request.prefabSubAssetKey;
    instance.generatedReadOnly = prefab->generatedModelPrefab;
    instance.instanceRoot = instantiateResult.root;
    instance.sourceGraph = prefab->graph;
    instance.sourceToInstance = std::move(instantiateResult.sourceToInstance);
    instance.sourceByInstanceObject.clear();
    for (const auto& mapping : instantiateResult.sourceByInstanceObject)
        instance.sourceByInstanceObject.emplace(mapping.first, mapping.second);
    instance.preservedAssetReferences = NLS::Engine::CollectPrefabAssetReferences(prefab->graph);
    instance.preservedResolvedAssets = prefab->resolvedAssets;
    instance.nestedInstances = BuildNestedInstanceRecords(
        *prefab,
        instance.preservedAssetReferences,
        request.sceneAssetId,
        instance.instanceRoot);
    if (instance.instanceRoot)
    {
        if (const auto* rootRecord = FindObjectRecord(prefab->graph, prefab->graph.root))
            MapInstanceHierarchy(*prefab, *rootRecord, *instance.instanceRoot, instance);
    }

    PublishResidentPreviewForLiveInstance(
        request,
        *prefab,
        instance.sourceByInstanceObject);

    result.instance = std::move(instance);
    if (request.sceneAssetId.IsValid())
    {
        AddDependencyChange(
            result,
            NLS::Core::AssetDependencyChangeKind::Add,
            request.sceneAssetId,
            NLS::Core::MakePrefabOverrideTargetDependency(
                request.prefabAssetId,
                request.prefabSubAssetKey));
    }
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::ConnectExistingPrefabInstance(
    const InstantiatePrefabRequest& request,
    GameObject& root) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    const auto* prefab = request.constPrefab != nullptr
        ? request.constPrefab
        : request.prefab;
    if (!prefab)
    {
        AddDiagnostic(result, "prefab-missing-artifact", "Connecting a prefab instance requires a prefab artifact.");
        return result;
    }

    if (!request.prefabAssetId.IsValid())
    {
        AddDiagnostic(result, "prefab-invalid-asset-id", "Connecting a prefab instance requires a valid prefab asset id.");
        return result;
    }

    const auto validation = prefab->Validate();
    if (validation.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddSerializationDiagnostics(result, validation);
        return result;
    }

    PrefabInstanceRecord instance;
    instance.prefabAssetId = request.prefabAssetId;
    instance.sceneAssetId = request.sceneAssetId;
    instance.prefabSubAssetKey = request.prefabSubAssetKey;
    instance.generatedReadOnly = prefab->generatedModelPrefab;
    instance.instanceRoot = &root;
    instance.sourceGraph = prefab->graph;
    instance.preservedAssetReferences = NLS::Engine::CollectPrefabAssetReferences(prefab->graph);
    instance.preservedResolvedAssets = prefab->resolvedAssets;
    instance.nestedInstances = BuildNestedInstanceRecords(
        *prefab,
        instance.preservedAssetReferences,
        request.sceneAssetId,
        instance.instanceRoot);

    if (!RebuildExistingInstanceFromPrefab(*prefab, root, instance))
    {
        AddDiagnostic(
            result,
            "prefab-connect-root-mismatch",
            "Existing scene object could not be connected to the saved prefab root.");
        result.status = PrefabEditorOperationStatus::Failed;
        return result;
    }

    PublishResidentPreviewForLiveInstance(
        request,
        *prefab,
        instance.sourceByInstanceObject);

    result.instance = std::move(instance);
    if (request.sceneAssetId.IsValid())
    {
        AddDependencyChange(
            result,
            NLS::Core::AssetDependencyChangeKind::Add,
            request.sceneAssetId,
            NLS::Core::MakePrefabOverrideTargetDependency(
                request.prefabAssetId,
                request.prefabSubAssetKey));
    }
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

std::vector<PrefabOverrideRecord> PrefabEditorWorkflow::DiscoverOverrides(
    const NLS::Engine::PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance) const
{
    std::vector<PrefabOverrideRecord> overrides;
    if (!instance.instanceRoot)
        return overrides;

    const auto* rootRecord = FindObjectRecord(prefab.graph, prefab.graph.root);
    if (rootRecord)
        DiscoverOverridesRecursive(prefab, instance, *rootRecord, *instance.instanceRoot, overrides);

    AddLocalPatchOverrides(instance, overrides);

    return overrides;
}

std::vector<PrefabOverrideRecord> PrefabEditorWorkflow::DiscoverOverridesForObject(
    const NLS::Engine::PrefabArtifact& prefab,
    const PrefabInstanceRecord& instance,
    NLS::Engine::GameObject& liveObject,
    const bool includeStoredLocalPatches) const
{
    std::vector<PrefabOverrideRecord> overrides;
    if (!instance.instanceRoot)
        return overrides;

    const auto sourceId = FindSourceObjectForInstance(instance, &liveObject);
    const auto* sourceOwner = sourceId.IsValid()
        ? FindObjectRecord(prefab.graph, sourceId)
        : nullptr;
    if (sourceOwner == nullptr)
    {
        // Nested-prefab objects may belong to a different source artifact.
        // Preserve the existing recursive behavior for that uncommon case.
        return DiscoverOverrides(prefab, instance);
    }

    const auto baseName = ReadStringProperty(sourceOwner, "name");
    if (baseName.has_value() && *baseName != liveObject.GetName())
    {
        overrides.push_back(MakeOverrideRecord(
            instance,
            sourceOwner->id,
            "name",
            PatchOperation::ReplaceProperty(
                sourceOwner->id,
                "name",
                PropertyValue::String(liveObject.GetName()))));
    }

    // Inspector override markers only cover the selected object and its own
    // components. Descendant overrides remain available through the explicit
    // target-level action path, which still uses full discovery.
    DiscoverComponentOverrides(prefab, instance, *sourceOwner, liveObject, overrides);
    // Marker callers index stored patch identities directly; copying every
    // stored patch into the discovered override list is unnecessary for them.
    if (includeStoredLocalPatches)
        AddLocalPatchOverrides(instance, overrides);
    return overrides;
}

PrefabEditorOperationResult PrefabEditorWorkflow::ApplySelectedOverride(
    NLS::Engine::PrefabArtifact& prefab,
    const PrefabOverrideRecord& overrideRecord) const
{
    return ApplyAllOverrides(prefab, {overrideRecord});
}

PrefabEditorOperationResult PrefabEditorWorkflow::ApplyAllOverrides(
    NLS::Engine::PrefabArtifact& prefab,
    const std::vector<PrefabOverrideRecord>& overrides) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Failed;

    auto candidate = prefab;
    for (const auto& overrideRecord : overrides)
    {
        if (!ApplyOverrideToArtifact(candidate, overrideRecord))
        {
            AddDiagnostic(
                result,
                "prefab-apply-override-failed",
                "Prefab override could not be applied to the editable prefab artifact.");
            return result;
        }
    }

    const auto diagnostics = candidate.Validate();
    if (diagnostics.HasErrors())
    {
        AddValidationDiagnostics(result, diagnostics);
        return result;
    }

    prefab = std::move(candidate);
    result.artifact = prefab;
    AddDependencyRefreshRequest(
        result,
        NLS::Core::MakePrefabBaseDependency(prefab.assetId, {}));
    AddDependencyRefreshRequest(
        result,
        NLS::Core::MakeNestedPrefabDependency(prefab.assetId, {}));
    AddDependencyRefreshRequest(
        result,
        NLS::Core::MakePrefabOverrideTargetDependency(prefab.assetId, {}));
    AddDependencyRefreshRequest(
        result,
        {NLS::Core::AssetDependencyKind::SourceAssetGuid, prefab.assetId.ToString(), {}});
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::RevertSelectedOverride(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PatchOperation& patch) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    const auto localPatch = std::find_if(
        instance.localPatches.begin(),
        instance.localPatches.end(),
        [&patch](const PatchOperation& candidate)
        {
            return IsSamePatchIdentity(candidate, patch);
        });
    if (localPatch == instance.localPatches.end())
    {
        AddDiagnostic(
            result,
            "prefab-revert-override-not-found",
            "Prefab instance does not contain the selected override.");
        return result;
    }

    PrefabArtifact sourcePrefab {instance.prefabAssetId, instance.SourceGraph()};
    if (!RevertLivePropertyToPrefabValue(sourcePrefab, instance, patch))
    {
        AddDiagnostic(
            result,
            "prefab-revert-live-state-failed",
            "Prefab instance live state could not be restored for the selected override.");
        return result;
    }
    if (!RevertLiveStructuralPatch(instance, patch))
    {
        AddDiagnostic(
            result,
            "prefab-revert-live-structure-failed",
            "Prefab instance live structure could not be restored for the selected override.");
        return result;
    }

    instance.localPatches.erase(
        std::remove_if(
            instance.localPatches.begin(),
            instance.localPatches.end(),
            [&patch](const PatchOperation& candidate)
            {
                return IsSamePatchIdentity(candidate, patch);
            }),
        instance.localPatches.end());

    result.instance = instance;
    if (instance.sceneAssetId.IsValid() && instance.prefabAssetId.IsValid())
    {
        AddDependencyRefreshRequest(
            result,
            {NLS::Core::AssetDependencyKind::SourceAssetGuid, instance.sceneAssetId.ToString(), {}});
    }
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::RevertAllOverrides(PrefabInstanceRecord& instance) const
{
    PrefabEditorOperationResult result;
    const bool hadOverrides = !instance.localPatches.empty();
    const auto patches = instance.localPatches;
    PrefabArtifact sourcePrefab {instance.prefabAssetId, instance.SourceGraph()};
    for (const auto& patch : patches)
    {
        if (!RevertLivePropertyToPrefabValue(sourcePrefab, instance, patch))
        {
            result.status = PrefabEditorOperationStatus::Rejected;
            AddDiagnostic(
                result,
                "prefab-revert-live-state-failed",
                "Prefab instance live state could not be restored for one or more overrides.");
            return result;
        }
        if (!RevertLiveStructuralPatch(instance, patch))
        {
            result.status = PrefabEditorOperationStatus::Rejected;
            AddDiagnostic(
                result,
                "prefab-revert-live-structure-failed",
                "Prefab instance live structure could not be restored for one or more overrides.");
            return result;
        }
    }
    instance.localPatches.clear();
    result.instance = instance;
    if (hadOverrides && instance.sceneAssetId.IsValid() && instance.prefabAssetId.IsValid())
    {
        AddDependencyRefreshRequest(
            result,
            {NLS::Core::AssetDependencyKind::SourceAssetGuid, instance.sceneAssetId.ToString(), {}});
    }
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::RefreshConnectedInstance(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& prefab) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;
    if (!instance.instanceRoot)
    {
        AddDiagnostic(
            result,
            "prefab-refresh-instance-root-missing",
            "The connected prefab instance no longer has a live root object.");
        return result;
    }

    if (!RefreshConnectedInstanceFromPrefab(instance, prefab))
    {
        AddDiagnostic(
            result,
            "prefab-refresh-instance-failed",
            "The connected prefab instance could not be rebuilt from the source asset.");
        return result;
    }

    result.instance = instance;
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::RecordPrefabInstancePropertyModifications(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& prefab) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;
    if (!instance.instanceRoot)
    {
        AddDiagnostic(
            result,
            "prefab-record-modifications-instance-root-missing",
            "Recording prefab property modifications requires a live instance root object.");
        return result;
    }

    const auto samePatchIdentity = [](const NLS::Engine::PatchOperation& left,
                                      const NLS::Engine::PatchOperation& right)
    {
        return left.type == right.type && left.target == right.target && left.property == right.property && left.object == right.object && left.index == right.index && left.hasIndex == right.hasIndex;
    };

    // Discovery already merges the live diff with stored local patches, with
    // the live diff first, so first-wins identity de-duplication keeps the
    // current live value authoritative for a given target and property.
    std::vector<NLS::Engine::PatchOperation> patches;
    for (const auto& overrideRecord : DiscoverOverrides(prefab, instance))
    {
        bool duplicate = false;
        for (const auto& existing : patches)
        {
            if (samePatchIdentity(existing, overrideRecord.patch))
            {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            patches.push_back(overrideRecord.patch);
    }

    instance.localPatches = std::move(patches);
    result.instance = instance;
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::SetPrefabInstancePropertyModifications(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& prefab,
    const std::vector<NLS::Engine::PrefabPropertyModification>& modifications) const
{
    instance.localPatches.clear();
    instance.localPatches.reserve(modifications.size());
    for (const auto& modification : modifications)
    {
        auto patch = modification.patch;
        if (!patch.target.IsValid())
            patch.target = modification.sourceObject;
        if (patch.property.empty())
            patch.property = modification.propertyPath;
        instance.localPatches.push_back(std::move(patch));
    }
    return RefreshConnectedInstance(instance, prefab);
}

PrefabEditorOperationResult PrefabEditorWorkflow::RemoveUnusedOverrides(
    PrefabInstanceRecord& instance,
    const NLS::Engine::PrefabArtifact& currentPrefab) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;
    if (!instance.instanceRoot)
    {
        AddDiagnostic(
            result,
            "prefab-remove-unused-instance-root-missing",
            "Removing unused prefab overrides requires a live instance root object.");
        return result;
    }

    const auto beforeCount = instance.localPatches.size();
    std::erase_if(
        instance.localPatches,
        [&currentPrefab](const NLS::Engine::PatchOperation& patch)
        {
            return !ContainsObjectRecord(currentPrefab.graph, patch.target);
        });
    const auto removedCount = beforeCount - instance.localPatches.size();
    if (removedCount > 0)
    {
        AddDiagnostic(
            result,
            "prefab-unused-overrides-removed",
            "Removed " + std::to_string(removedCount) + " prefab override(s) whose source object no longer exists in the source prefab.");
    }

    result.instance = instance;
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

namespace
{
struct HierarchyTransferOptions
{
    bool recordPropertyOverrides = true;
    bool keepAddedComponents = true;
    bool keepRemovedComponents = true;
    bool keepAddedGameObjects = true;
    bool keepRemovedGameObjects = true;
    bool changeRootNameToAssetName = true;
};

struct PrefabTransferPlan
{
    std::vector<std::pair<const NLS::Engine::ObjectRecord*, const NLS::Engine::ObjectRecord*>> gameObjectMatches;
    std::vector<std::pair<const NLS::Engine::ObjectRecord*, const NLS::Engine::ObjectRecord*>> componentMatches;
    std::vector<std::tuple<const NLS::Engine::ObjectRecord*, const NLS::Engine::ObjectRecord*, size_t>> extraGameObjects;
    std::vector<std::tuple<const NLS::Engine::ObjectRecord*, const NLS::Engine::ObjectRecord*, size_t>> extraComponents;
    std::vector<std::pair<const NLS::Engine::ObjectRecord*, const NLS::Engine::ObjectRecord*>> removedGameObjects;
    std::vector<std::pair<const NLS::Engine::ObjectRecord*, const NLS::Engine::ObjectRecord*>> removedComponents;
};

std::string TransferRecordName(const NLS::Engine::ObjectRecord& record)
{
    return ReadStringPropertyValue(record, "name").value_or(record.debugName);
}

void CollectHierarchyTransferMatches(
    const NLS::Engine::ObjectGraphDocument& snapshotGraph,
    const NLS::Engine::ObjectGraphDocument& sourceGraph,
    const NLS::Engine::ObjectRecord& snapshotRecord,
    const NLS::Engine::ObjectRecord& sourceRecord,
    PrefabTransferPlan& plan)
{
    plan.gameObjectMatches.emplace_back(&snapshotRecord, &sourceRecord);

    const auto snapshotComponents = ReadOwnedArray(snapshotRecord, "components");
    const auto sourceComponents = ReadOwnedArray(sourceRecord, "components");
    std::unordered_set<NLS::Engine::ObjectId> consumedSnapshotComponents;
    for (const auto& sourceComponentId : sourceComponents)
    {
        const auto* sourceComponent = FindObjectRecord(sourceGraph, sourceComponentId);
        if (!sourceComponent)
            continue;

        const NLS::Engine::ObjectRecord* matchedSnapshot = nullptr;
        for (const auto& snapshotComponentId : snapshotComponents)
        {
            if (consumedSnapshotComponents.contains(snapshotComponentId))
                continue;
            const auto* candidate = FindObjectRecord(snapshotGraph, snapshotComponentId);
            if (candidate && candidate->typeName == sourceComponent->typeName)
            {
                matchedSnapshot = candidate;
                consumedSnapshotComponents.insert(snapshotComponentId);
                break;
            }
        }

        if (matchedSnapshot)
            plan.componentMatches.emplace_back(matchedSnapshot, sourceComponent);
        else
            plan.removedComponents.emplace_back(sourceComponent, &sourceRecord);
    }
    for (size_t index = 0; index < snapshotComponents.size(); ++index)
    {
        if (consumedSnapshotComponents.contains(snapshotComponents[index]))
            continue;
        if (const auto* snapshotComponent = FindObjectRecord(snapshotGraph, snapshotComponents[index]))
            plan.extraComponents.emplace_back(snapshotComponent, &snapshotRecord, index);
    }

    const auto snapshotChildren = ReadOwnedArray(snapshotRecord, "children");
    const auto sourceChildren = ReadOwnedArray(sourceRecord, "children");
    std::unordered_set<NLS::Engine::ObjectId> consumedSnapshotChildren;
    for (const auto& sourceChildId : sourceChildren)
    {
        const auto* sourceChild = FindObjectRecord(sourceGraph, sourceChildId);
        if (!sourceChild || !IsGameObjectRecord(*sourceChild))
            continue;

        const auto sourceChildName = TransferRecordName(*sourceChild);
        const auto sourceChildTag = ReadStringPropertyValue(*sourceChild, "tag").value_or(std::string{});
        const NLS::Engine::ObjectRecord* matchedSnapshot = nullptr;
        for (const auto& snapshotChildId : snapshotChildren)
        {
            if (consumedSnapshotChildren.contains(snapshotChildId))
                continue;
            const auto* candidate = FindObjectRecord(snapshotGraph, snapshotChildId);
            if (!candidate || !IsGameObjectRecord(*candidate))
                continue;
            const auto candidateTag = ReadStringPropertyValue(*candidate, "tag").value_or(std::string{});
            if (TransferRecordName(*candidate) == sourceChildName && (sourceChildTag.empty() || candidateTag == sourceChildTag))
            {
                matchedSnapshot = candidate;
                consumedSnapshotChildren.insert(snapshotChildId);
                break;
            }
        }

        if (matchedSnapshot)
            CollectHierarchyTransferMatches(snapshotGraph, sourceGraph, *matchedSnapshot, *sourceChild, plan);
        else
            plan.removedGameObjects.emplace_back(sourceChild, &sourceRecord);
    }
    for (size_t index = 0; index < snapshotChildren.size(); ++index)
    {
        if (consumedSnapshotChildren.contains(snapshotChildren[index]))
            continue;
        if (const auto* snapshotChild = FindObjectRecord(snapshotGraph, snapshotChildren[index]))
            plan.extraGameObjects.emplace_back(snapshotChild, &snapshotRecord, index);
    }
}

bool IsStructuralTransferProperty(const std::string& propertyName)
{
    return propertyName == "components" || propertyName == "children" || propertyName == "nestedPrefab" || propertyName == "basePrefab";
}

void CollectTransferredPropertyPatches(
    const PrefabTransferPlan& plan,
    std::vector<NLS::Engine::PatchOperation>& patches)
{
    const auto collectFromPair = [&patches](
                                     const NLS::Engine::ObjectRecord& snapshotRecord,
                                     const NLS::Engine::ObjectRecord& sourceRecord)
    {
        for (const auto& property : snapshotRecord.properties)
        {
            if (IsStructuralTransferProperty(property.name))
                continue;
            const auto* sourceProperty = FindProperty(sourceRecord, property.name);
            if (sourceProperty && PropertyValuesEqual(sourceProperty->value, property.value))
                continue;
            patches.push_back(NLS::Engine::PatchOperation::ReplaceProperty(
                sourceRecord.id, property.name, property.value));
        }
    };

    for (const auto& [snapshotRecord, sourceRecord] : plan.gameObjectMatches)
        collectFromPair(*snapshotRecord, *sourceRecord);
    for (const auto& [snapshotRecord, sourceRecord] : plan.componentMatches)
        collectFromPair(*snapshotRecord, *sourceRecord);
}

std::unordered_map<const NLS::Engine::ObjectRecord*, NLS::Engine::GameObject*> MatchLiveToSnapshotGraph(
    NLS::Engine::GameObject& liveRoot,
    const NLS::Engine::ObjectGraphDocument& snapshotGraph,
    const NLS::Engine::ObjectRecord& snapshotRoot)
{
    std::unordered_map<const NLS::Engine::ObjectRecord*, NLS::Engine::GameObject*> matched;
    std::vector<std::pair<const NLS::Engine::ObjectRecord*, NLS::Engine::GameObject*>> pending;
    pending.emplace_back(&snapshotRoot, &liveRoot);
    while (!pending.empty())
    {
        const auto [snapshotRecord, liveObject] = pending.back();
        pending.pop_back();
        matched.emplace(snapshotRecord, liveObject);

        std::unordered_set<NLS::Engine::GameObject*> consumedChildren;
        for (const auto& childId : ReadOwnedArray(*snapshotRecord, "children"))
        {
            const auto* childRecord = FindObjectRecord(snapshotGraph, childId);
            if (!childRecord || !IsGameObjectRecord(*childRecord))
                continue;
            auto* liveChild = FindLiveChildForSourceRecord(*liveObject, *childRecord, consumedChildren);
            if (!liveChild)
                continue;
            consumedChildren.insert(liveChild);
            pending.emplace_back(childRecord, liveChild);
        }
    }
    return matched;
}

void DestroyLiveObjectForTransfer(NLS::Engine::GameObject& object)
{
    if (auto* scene = object.GetScene())
        scene->DestroyGameObject(object);
    else
        object.MarkAsDestroy();
}

const NLS::Engine::ObjectRecord* FindTransferSourceForSnapshot(
    const PrefabTransferPlan& plan,
    const NLS::Engine::ObjectRecord& snapshotRecord,
    const bool component)
{
    const auto& matches = component ? plan.componentMatches : plan.gameObjectMatches;
    for (const auto& [snapshot, source] : matches)
    {
        if (snapshot == &snapshotRecord)
            return source;
    }
    return nullptr;
}

NLS::Engine::Component* AddComponentFromRecordForTransfer(
    NLS::Engine::GameObject& owner,
    const NLS::Engine::ObjectRecord& record)
{
    const auto type = NLS::meta::Type::GetFromName(record.typeName);
    if (!type.IsValid() || !type.DerivesFrom(NLS_TYPEOF(NLS::Engine::Component)))
        return nullptr;
    return owner.AddComponent(type);
}

bool ConnectLiveSubtreeByHierarchyTransfer(
    const NLS::Engine::PrefabArtifact& prefab,
    NLS::Engine::GameObject& root,
    PrefabInstanceRecord& instance,
    const NLS::Engine::ObjectGraphDocument& snapshotGraph,
    const HierarchyTransferOptions& options)
{
    const auto* sourceRoot = FindObjectRecord(prefab.graph, prefab.graph.root);
    const auto* snapshotRoot = FindObjectRecord(snapshotGraph, snapshotGraph.root);
    if (!sourceRoot || !snapshotRoot || !IsGameObjectRecord(*sourceRoot))
        return false;

    PrefabTransferPlan plan;
    CollectHierarchyTransferMatches(snapshotGraph, prefab.graph, *snapshotRoot, *sourceRoot, plan);

    const auto snapshotToLive = MatchLiveToSnapshotGraph(root, snapshotGraph, *snapshotRoot);
    struct ExtraLiveRoot
    {
        NLS::Engine::GameObject* live = nullptr;
        NLS::Engine::GameObject* parentLive = nullptr;
        const NLS::Engine::ObjectRecord* snapshotRecord = nullptr;
        const NLS::Engine::ObjectRecord* snapshotParent = nullptr;
        size_t index = 0;
    };
    std::vector<ExtraLiveRoot> extraLiveRoots;
    for (const auto& [snapshotRecord, snapshotParent, index] : plan.extraGameObjects)
    {
        const auto liveFound = snapshotToLive.find(snapshotRecord);
        const auto parentFound = snapshotToLive.find(snapshotParent);
        if (liveFound == snapshotToLive.end() || parentFound == snapshotToLive.end())
            continue;
        extraLiveRoots.push_back({liveFound->second, parentFound->second, snapshotRecord, snapshotParent, index});
    }

    std::vector<NLS::Engine::PatchOperation> patches;
    if (options.recordPropertyOverrides)
        CollectTransferredPropertyPatches(plan, patches);

    instance.sourceGraph = prefab.graph;
    instance.sourceToInstance.clear();
    instance.sourceByInstanceObject.clear();
    instance.preservedAssetReferences = NLS::Engine::CollectPrefabAssetReferences(prefab.graph);
    instance.preservedResolvedAssets = prefab.resolvedAssets;

    CompleteLiveGameObjectSubtreeFromPrefab(prefab.graph, *sourceRoot, root, instance);

    if (options.changeRootNameToAssetName && !options.recordPropertyOverrides)
        root.SetName(TransferRecordName(*sourceRoot));

    for (const auto& patch : patches)
    {
        if (!ApplyLiveLocalPatch(instance, patch))
            return false;
    }

    if (options.keepRemovedGameObjects)
    {
        for (const auto& [sourceRecord, sourceParent] : plan.removedGameObjects)
        {
            auto* live = FindLiveObjectForSource(instance, sourceRecord->id);
            if (live && live != &root)
                DestroyLiveObjectForTransfer(*live);
            patches.push_back(NLS::Engine::PatchOperation::RemoveOwned(
                sourceParent->id, "children", sourceRecord->id));
        }
    }
    if (options.keepRemovedComponents)
    {
        for (const auto& [sourceRecord, sourceOwner] : plan.removedComponents)
        {
            auto* owner = FindLiveObjectForSource(instance, sourceOwner->id);
            auto* component = FindLiveComponentForSource(instance, sourceRecord->id);
            if (owner && component)
                owner->RemoveComponent(component);
            patches.push_back(NLS::Engine::PatchOperation::RemoveOwned(
                sourceOwner->id, "components", sourceRecord->id));
        }
    }

    if (options.keepAddedGameObjects)
    {
        for (const auto& extra : extraLiveRoots)
        {
            if (extra.live && extra.parentLive && extra.live->GetParent() != extra.parentLive)
                extra.live->SetParent(*extra.parentLive);
        }

        // Restore snapshot sibling order on every parent that gained extras.
        std::unordered_set<NLS::Engine::GameObject*> affectedParents;
        for (const auto& extra : extraLiveRoots)
        {
            if (extra.parentLive)
                affectedParents.insert(extra.parentLive);
        }
        for (auto* parentLive : affectedParents)
        {
            const auto* snapshotParent = instance.sourceByInstanceObject.contains(parentLive) ? FindObjectRecord(
                                                                                                    snapshotGraph,
                                                                                                    [&]
                                                                                                    {
                                                                                                        for (const auto& [snapshotRecord, live] : snapshotToLive)
                                                                                                        {
                                                                                                            if (live == parentLive)
                                                                                                                return snapshotRecord->id;
                                                                                                        }
                                                                                                        return NLS::Engine::ObjectId{};
                                                                                                    }()) :
                                                                                                nullptr;
            if (!snapshotParent)
                continue;

            std::vector<NLS::Engine::GameObject*> desired;
            for (const auto& childId : ReadOwnedArray(*snapshotParent, "children"))
            {
                const auto* childRecord = FindObjectRecord(snapshotGraph, childId);
                const auto found = childRecord ? snapshotToLive.find(childRecord) : snapshotToLive.end();
                if (found != snapshotToLive.end() && found->second && found->second->GetParent() == parentLive)
                {
                    desired.push_back(found->second);
                }
            }
            for (auto* child : parentLive->GetChildren())
            {
                if (child && std::find(desired.begin(), desired.end(), child) == desired.end())
                    desired.push_back(child);
            }
            auto& liveChildren = parentLive->GetChildren();
            liveChildren.clear();
            liveChildren.insert(liveChildren.end(), desired.begin(), desired.end());
        }

        for (const auto& extra : extraLiveRoots)
        {
            const auto* sourceParent = FindTransferSourceForSnapshot(plan, *extra.snapshotParent, false);
            if (!sourceParent)
                continue;
            patches.push_back(NLS::Engine::PatchOperation::InsertOwned(
                sourceParent->id,
                "children",
                MakeAddedObjectId(
                    instance, "children", extra.snapshotRecord->debugName, extra.snapshotRecord->debugName, extra.index),
                extra.index));
        }
    }
    else
    {
        for (const auto& extra : extraLiveRoots)
        {
            if (extra.live && extra.live != &root)
                DestroyLiveObjectForTransfer(*extra.live);
        }
    }

    if (options.keepAddedComponents)
    {
        for (const auto& [snapshotRecord, snapshotOwner, index] : plan.extraComponents)
        {
            const auto ownerFound = snapshotToLive.find(snapshotOwner);
            if (ownerFound == snapshotToLive.end() || !ownerFound->second)
                continue;
            auto* component = AddComponentFromRecordForTransfer(*ownerFound->second, *snapshotRecord);
            if (!component)
                continue;
            ApplyLiveComponentRecordFields(*component, *snapshotRecord);
            if (!ownerFound->second->GetComponents().empty())
            {
                ownerFound->second->MoveComponent(
                    component,
                    (std::min)(index, ownerFound->second->GetComponents().size() - 1u));
            }
            if (const auto* sourceOwner = FindTransferSourceForSnapshot(plan, *snapshotOwner, false))
            {
                patches.push_back(NLS::Engine::PatchOperation::InsertOwned(
                    sourceOwner->id,
                    "components",
                    MakeAddedObjectId(
                        instance, "components", snapshotRecord->typeName, snapshotRecord->typeName, index),
                    index));
            }
        }
    }

    instance.localPatches = std::move(patches);
    return true;
}
} // namespace

PrefabEditorOperationResult PrefabEditorWorkflow::ReplacePrefabInstance(
    PrefabInstanceRecord& instance,
    const ReplacePrefabInstanceRequest& request,
    const PrefabReplaceSettings& settings) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    if (!instance.instanceRoot)
    {
        AddDiagnostic(result, "prefab-replace-instance-root-missing", "Replacing a prefab instance requires a live root object.");
        return result;
    }
    if (!request.newPrefab)
    {
        AddDiagnostic(result, "prefab-replace-missing-artifact", "Replacing a prefab instance requires a replacement prefab artifact.");
        return result;
    }
    if (!request.newPrefabAssetId.IsValid())
    {
        AddDiagnostic(result, "prefab-replace-invalid-asset-id", "Replacing a prefab instance requires a valid replacement asset id.");
        return result;
    }

    const auto validation = request.newPrefab->Validate();
    if (validation.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddSerializationDiagnostics(result, validation);
        return result;
    }

    const auto snapshot = NLS::Engine::ObjectGraphSerializer::SerializePrefab(*instance.instanceRoot);
    const auto previousAssetId = instance.prefabAssetId;
    const auto previousSubAssetKey = instance.prefabSubAssetKey;

    instance.UseSharedSourcePrefab(nullptr);
    instance.prefabAssetId = request.newPrefabAssetId;
    instance.prefabSubAssetKey = request.newPrefabSubAssetKey;
    instance.generatedReadOnly = request.newPrefab->generatedModelPrefab;
    instance.unpacked = false;

    const HierarchyTransferOptions options{
        settings.keepPropertyOverrides,
        settings.keepAddedComponents,
        settings.keepRemovedComponents,
        settings.keepAddedGameObjects,
        settings.keepRemovedGameObjects,
        settings.changeRootNameToAssetName};
    if (!ConnectLiveSubtreeByHierarchyTransfer(
            *request.newPrefab, *instance.instanceRoot, instance, snapshot.graph, options))
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddDiagnostic(
            result,
            "prefab-replace-connect-failed",
            "The existing instance could not be reconnected to the replacement prefab by hierarchy.");
        return result;
    }

    instance.nestedInstances = BuildNestedInstanceRecords(
        *request.newPrefab,
        instance.preservedAssetReferences,
        instance.sceneAssetId,
        instance.instanceRoot);

    if (instance.sceneAssetId.IsValid())
    {
        if (previousAssetId.IsValid())
        {
            AddDependencyChange(
                result,
                NLS::Core::AssetDependencyChangeKind::Remove,
                instance.sceneAssetId,
                NLS::Core::MakePrefabOverrideTargetDependency(previousAssetId, previousSubAssetKey));
        }
        AddDependencyChange(
            result,
            NLS::Core::AssetDependencyChangeKind::Add,
            instance.sceneAssetId,
            NLS::Core::MakePrefabOverrideTargetDependency(
                request.newPrefabAssetId, request.newPrefabSubAssetKey));
    }

    result.instance = instance;
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::ConvertToPrefabInstance(
    const ConvertToPrefabInstanceRequest& request,
    const PrefabConvertSettings& settings) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    if (!request.root)
    {
        AddDiagnostic(result, "prefab-convert-root-missing", "Converting a plain object to a prefab instance requires a live root object.");
        return result;
    }
    if (!request.prefab)
    {
        AddDiagnostic(result, "prefab-convert-missing-artifact", "Converting a plain object to a prefab instance requires a prefab artifact.");
        return result;
    }
    if (!request.prefabAssetId.IsValid())
    {
        AddDiagnostic(result, "prefab-convert-invalid-asset-id", "Converting a plain object to a prefab instance requires a valid prefab asset id.");
        return result;
    }

    const auto validation = request.prefab->Validate();
    if (validation.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddSerializationDiagnostics(result, validation);
        return result;
    }

    const auto snapshot = NLS::Engine::ObjectGraphSerializer::SerializePrefab(*request.root);

    PrefabInstanceRecord instance;
    instance.prefabAssetId = request.prefabAssetId;
    instance.sceneAssetId = request.sceneAssetId;
    instance.prefabSubAssetKey = request.prefabSubAssetKey;
    instance.generatedReadOnly = request.prefab->generatedModelPrefab;
    instance.instanceRoot = request.root;

    const HierarchyTransferOptions options{
        settings.recordPropertyOverridesOfMatches,
        settings.componentsNotMatchedBecomesOverride,
        settings.recordPropertyOverridesOfMatches,
        settings.gameObjectsNotMatchedBecomesOverride,
        settings.recordPropertyOverridesOfMatches,
        settings.changeRootNameToAssetName};
    if (!ConnectLiveSubtreeByHierarchyTransfer(
            *request.prefab, *request.root, instance, snapshot.graph, options))
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddDiagnostic(
            result,
            "prefab-convert-connect-failed",
            "The plain object could not be connected to the prefab by hierarchy.");
        return result;
    }

    instance.nestedInstances = BuildNestedInstanceRecords(
        *request.prefab,
        instance.preservedAssetReferences,
        request.sceneAssetId,
        instance.instanceRoot);

    InstantiatePrefabRequest publishRequest;
    publishRequest.prefabAssetId = request.prefabAssetId;
    publishRequest.prefabSubAssetKey = request.prefabSubAssetKey;
    publishRequest.sceneAssetId = request.sceneAssetId;
    publishRequest.prefabAssetPath = request.prefabAssetPath;
    PublishResidentPreviewForLiveInstance(publishRequest, *request.prefab, instance.sourceByInstanceObject);

    if (request.sceneAssetId.IsValid())
    {
        AddDependencyChange(
            result,
            NLS::Core::AssetDependencyChangeKind::Add,
            request.sceneAssetId,
            NLS::Core::MakePrefabOverrideTargetDependency(request.prefabAssetId, request.prefabSubAssetKey));
    }

    result.instance = std::move(instance);
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::OpenPrefabStage(const OpenPrefabStageRequest& request) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    if (!request.prefab)
    {
        AddDiagnostic(result, "prefab-stage-missing-artifact", "Opening a prefab stage requires a prefab artifact.");
        return result;
    }

    if (!request.prefabAssetId.IsValid())
    {
        AddDiagnostic(result, "prefab-stage-invalid-asset-id", "Opening a prefab stage requires a valid prefab asset id.");
        return result;
    }

    std::optional<NLS::Base::PerformanceStageScope> openStageScope;
    if (NLS::Base::PerformanceStageScope::GetActiveStats() != nullptr)
    {
        openStageScope.emplace(
            NLS::Base::PerformanceStageDomain::Prefab,
            "OpenStage",
            NLS::Base::PerformanceStageThread::Main);
        openStageScope->AddCounter("objectCount", request.prefab->graph.objects.size());
        openStageScope->AddCounter("instantiationGraphCopyCount", 0u);
    }

    auto stageScene = std::make_unique<NLS::Engine::Scene>();
    auto instantiated = NLS::Engine::InstantiatePrefabArtifact(
        std::as_const(*request.prefab),
        *stageScene);
    if (instantiated.diagnostics.HasErrors() || !instantiated.root)
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddSerializationDiagnostics(result, instantiated.diagnostics);
        if (!instantiated.root)
        {
            AddDiagnostic(
                result,
                "prefab-stage-root-missing",
                "Prefab stage could not instantiate the prefab root.");
        }
        return result;
    }

    PrefabStageState stage;
    stage.prefabAssetId = request.prefabAssetId;
    stage.prefabAssetPath = request.prefabAssetPath;
    stage.prefabSubAssetKey = request.prefabSubAssetKey;
    stage.loaded = true;
    stage.generatedReadOnly = request.generatedReadOnly || request.prefab->generatedModelPrefab;
    stage.editable = !stage.generatedReadOnly;
    stage.openedGraph = request.prefab->graph;
    stage.sourceToStageObject = std::move(instantiated.sourceToInstance);
    if (openStageScope)
        openStageScope->AddCounter("openedGraphSnapshotCopyCount", 1u);
    stage.stageRoot = instantiated.root;
    stage.stageScene = std::move(stageScene);

    result.stage = std::move(stage);
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

void PrefabEditorWorkflow::MarkStageDirty(PrefabStageState& stage) const
{
    if (stage.stageScene)
        stage.stageScene->MarkRenderContentChanged();
    stage.dirty = true;
}

PrefabEditorOperationResult PrefabEditorWorkflow::SavePrefabStage(
    PrefabStageState& stage,
    NLS::Engine::PrefabArtifact& prefab,
    PrefabInstanceRegistry* instanceRegistry) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    if (!stage.loaded || !stage.stageRoot)
    {
        AddDiagnostic(result, "prefab-stage-not-loaded", "Prefab stage is not loaded.");
        return result;
    }

    if (!stage.editable || stage.generatedReadOnly || prefab.generatedModelPrefab)
    {
        AddDiagnostic(
            result,
            "prefab-stage-read-only",
            "Generated prefab stages are read-only; create a variant or unpack before saving edits.");
        return result;
    }

    if (!stage.stageRoot)
    {
        AddDiagnostic(result, "prefab-stage-root-missing", "Prefab stage has no root object to save.");
        return result;
    }

    // Serialize through the stage Scene scope so the records carry the
    // runtime IDs that were bound during instantiation.  Convert those IDs
    // back to the Prefab source namespace in one pass below.  This keeps
    // references correct when an author renames, reorders, inserts or removes
    // objects while the stage is open.
    auto saved = NLS::Engine::ObjectGraphSerializer::SerializeSceneSubtree(*stage.stageRoot).graph;
    NLS::Engine::ObjectGraphReferenceRemap identityRemap;
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::ObjectId> nextSourceToStageObject;
    nextSourceToStageObject.reserve(saved.objects.size());

    const auto findRecord = [](const NLS::Engine::ObjectGraphDocument& graph,
        const NLS::Engine::ObjectId& id) -> const NLS::Engine::ObjectRecord*
    {
        return FindObjectRecord(graph, id);
    };

    for (const auto& [sourceObject, stageObject] : stage.sourceToStageObject)
    {
        identityRemap.objectIds.emplace(stageObject, sourceObject);
        const auto* sourceRecord = findRecord(stage.openedGraph, sourceObject);
        const auto* stageRecord = findRecord(saved, stageObject);
        if (sourceRecord != nullptr && stageRecord != nullptr &&
            sourceRecord->localIdentifierInFile != 0 && stageRecord->localIdentifierInFile != 0)
        {
            identityRemap.localIdentifiers.emplace(
                stageRecord->localIdentifierInFile,
                sourceRecord->localIdentifierInFile);
        }
    }

    // Capture the stage namespace before applying the remap.  Objects added
    // during this edit have no source mapping yet; retaining their generated
    // stage ID makes that ID the source identity on this first save and lets
    // the next stage session preserve it normally.
    std::vector<NLS::Engine::ObjectId> stageObjectIdsBeforeRemap;
    stageObjectIdsBeforeRemap.reserve(saved.objects.size());
    for (const auto& record : saved.objects)
        stageObjectIdsBeforeRemap.push_back(record.id);
    NLS::Engine::ObjectGraphReferenceRemapper::Apply(saved, identityRemap);
    for (size_t index = 0; index < saved.objects.size() && index < stageObjectIdsBeforeRemap.size(); ++index)
    {
        nextSourceToStageObject.emplace(
            saved.objects[index].id,
            stageObjectIdsBeforeRemap[index]);
    }

    saved.documentId = stage.openedGraph.documentId;
    saved.basePrefab = stage.openedGraph.basePrefab;

    auto candidate = prefab;
    candidate.graph = std::move(saved);
    NLS::Engine::RefreshPrefabResolvedAssetsFromReferences(candidate);
    if (candidate.graph.basePrefab.has_value())
    {
        candidate.baseChain.clear();
        candidate.baseChain.push_back(
            NLS::Core::AssetId(candidate.graph.basePrefab->guid));
    }
    const auto diagnostics = candidate.Validate();
    if (diagnostics.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddValidationDiagnostics(result, diagnostics);
        return result;
    }

    prefab = std::move(candidate);
    if (instanceRegistry)
    {
        auto instances = instanceRegistry->FindInstancesForPrefab(prefab.assetId, stage.prefabSubAssetKey);
        for (auto* instance : instances)
        {
            if (instance && RefreshConnectedInstanceFromPrefab(*instance, prefab))
                continue;

            result.status = PrefabEditorOperationStatus::Failed;
            AddDiagnostic(
                result,
                "prefab-stage-instance-refresh-failed",
                "A connected prefab instance could not be refreshed after saving the prefab stage.");
            return result;
        }
    }

    stage.openedGraph = prefab.graph;
    stage.sourceToStageObject = std::move(nextSourceToStageObject);
    stage.dirty = false;
    result.artifact = prefab;
    AddDependencyRefreshRequest(
        result,
        NLS::Core::MakePrefabBaseDependency(prefab.assetId, {}));
    AddDependencyRefreshRequest(
        result,
        NLS::Core::MakeNestedPrefabDependency(prefab.assetId, {}));
    AddDependencyRefreshRequest(
        result,
        NLS::Core::MakePrefabOverrideTargetDependency(prefab.assetId, {}));
    AddDependencyRefreshRequest(
        result,
        {NLS::Core::AssetDependencyKind::SourceAssetGuid, prefab.assetId.ToString(), {}});
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::DiscardPrefabStage(PrefabStageState& stage) const
{
    PrefabEditorOperationResult result;
    if (!stage.loaded)
    {
        AddDiagnostic(result, "prefab-stage-not-loaded", "Prefab stage is not loaded.");
        result.status = PrefabEditorOperationStatus::Rejected;
        return result;
    }

    auto stageScene = std::make_unique<NLS::Engine::Scene>();
    NLS::Engine::PrefabArtifact artifact;
    artifact.assetId = stage.prefabAssetId;
    artifact.graph = stage.openedGraph;
    const auto instantiated = NLS::Engine::InstantiatePrefabArtifact(artifact, *stageScene);
    if (instantiated.diagnostics.HasErrors() || !instantiated.root)
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddSerializationDiagnostics(result, instantiated.diagnostics);
        return result;
    }

    stage.stageRoot = instantiated.root;
    stage.stageScene = std::move(stageScene);
    stage.loaded = true;
    stage.dirty = false;
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::CreateEditableVariant(
    const CreateEditableVariantRequest& request) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    if (!request.basePrefab)
    {
        AddDiagnostic(result, "prefab-variant-missing-base", "Creating a prefab variant requires a base prefab artifact.");
        return result;
    }

    if (!request.basePrefabAssetId.IsValid() || !request.newVariantAssetId.IsValid())
    {
        AddDiagnostic(result, "prefab-variant-invalid-asset-id", "Creating a prefab variant requires valid base and destination asset ids.");
        return result;
    }

    if (request.destinationExists)
    {
        AddDiagnostic(
            result,
            "prefab-variant-destination-conflict",
            "Prefab variant destination already exists.");
        return result;
    }

    NLS::Engine::PrefabArtifact variant;
    variant.assetId = request.newVariantAssetId;
    variant.graph = request.basePrefab->graph;
    variant.graph.documentId = NLS::Guid::NewDeterministic(
        "Prefab.Variant.Document:" +
        request.newVariantAssetId.GetGuid().ToString() + ":" +
        request.destinationPath.generic_string());
    variant.graph.basePrefab = NLS::Engine::ObjectIdentifier::Asset(
        NLS::Engine::AssetId(request.basePrefabAssetId.GetGuid()),
        NLS::Engine::MakeLocalIdentifierInFile(
            request.basePrefabAssetId.GetGuid(),
            request.basePrefabSubAssetKey),
        request.basePrefabSubAssetKey);
    variant.baseChain = {request.basePrefabAssetId};
    variant.resolvedAssets = request.basePrefab->resolvedAssets;

    const auto diagnostics = variant.Validate();
    if (diagnostics.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        AddValidationDiagnostics(result, diagnostics);
        return result;
    }

    result.artifact = std::move(variant);
    result.createdPrefabAssetId = request.newVariantAssetId;
    result.createdPrefabPath = request.destinationPath;
    result.prefabSourceText = NLS::Engine::ObjectGraphWriter::Write(result.artifact->graph);
    AddDependencyChange(
        result,
        NLS::Core::AssetDependencyChangeKind::Add,
        request.newVariantAssetId,
        NLS::Core::MakePrefabBaseDependency(
            request.basePrefabAssetId,
            request.basePrefabSubAssetKey));
    AddDependencyRefreshRequest(
        result,
        NLS::Core::MakePrefabBaseDependency(request.basePrefabAssetId, request.basePrefabSubAssetKey));
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::ValidateNestedPrefabs(
    const std::vector<NLS::Engine::PrefabArtifact>& prefabs) const
{
    PrefabEditorOperationResult result;
    const auto diagnostics = NLS::Engine::ValidateNestedPrefabDependencies(prefabs);
    if (diagnostics.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        for (const auto& diagnostic : diagnostics.GetItems())
        {
            result.diagnostics.push_back({
                "prefab-nested-dependency-diagnostic",
                diagnostic.GetMessage()
            });
        }
        return result;
    }

    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::UnpackPrefabInstance(PrefabInstanceRecord& instance) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Rejected;

    if (!instance.instanceRoot)
    {
        AddDiagnostic(result, "prefab-unpack-missing-root", "Prefab unpack requires an instance root.");
        return result;
    }

    PrefabUnpackResult unpack;
    unpack.root = instance.instanceRoot;
    for (const auto& mapping : instance.sourceToInstance)
        unpack.sceneOwnedObjects.push_back(mapping.second);

    unpack.preservedAssetReferences = instance.preservedAssetReferences;
    const auto previousSceneAssetId = instance.sceneAssetId;
    const auto previousPrefabAssetId = instance.prefabAssetId;
    const auto previousPrefabSubAssetKey = instance.prefabSubAssetKey;

    instance.prefabAssetId = {};
    instance.prefabSubAssetKey.clear();
    instance.unpacked = true;
    instance.sourceToInstance.clear();
    instance.sourceByInstanceObject.clear();
    instance.localPatches.clear();
    instance.preservedAssetReferences.clear();
    instance.preservedResolvedAssets.clear();
    instance.nestedInstances.clear();

    result.unpack = std::move(unpack);
    result.instance = instance;
    if (previousSceneAssetId.IsValid())
    {
        AddDependencyRefreshRequest(
            result,
            {NLS::Core::AssetDependencyKind::SourceAssetGuid, previousSceneAssetId.ToString(), {}});
    }
    if (previousSceneAssetId.IsValid() && previousPrefabAssetId.IsValid())
    {
        AddDependencyChange(
            result,
            NLS::Core::AssetDependencyChangeKind::Remove,
            previousSceneAssetId,
            NLS::Core::MakePrefabOverrideTargetDependency(
                previousPrefabAssetId,
                previousPrefabSubAssetKey));
    }
    result.status = PrefabEditorOperationStatus::Committed;
    return result;
}

PrefabEditorOperationResult PrefabEditorWorkflow::AggregatePrefabEditorDiagnostics(
    std::initializer_list<std::reference_wrapper<const PrefabEditorOperationResult>> operationResults,
    const std::vector<NLS::Engine::PrefabArtifact>& artifacts) const
{
    PrefabEditorOperationResult result;
    result.status = PrefabEditorOperationStatus::Committed;

    for (const auto& operationResultRef : operationResults)
    {
        const auto& operationResult = operationResultRef.get();
        if (operationResult.status != PrefabEditorOperationStatus::Committed)
            result.status = PrefabEditorOperationStatus::Failed;

        result.diagnostics.insert(
            result.diagnostics.end(),
            operationResult.diagnostics.begin(),
            operationResult.diagnostics.end());
    }

    for (const auto& artifact : artifacts)
    {
        const auto validationDiagnostics = artifact.Validate();
        if (validationDiagnostics.HasErrors())
        {
            result.status = PrefabEditorOperationStatus::Failed;
            AddValidationDiagnostics(result, validationDiagnostics);
        }

        AddArtifactDiagnostics(result, artifact);
    }

    const auto nestedDiagnostics = NLS::Engine::ValidateNestedPrefabDependencies(artifacts);
    if (nestedDiagnostics.HasErrors())
    {
        result.status = PrefabEditorOperationStatus::Failed;
        for (const auto& diagnostic : nestedDiagnostics.GetItems())
        {
            result.diagnostics.push_back({
                "prefab-nested-dependency-diagnostic",
                diagnostic.GetMessage()
            });
        }
    }

    if (!result.diagnostics.empty())
        result.status = PrefabEditorOperationStatus::Failed;

    return result;
}
}
