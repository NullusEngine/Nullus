#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "Serialize/ObjectId.h"
#include "Assets/AssetReference.h"
#include "Assets/LocalIdentifier.h"
#include "Reflection/Field.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Serialize/ObjectRef.h"
#include "Serialize/SerializationDiagnostic.h"

namespace NLS::Engine
{
using NLS::Core::MakeLocalIdentifierInFile;

/// @brief Computes the file-local number for an object graph node.
/// @param object Stable document object identity.
/// @return Positive file-local number or zero for an invalid node.
inline int64_t MakeLocalIdentifierInFile(const ObjectId& object)
{
    return MakeLocalIdentifierInFile(object.GetGuid());
}

    class PropertyValue
    {
    public:
        using ArrayValue = std::vector<PropertyValue>;
        using ObjectValue = std::vector<std::pair<std::string, PropertyValue>>;

        enum class Kind
        {
            Null,
            Bool,
            Integer,
            Number,
            String,
            Guid,
            OwnedReference,
            ObjectReference,
            Array,
            Object
        };

        PropertyValue() = default;

        static PropertyValue Null()
        {
            return {};
        }

        static PropertyValue Bool(bool value)
        {
            PropertyValue result;
            result.m_kind = Kind::Bool;
            result.m_value = value;
            return result;
        }

        static PropertyValue Integer(int64_t value)
        {
            PropertyValue result;
            result.m_kind = Kind::Integer;
            result.m_value = value;
            return result;
        }

        static PropertyValue Number(double value)
        {
            PropertyValue result;
            result.m_kind = Kind::Number;
            result.m_value = value;
            return result;
        }

        static PropertyValue String(std::string value)
        {
            PropertyValue result;
            result.m_kind = Kind::String;
            result.m_value = std::move(value);
            return result;
        }

        static PropertyValue Guid(NLS::Guid value)
        {
            PropertyValue result;
            result.m_kind = Kind::Guid;
            result.m_value = value;
            return result;
        }

        static PropertyValue OwnedReference(ObjectId value)
        {
            PropertyValue result;
            result.m_kind = Kind::OwnedReference;
            result.m_value = value;
            return result;
        }

        static PropertyValue ObjectReference(ObjectIdentifier value)
        {
            PropertyValue result;
            result.m_kind = Kind::ObjectReference;
            result.m_value = std::move(value);
            return result;
        }

        static PropertyValue Array(ArrayValue value)
        {
            PropertyValue result;
            result.m_kind = Kind::Array;
            result.m_value = std::move(value);
            return result;
        }

        static PropertyValue Object(ObjectValue value)
        {
            PropertyValue result;
            result.m_kind = Kind::Object;
            result.m_value = std::move(value);
            return result;
        }

        Kind GetKind() const
        {
            return m_kind;
        }

        const ObjectId& GetObjectId() const
        {
            return std::get<ObjectId>(m_value);
        }

        const ObjectIdentifier& GetObjectReference() const
        {
            return std::get<ObjectIdentifier>(m_value);
        }

        ObjectIdentifier& GetMutableObjectReference()
        {
            return std::get<ObjectIdentifier>(m_value);
        }

        bool GetBool() const
        {
            return std::get<bool>(m_value);
        }

        int64_t GetInteger() const
        {
            return std::get<int64_t>(m_value);
        }

        double GetNumber() const
        {
            return std::get<double>(m_value);
        }

        const std::string& GetString() const
        {
            return std::get<std::string>(m_value);
        }

        const NLS::Guid& GetGuid() const
        {
            return std::get<NLS::Guid>(m_value);
        }

        const ArrayValue& GetArray() const
        {
            return std::get<ArrayValue>(m_value);
        }

        ArrayValue& GetMutableArray()
        {
            return std::get<ArrayValue>(m_value);
        }

        const ObjectValue& GetObject() const
        {
            return std::get<ObjectValue>(m_value);
        }

        ObjectValue& GetMutableObject()
        {
            return std::get<ObjectValue>(m_value);
        }

        /// @brief Finds a reflected reference layout, including untyped prefab patch values.
        /// @param type Reflected type when the owning field is known.
        /// @param declared Reference metadata supplied by the owning field.
        /// @return Matching layout or null for ordinary property data.
        const meta::AssetReference* ReferenceLayout(meta::Type type, const meta::AssetReference* declared) const
        {
            if (declared || GetKind() == Kind::Array)
                return declared;
            static const meta::AssetReference standard;
            if (type.GetKey() == Core::AssetReference::StaticMetaTypeKey())
                return &standard;
            if (type.IsValid() || GetKind() != Kind::Object)
                return nullptr;
            const auto hasString = [&](std::string_view name)
            {
                for (const auto& [key, item] : GetObject())
                    if (key == name && item.GetKind() == Kind::String)
                        return true;
                return false;
            };
            if (hasString("guid") && hasString("path") && hasString("subAssetKey"))
                return &standard;
            static const meta::AssetReference document("assetId", "resourcePath");
            return hasString("assetId") && hasString("resourcePath") ? &document : nullptr;
        }

        /// @brief Reads a serialized field without resolving a runtime object.
        /// @param layout Identity, path and sub-asset field names.
        /// @return Authored reference or an empty value for a null slot.
        Core::AssetReference ReadAssetReference(const meta::AssetReference& layout) const
        {
            if (GetKind() == Kind::String)
                return Core::AssetReference::Parse(GetString());
            Core::AssetReference result;
            if (GetKind() != Kind::Object)
                return result;
            for (const auto& [name, item] : GetObject())
            {
                if (name == layout.subAssetField && item.GetKind() == Kind::Integer)
                    result.localId = item.GetInteger();
                if (item.GetKind() != Kind::String)
                    continue;
                if (name == layout.guidField)
                    result.guid = item.GetString();
                if (name == layout.pathField)
                    result.path = item.GetString();
                if (name == layout.subAssetField)
                    result.subAssetKey = item.GetString();
            }
            return result;
        }

    private:
        Kind m_kind = Kind::Null;
        std::variant<
            std::monostate,
            bool,
            int64_t,
            double,
            std::string,
            NLS::Guid,
            ObjectId,
            ObjectIdentifier,
            ArrayValue,
            ObjectValue> m_value;
    };

    struct PropertyRecord
    {
        std::string name;
        PropertyValue value;
    };

    enum class ObjectRecordState
    {
        Alive,
        Stripped,
        Removed
    };

    inline bool IsReferenceableRecordState(const ObjectRecordState state)
    {
        return state == ObjectRecordState::Alive || state == ObjectRecordState::Stripped;
    }

    inline bool IsInstantiableRecordState(const ObjectRecordState state)
    {
        return state == ObjectRecordState::Alive;
    }

    struct ObjectRecord
    {
        ObjectRecord() = default;

        ObjectRecord(
            ObjectId objectId,
            std::string objectTypeName,
            std::string objectDebugName,
            std::string objectDebugPath,
            ObjectRecordState objectState,
            std::vector<PropertyRecord> objectProperties,
            int64_t objectLocalIdentifierInFile = 0)
            : id(std::move(objectId)),
              typeName(std::move(objectTypeName)),
              debugName(std::move(objectDebugName)),
              debugPath(std::move(objectDebugPath)),
              state(objectState),
              properties(std::move(objectProperties)),
              localIdentifierInFile(objectLocalIdentifierInFile)
        {
        }

        ObjectId id;
        std::string typeName;
        std::string debugName;
        std::string debugPath;
        ObjectRecordState state = ObjectRecordState::Alive;
        std::vector<PropertyRecord> properties;
        int64_t localIdentifierInFile = 0;
    };

    enum class PatchOperationType
    {
        ReplaceProperty,
        InsertOwned,
        RemoveOwned,
        MoveOwned,
        AddPrefabInstance,
        RemoveObject
    };

    struct PatchOperation
    {
        PatchOperationType type = PatchOperationType::ReplaceProperty;
        ObjectId target;
        std::string property;
        PropertyValue value;
        ObjectId object;
        size_t index = 0;
        bool hasIndex = false;

        static PatchOperation ReplaceProperty(ObjectId target, std::string property, PropertyValue value)
        {
            PatchOperation operation;
            operation.type = PatchOperationType::ReplaceProperty;
            operation.target = target;
            operation.property = std::move(property);
            operation.value = std::move(value);
            return operation;
        }

        static PatchOperation InsertOwned(ObjectId owner, std::string property, ObjectId object, size_t index)
        {
            PatchOperation operation;
            operation.type = PatchOperationType::InsertOwned;
            operation.target = owner;
            operation.property = std::move(property);
            operation.object = object;
            operation.index = index;
            operation.hasIndex = true;
            return operation;
        }

        static PatchOperation RemoveOwned(ObjectId owner, std::string property, ObjectId object)
        {
            PatchOperation operation;
            operation.type = PatchOperationType::RemoveOwned;
            operation.target = owner;
            operation.property = std::move(property);
            operation.object = object;
            return operation;
        }

        static PatchOperation MoveOwned(ObjectId owner, std::string property, ObjectId object, size_t index)
        {
            PatchOperation operation;
            operation.type = PatchOperationType::MoveOwned;
            operation.target = owner;
            operation.property = std::move(property);
            operation.object = object;
            operation.index = index;
            operation.hasIndex = true;
            return operation;
        }
    };

    struct PrefabInstanceObjectCorrespondence
    {
        ObjectId sourceObject;
        ObjectId instanceObject;
    };

    struct PrefabInstanceRecord
    {
        ObjectId instanceRoot;
        ObjectIdentifier sourcePrefab;
        bool generatedReadOnly = false;
        std::vector<PatchOperation> modifications;
        std::vector<ObjectRecord> addedObjects;
        std::vector<PrefabInstanceObjectCorrespondence> correspondence;
        // Added scene-local objects have no source-prefab record to appear in
        // `correspondence`.  Persist their authoring ID to the Scene object
        // ID explicitly so restore and nested expansion do not match them by
        // name or insertion order.
        std::vector<PrefabInstanceObjectCorrespondence> addedCorrespondence;
    };

    class ObjectGraphDocument
    {
    public:
        std::string format = "Nullus.ObjectGraph.Scene";
        // New documents use v2.  The reader and instantiator still accept v1
        // records, where a component simply has no graph-owned `enabled`
        // property and defaults to enabled.
        int version = 2;
        NLS::Guid documentId;
        ObjectId root;
        std::optional<ObjectIdentifier> basePrefab;
        std::vector<ObjectRecord> objects;
        std::vector<PatchOperation> overrides;
        std::vector<PrefabInstanceRecord> prefabInstances;

        template<class Visitor>
        void VisitAssetReferences(Visitor&& visit,
            const std::function<void(Core::AssetReference)>& visitReflected = {}) const
        {
            const auto visitReference = [&](const ObjectIdentifier& reference,
                const ObjectRecord* object, std::string_view field, std::string_view property)
            {
                if (reference.IsAsset())
                    visit(reference, object, field, property);
            };
            const auto visitValue = [&](const auto& self, const PropertyValue& value, meta::Type type, const meta::AssetReference* layout, const ObjectRecord* object, std::string_view field, std::string_view property) -> void
            {
                if (const auto* fields = visitReflected ? value.ReferenceLayout(type, layout) : nullptr)
                {
                    auto reference = value.ReadAssetReference(*fields);
                    if (!reference.Empty())
                    {
                        visitReflected(std::move(reference));
                        return;
                    }
                }

                switch (value.GetKind())
                {
                    case PropertyValue::Kind::ObjectReference:
                        visitReference(value.GetObjectReference(), object, field, property);
                        break;
                    case PropertyValue::Kind::Array:
                        for (const auto& item : value.GetArray())
                            self(self, item, type.GetArrayType(), layout, object, field, property);
                        break;
                    case PropertyValue::Kind::Object:
                        for (const auto& [name, item] : value.GetObject())
                        {
                            const auto& child = type.GetField(name);
                            self(self, item, child.GetType(), child.GetMeta().GetProperty<meta::AssetReference>(), object, field, name);
                        }
                        break;
                    default:
                        break;
                }
            };
            const auto visitProperty = [&](const ObjectRecord* object, const std::string& name, const PropertyValue& value)
            {
                const auto type = visitReflected && object
                    ? meta::Type::GetFromName(object->typeName) : meta::Type{};
                const auto& field = type.GetField(name);
                visitValue(visitValue, value, field.GetType(), field.GetMeta().GetProperty<meta::AssetReference>(),
                    object, name, name);
            };
            const auto visitObjects = [&](const std::vector<ObjectRecord>& records)
            {
                for (const auto& object : records)
                {
                    if (!IsReferenceableRecordState(object.state))
                        continue;
                    for (const auto& property : object.properties)
                        visitProperty(&object, property.name, property.value);
                }
            };
            const auto visitPatches = [&](const std::vector<PatchOperation>& patches)
            {
                for (const auto& patch : patches)
                {
                    if (patch.type == PatchOperationType::ReplaceProperty)
                        visitProperty(nullptr, patch.property, patch.value);
                }
            };

            visitObjects(objects);
            if (basePrefab)
                visitReference(*basePrefab, nullptr, "basePrefab", "basePrefab");
            visitPatches(overrides);
            for (const auto& instance : prefabInstances)
            {
                visitReference(instance.sourcePrefab, nullptr, "nestedPrefab", "nestedPrefab");
                visitObjects(instance.addedObjects);
                visitPatches(instance.modifications);
            }
        }

        static ObjectIdentifier MakeLocalObjectReference(const ObjectRecord& object)
        {
            return ObjectIdentifier::LocalObject(object.localIdentifierInFile);
        }

        int64_t GetLocalIdentifierInFileForObject(const ObjectId& id) const
        {
            for (const auto& object : objects)
            {
                if (object.id == id)
                    return object.localIdentifierInFile;
            }
            return 0;
        }

        std::optional<ObjectIdentifier> TryMakeObjectReference(const ObjectId& id) const
        {
            const auto localIdentifierInFile = GetLocalIdentifierInFileForObject(id);
            if (localIdentifierInFile == 0)
                return std::nullopt;
            return ObjectIdentifier::LocalObject(localIdentifierInFile);
        }

        std::optional<ObjectId> ResolveObjectReference(const ObjectIdentifier& reference) const
        {
            if (!reference.IsLocalObject())
                return std::nullopt;

            for (const auto& object : objects)
            {
                if (object.state == ObjectRecordState::Removed)
                    continue;
                if (object.localIdentifierInFile == reference.localIdentifierInFile)
                    return object.id;
            }
            return std::nullopt;
        }

        SerializationDiagnosticList Validate() const
        {
            SerializationDiagnosticList diagnostics;
            std::unordered_map<ObjectId, size_t> indexById;
            std::unordered_map<int64_t, ObjectId> objectIdByFileID;
            std::unordered_set<ObjectId> removedObjectIds;
            std::unordered_set<int64_t> removedFileIDs;

            for (size_t index = 0; index < objects.size(); ++index)
            {
                const auto& object = objects[index];
                if (object.state == ObjectRecordState::Removed)
                {
                    removedObjectIds.insert(object.id);
                    if (object.localIdentifierInFile != 0)
                        removedFileIDs.insert(object.localIdentifierInFile);
                    continue;
                }
                if (!IsReferenceableRecordState(object.state))
                    continue;

                if (!object.id.IsValid())
                {
                    AddError(diagnostics, SerializationDiagnosticCode::InvalidGuid, "Object record has an invalid id.");
                    continue;
                }

                if (!indexById.emplace(object.id, index).second)
                {
                    AddError(diagnostics, SerializationDiagnosticCode::DuplicateObjectId, "Object graph contains duplicate object ids.");
                }

                if (object.localIdentifierInFile == 0)
                {
                    AddError(diagnostics, SerializationDiagnosticCode::InvalidPropertyType, "Object record has a missing fileID.");
                }
                else if (!objectIdByFileID.emplace(object.localIdentifierInFile, object.id).second)
                {
                    AddError(diagnostics, SerializationDiagnosticCode::DuplicateObjectId, "Object graph contains duplicate fileID values.");
                }
            }

            if (!root.IsValid() || indexById.find(root) == indexById.end())
            {
                AddError(diagnostics, SerializationDiagnosticCode::MissingObject, "Object graph root is missing.");
            }

            if (basePrefab.has_value())
                ValidateAssetReference(*basePrefab, diagnostics);

            const auto validatePatchTarget = [&](const PatchOperation& operation,
                const char* context)
            {
                if (!operation.target.IsValid() || indexById.find(operation.target) != indexById.end())
                    return;

                const auto historical = removedObjectIds.contains(operation.target);
                AddError(
                    diagnostics,
                    historical
                        ? SerializationDiagnosticCode::HistoricalReference
                        : SerializationDiagnosticCode::MissingObject,
                    historical
                        ? std::string(context) + " targets an object removed from the scene history."
                        : std::string(context) + " targets a missing object.");
            };
            const auto validatePatchObject = [&](const PatchOperation& operation,
                const char* context)
            {
                if (!operation.object.IsValid() ||
                    indexById.find(operation.object) != indexById.end())
                    return;

                const auto historical = removedObjectIds.contains(operation.object);
                AddError(
                    diagnostics,
                    historical
                        ? SerializationDiagnosticCode::HistoricalReference
                        : SerializationDiagnosticCode::MissingObject,
                    historical
                        ? std::string(context) + " references an object removed from the scene history."
                        : std::string(context) + " references a missing object.");
            };
            for (const auto& operation : overrides)
            {
                if (format != "Nullus.ObjectGraph.Prefab")
                {
                    validatePatchTarget(operation, "Object graph override");
                    if (operation.type == PatchOperationType::InsertOwned ||
                        operation.type == PatchOperationType::RemoveOwned ||
                        operation.type == PatchOperationType::MoveOwned)
                    {
                        validatePatchObject(operation, "Object graph override");
                    }
                }
                ValidateReferences(
                    operation.value,
                    indexById,
                    objectIdByFileID,
                    diagnostics,
                    &removedObjectIds,
                    &removedFileIDs);
            }

            for (const auto& prefabInstance : prefabInstances)
            {
                if (!prefabInstance.instanceRoot.IsValid() ||
                    indexById.find(prefabInstance.instanceRoot) == indexById.end())
                {
                    const auto historical = removedObjectIds.contains(prefabInstance.instanceRoot);
                    AddError(
                        diagnostics,
                        historical
                            ? SerializationDiagnosticCode::HistoricalReference
                            : SerializationDiagnosticCode::MissingObject,
                        historical
                            ? "Prefab instance root refers to an object removed from the scene history."
                            : "Prefab instance root is missing.");
                }

                ValidateAssetReference(prefabInstance.sourcePrefab, diagnostics);

                for (const auto& mapping : prefabInstance.correspondence)
                {
                    if (!mapping.sourceObject.IsValid() || !mapping.instanceObject.IsValid())
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::InvalidGuid, "Prefab instance correspondence has an invalid object id.");
                        continue;
                    }

                    if (indexById.find(mapping.instanceObject) == indexById.end())
                    {
                        AddError(
                            diagnostics,
                            removedObjectIds.contains(mapping.instanceObject)
                                ? SerializationDiagnosticCode::HistoricalReference
                                : SerializationDiagnosticCode::MissingObject,
                            removedObjectIds.contains(mapping.instanceObject)
                                ? "Prefab instance correspondence targets an object removed from the scene history."
                                : "Prefab instance correspondence targets a missing scene object.");
                    }
                }

                std::unordered_set<ObjectId> addedObjectIds;
                auto embeddedIndexById = indexById;
                auto embeddedObjectIdByFileID = objectIdByFileID;
                for (const auto& mapping : prefabInstance.correspondence)
                {
                    if (!mapping.sourceObject.IsValid() || !mapping.instanceObject.IsValid())
                        continue;

                    const auto target = indexById.find(mapping.instanceObject);
                    if (target == indexById.end())
                        continue;

                    embeddedIndexById.emplace(mapping.sourceObject, target->second);
                    const auto sourceFileID = MakeLocalIdentifierInFile(mapping.sourceObject);
                    if (sourceFileID != 0)
                        embeddedObjectIdByFileID.emplace(sourceFileID, mapping.sourceObject);
                }
                for (size_t addedIndex = 0u; addedIndex < prefabInstance.addedObjects.size(); ++addedIndex)
                {
                    const auto& addedObject = prefabInstance.addedObjects[addedIndex];
                    if (!IsReferenceableRecordState(addedObject.state))
                        continue;

                    if (!addedObject.id.IsValid())
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::InvalidGuid, "Prefab instance added object has an invalid id.");
                        continue;
                    }

                    if (!addedObjectIds.insert(addedObject.id).second)
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::DuplicateObjectId, "Prefab instance contains duplicate added object ids.");
                    }
                    else if (indexById.find(addedObject.id) != indexById.end())
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::DuplicateObjectId, "Prefab instance added object duplicates a scene object id.");
                    }

                    if (addedObject.localIdentifierInFile == 0)
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::InvalidPropertyType, "Prefab instance added object has a missing fileID.");
                    }
                    else
                    {
                        const auto existingFileID = embeddedObjectIdByFileID.find(addedObject.localIdentifierInFile);
                        if (existingFileID != embeddedObjectIdByFileID.end() && existingFileID->second != addedObject.id)
                        {
                            AddError(diagnostics, SerializationDiagnosticCode::DuplicateObjectId, "Prefab instance added object duplicates a fileID value.");
                        }
                        else
                        {
                            embeddedObjectIdByFileID.emplace(addedObject.localIdentifierInFile, addedObject.id);
                        }
                    }

                    embeddedIndexById.emplace(addedObject.id, addedIndex);
                }

                for (const auto& operation : prefabInstance.modifications)
                {
                    if (operation.type == PatchOperationType::InsertOwned &&
                        operation.object.IsValid() &&
                        addedObjectIds.find(operation.object) == addedObjectIds.end() &&
                        indexById.find(operation.object) == indexById.end())
                    {
                        const auto historical = removedObjectIds.contains(operation.object);
                        AddError(
                            diagnostics,
                            historical
                                ? SerializationDiagnosticCode::HistoricalReference
                                : SerializationDiagnosticCode::MissingObject,
                            historical
                                ? "Prefab instance insert operation targets an object removed from the scene history."
                                : "Prefab instance insert operation targets a missing added object.");
                    }
                }

                for (const auto& addedObject : prefabInstance.addedObjects)
                {
                    if (!IsReferenceableRecordState(addedObject.state))
                        continue;

                    for (const auto& property : addedObject.properties)
                        ValidateReferences(
                            property.value,
                            embeddedIndexById,
                            embeddedObjectIdByFileID,
                            diagnostics,
                            &removedObjectIds,
                            &removedFileIDs);
                }

                std::unordered_set<ObjectId> addedCorrespondenceTargets;
                for (const auto& mapping : prefabInstance.addedCorrespondence)
                {
                    if (!mapping.sourceObject.IsValid() || !mapping.instanceObject.IsValid())
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::InvalidGuid,
                            "Prefab added-object correspondence has an invalid object id.");
                        continue;
                    }

                    if (addedObjectIds.find(mapping.sourceObject) == addedObjectIds.end())
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::MissingObject,
                            "Prefab added-object correspondence references a missing added object.");
                    }
                    if (indexById.find(mapping.instanceObject) == indexById.end())
                    {
                        AddError(
                            diagnostics,
                            removedObjectIds.contains(mapping.instanceObject)
                                ? SerializationDiagnosticCode::HistoricalReference
                                : SerializationDiagnosticCode::MissingObject,
                            removedObjectIds.contains(mapping.instanceObject)
                                ? "Prefab added-object correspondence targets an object removed from the scene history."
                                : "Prefab added-object correspondence targets a missing scene object.");
                    }
                    if (!addedCorrespondenceTargets.insert(mapping.instanceObject).second)
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::DuplicateObjectId,
                            "Prefab added-object correspondence targets the same scene object more than once.");
                    }
                }
            }

            for (const auto& object : objects)
            {
                if (!IsReferenceableRecordState(object.state))
                    continue;

                for (const auto& property : object.properties)
                {
                    if (!IsInstantiableRecordState(object.state) &&
                        property.value.GetKind() == PropertyValue::Kind::OwnedReference)
                    {
                        continue;
                    }

                    ValidateReferences(
                        property.value,
                        indexById,
                        objectIdByFileID,
                        diagnostics,
                        &removedObjectIds,
                        &removedFileIDs);
                }
            }

            if (root.IsValid() && indexById.find(root) != indexById.end())
                ValidateOwnership(indexById, diagnostics);

            return diagnostics;
        }

    private:
        static void AddError(
            SerializationDiagnosticList& diagnostics,
            SerializationDiagnosticCode code,
            std::string message)
        {
            diagnostics.Add({code, SerializationDiagnosticSeverity::Error, std::move(message)});
        }

        static void ValidateAssetReference(
            const ObjectIdentifier& reference,
            SerializationDiagnosticList& diagnostics)
        {
            if (!IsKnownFileType(reference.fileType))
            {
                AddError(diagnostics, SerializationDiagnosticCode::MissingAsset, "Object graph contains an invalid object reference file type.");
                return;
            }

            if (!reference.IsAsset())
            {
                AddError(diagnostics, SerializationDiagnosticCode::MissingAsset, "Object graph contains an invalid asset reference.");
            }
        }

        static void ValidateReferences(
            const PropertyValue& value,
            const std::unordered_map<ObjectId, size_t>& indexById,
            const std::unordered_map<int64_t, ObjectId>& objectIdByFileID,
            SerializationDiagnosticList& diagnostics,
            const std::unordered_set<ObjectId>* removedObjectIds = nullptr,
            const std::unordered_set<int64_t>* removedFileIDs = nullptr)
        {
            switch (value.GetKind())
            {
            case PropertyValue::Kind::OwnedReference:
                if (!value.GetObjectId().IsValid() || indexById.find(value.GetObjectId()) == indexById.end())
                {
                    const auto historical = removedObjectIds != nullptr &&
                        removedObjectIds->contains(value.GetObjectId());
                    AddError(
                        diagnostics,
                        historical
                            ? SerializationDiagnosticCode::HistoricalReference
                            : SerializationDiagnosticCode::DanglingReference,
                        historical
                            ? "Object graph contains a reference to an object removed from the scene history: " +
                                value.GetObjectId().GetGuid().ToString()
                            : "Object graph contains a missing object reference: " +
                                value.GetObjectId().GetGuid().ToString());
                }
                break;
            case PropertyValue::Kind::ObjectReference:
            {
                const auto& reference = value.GetObjectReference();
                if (!IsKnownFileType(reference.fileType))
                {
                    AddError(diagnostics, SerializationDiagnosticCode::MissingAsset, "Object graph contains an invalid object reference file type.");
                    break;
                }
                if (!reference.IsValid())
                {
                    if (reference.guid.IsValid() ||
                        reference.fileType != FileType::NonAssetType ||
                        !reference.filePath.empty())
                    {
                        AddError(diagnostics, SerializationDiagnosticCode::MissingAsset, "Object graph contains an invalid asset reference.");
                    }
                    break;
                }
                if (reference.IsAsset())
                    break;
                if (reference.localIdentifierInFile == 0 || objectIdByFileID.find(reference.localIdentifierInFile) == objectIdByFileID.end())
                {
                    const auto historical = removedFileIDs != nullptr &&
                        removedFileIDs->contains(reference.localIdentifierInFile);
                    AddError(
                        diagnostics,
                        historical
                            ? SerializationDiagnosticCode::HistoricalReference
                            : SerializationDiagnosticCode::DanglingReference,
                        historical
                            ? "Object graph contains a local reference to an object removed from the scene history: " +
                                std::to_string(reference.localIdentifierInFile)
                            : "Object graph contains a missing object reference: fileID " +
                                std::to_string(reference.localIdentifierInFile));
                }
                break;
            }
            case PropertyValue::Kind::Array:
                for (const auto& item : value.GetArray())
                    ValidateReferences(item, indexById, objectIdByFileID, diagnostics, removedObjectIds, removedFileIDs);
                break;
            case PropertyValue::Kind::Object:
                for (const auto& property : value.GetObject())
                    ValidateReferences(property.second, indexById, objectIdByFileID, diagnostics, removedObjectIds, removedFileIDs);
                break;
            default:
                break;
            }
        }

        void ValidateOwnership(
            const std::unordered_map<ObjectId, size_t>& indexById,
            SerializationDiagnosticList& diagnostics) const
        {
            std::unordered_map<ObjectId, std::vector<ObjectId>> ownedChildren;
            for (const auto& object : objects)
            {
                if (!IsInstantiableRecordState(object.state))
                    continue;

                for (const auto& property : object.properties)
                    CollectOwnedReferences(object.id, property.value, ownedChildren);
            }

            std::unordered_set<ObjectId> reachable;
            std::unordered_set<ObjectId> visiting;
            TraverseOwnership(root, ownedChildren, reachable, visiting, diagnostics);

            for (const auto& object : objects)
            {
                if (!IsInstantiableRecordState(object.state))
                    continue;

                if (!object.id.IsValid())
                    continue;

                if (reachable.find(object.id) == reachable.end())
                    AddError(diagnostics, SerializationDiagnosticCode::OrphanedOwnedObject, "Object graph contains an owned object unreachable from root.");
            }
        }

        static void CollectOwnedReferences(
            const ObjectId& owner,
            const PropertyValue& value,
            std::unordered_map<ObjectId, std::vector<ObjectId>>& ownedChildren)
        {
            switch (value.GetKind())
            {
            case PropertyValue::Kind::OwnedReference:
                ownedChildren[owner].push_back(value.GetObjectId());
                break;
            case PropertyValue::Kind::Array:
                for (const auto& item : value.GetArray())
                    CollectOwnedReferences(owner, item, ownedChildren);
                break;
            case PropertyValue::Kind::Object:
                for (const auto& property : value.GetObject())
                    CollectOwnedReferences(owner, property.second, ownedChildren);
                break;
            default:
                break;
            }
        }

        static void TraverseOwnership(
            const ObjectId& id,
            const std::unordered_map<ObjectId, std::vector<ObjectId>>& ownedChildren,
            std::unordered_set<ObjectId>& reachable,
            std::unordered_set<ObjectId>& visiting,
            SerializationDiagnosticList& diagnostics)
        {
            if (visiting.find(id) != visiting.end())
            {
                AddError(diagnostics, SerializationDiagnosticCode::OwnershipCycle, "Object graph contains an ownership cycle.");
                return;
            }

            if (!reachable.insert(id).second)
                return;

            visiting.insert(id);
            const auto foundChildren = ownedChildren.find(id);
            if (foundChildren != ownedChildren.end())
            {
                for (const auto& childId : foundChildren->second)
                    TraverseOwnership(childId, ownedChildren, reachable, visiting, diagnostics);
            }
            visiting.erase(id);
        }
    };

    // A graph can be materialized in a different identity namespace (for
    // example, when a Prefab is instantiated into a Scene).  Keep the two
    // parts of that operation together: ObjectId values identify records and
    // fileIDs are what serialized local ObjectReferences carry.  Callers must
    // provide both mappings for identities whose fileID is intentionally
    // preserved; unmapped values are left unchanged so newly-created objects
    // retain the IDs assigned by the destination graph.
    struct ObjectGraphReferenceRemap
    {
        std::unordered_map<ObjectId, ObjectId> objectIds;
        std::unordered_map<int64_t, int64_t> localIdentifiers;

        [[nodiscard]] bool Empty() const noexcept
        {
            return objectIds.empty() && localIdentifiers.empty();
        }
    };

    class ObjectGraphReferenceRemapper
    {
    public:
        [[nodiscard]] static PropertyValue RemapValue(
            PropertyValue value,
            const ObjectGraphReferenceRemap& remap)
        {
            switch (value.GetKind())
            {
            case PropertyValue::Kind::OwnedReference:
                if (const auto found = remap.objectIds.find(value.GetObjectId());
                    found != remap.objectIds.end())
                {
                    value = PropertyValue::OwnedReference(found->second);
                }
                break;
            case PropertyValue::Kind::ObjectReference:
            {
                auto& reference = value.GetMutableObjectReference();
                if (reference.IsLocalObject())
                {
                    if (const auto found = remap.localIdentifiers.find(reference.localIdentifierInFile);
                        found != remap.localIdentifiers.end())
                    {
                        reference.localIdentifierInFile = found->second;
                    }
                }
                break;
            }
            case PropertyValue::Kind::Array:
                for (auto& item : value.GetMutableArray())
                    item = RemapValue(std::move(item), remap);
                break;
            case PropertyValue::Kind::Object:
                for (auto& item : value.GetMutableObject())
                    item.second = RemapValue(std::move(item.second), remap);
                break;
            default:
                break;
            }
            return value;
        }

        // Apply an identity remap to every object-bearing slot in a document.
        // Asset ObjectIdentifiers are deliberately untouched: their local ID
        // belongs to the referenced asset and must never be confused with the
        // destination Scene/Prefab namespace.
        static void Apply(
            ObjectGraphDocument& document,
            const ObjectGraphReferenceRemap& remap)
        {
            if (remap.Empty())
                return;

            const auto mapObject = [&remap](const ObjectId& id)
            {
                if (const auto found = remap.objectIds.find(id); found != remap.objectIds.end())
                    return found->second;
                return id;
            };
            const auto mapLocal = [&remap](const int64_t localIdentifier)
            {
                if (const auto found = remap.localIdentifiers.find(localIdentifier);
                    found != remap.localIdentifiers.end())
                {
                    return found->second;
                }
                return localIdentifier;
            };
            const auto remapRecord = [&](ObjectRecord& record)
            {
                record.id = mapObject(record.id);
                record.localIdentifierInFile = mapLocal(record.localIdentifierInFile);
                for (auto& property : record.properties)
                    property.value = RemapValue(std::move(property.value), remap);
            };

            document.root = mapObject(document.root);
            for (auto& object : document.objects)
                remapRecord(object);

            for (auto& operation : document.overrides)
            {
                operation.target = mapObject(operation.target);
                operation.object = mapObject(operation.object);
                operation.value = RemapValue(std::move(operation.value), remap);
            }

            for (auto& instance : document.prefabInstances)
            {
                instance.instanceRoot = mapObject(instance.instanceRoot);
                for (auto& operation : instance.modifications)
                {
                    operation.target = mapObject(operation.target);
                    operation.object = mapObject(operation.object);
                    operation.value = RemapValue(std::move(operation.value), remap);
                }
                for (auto& object : instance.addedObjects)
                    remapRecord(object);
                for (auto& correspondence : instance.correspondence)
                {
                    correspondence.sourceObject = mapObject(correspondence.sourceObject);
                    correspondence.instanceObject = mapObject(correspondence.instanceObject);
                }
                for (auto& correspondence : instance.addedCorrespondence)
                {
                    correspondence.sourceObject = mapObject(correspondence.sourceObject);
                    correspondence.instanceObject = mapObject(correspondence.instanceObject);
                }
            }
        }
    };
    } // namespace NLS::Engine
