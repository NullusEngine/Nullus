#pragma once

#include <string>
#include <stdexcept>
#include <unordered_map>
#include <functional>
#include <optional>

#include "Components/Component.h"
#include "GameObject.h"
#include "Math/Quaternion.h"
#include "Math/Vector3.h"
#include "Reflection/Field.h"
#include "Rendering/ExternalReflection.h"
#include "Rendering/Resources/Material.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Serialize/ObjectGraphObjectRef.h"
#include "Serialize/ObjectRef.h"
#include "Serialize/PrefabDocument.h"
#include "Serialize/ScenePhysicsSettingsSerialization.h"
#include "Serialize/SceneCollisionSettingsSerialization.h"

namespace NLS::Engine
{
    class ObjectGraphSerializer
    {
    public:
        using SceneReferenceMapper = std::function<std::optional<ObjectIdentifier>(InstanceID)>;
        enum class GameObjectOwnershipMode
        {
            SceneFlatList,
            OwnedHierarchy
        };

        static ObjectGraphDocument SerializeScene(const Scene& scene)
        {
            if (scene.IsSerializationReadOnly())
                throw std::runtime_error("Scene contains unresolved plugin types; saving is blocked. Restore the plugin and reload the original document.");
            SerializationContext context(&scene);

            ObjectGraphDocument document;
            document.format = "Nullus.ObjectGraph.Scene";
            document.version = 2;

            const auto sceneId = context.GetId(&scene, "Scene.Root");
            document.documentId = PersistentManager::Instance().FindObjectGraphDocumentId(scene).value_or(sceneId.GetGuid());
            document.root = sceneId;

            ObjectRecord sceneRecord;
            sceneRecord.id = sceneId;
            sceneRecord.localIdentifierInFile = context.GetLocalIdentifier(sceneId);
            sceneRecord.typeName = NLS_TYPEOF(Scene).GetName();
            sceneRecord.debugName = "Scene";

            for (auto* gameObject : scene.GetGameObjects())
            {
                if (!gameObject || gameObject->IsEditorTransient())
                    continue;

                context.GetId(gameObject, "");
            }
            for(auto* gameObject:scene.GetGameObjects())
                if(gameObject&&!gameObject->IsEditorTransient())PreassignComponentIds(*gameObject,context);

            PropertyValue::ArrayValue gameObjects;
            for (auto* gameObject : scene.GetGameObjects())
            {
                if (!gameObject || gameObject->IsEditorTransient())
                    continue;

                const auto objectId = context.GetId(gameObject, "");
                gameObjects.push_back(PropertyValue::OwnedReference(objectId));
                WriteGameObject(*gameObject, objectId, context, document, GameObjectOwnershipMode::SceneFlatList);
            }

            sceneRecord.properties.push_back({"gameObjects", PropertyValue::Array(std::move(gameObjects))});
            sceneRecord.properties.push_back({"physics", WriteScenePhysicsSettings(scene.GetPhysicsSettings())});
            sceneRecord.properties.push_back({"collisionFiltering",WriteSceneCollisionSettings(GetSceneCollisionSettings(scene))});
            document.objects.push_back(std::move(sceneRecord));
            return document;
        }

        static PrefabDocument SerializePrefab(const GameObject& root)
        { return SerializePrefabImpl(root, false); }

        // A hierarchy Undo snapshot retains Scene identities. Publishing a
        // normal Prefab template continues to use the existing template IDs.
        static PrefabDocument SerializeSceneSubtree(const GameObject& root)
        { return SerializePrefabImpl(root, true); }

        static ObjectRecord SerializeObjectRecord(const NLS::Object& object, ObjectId objectId,const SceneReferenceMapper& mapper = {})
        {
            const auto type = object.GetType();
            ObjectRecord record;
            record.id = objectId;
            record.localIdentifierInFile = MakeLocalIdentifierInFile(objectId);
            record.typeName = type.IsValid() ? type.GetName() : object.GetObjectTypeName();
            record.debugName = record.typeName;
            if (const auto* component = dynamic_cast<const Component*>(&object);
                component == nullptr || !component->SerializeObjectGraphProperties(record.properties))
            {
                if (type.IsValid())
                    WriteReflectedFields(object, type, record,mapper);
            }

            // `enabled` is deliberately graph-owned rather than reflected: it
            // belongs to every component, including components that serialize
            // their own payload (such as ScriptComponent).  Older v1 graphs do
            // not carry it and therefore retain Component's default `true` on
            // load.
            if (const auto* component = dynamic_cast<const Component*>(&object))
                record.properties.push_back({"enabled", PropertyValue::Bool(component->IsSelfEnabled())});
            return record;
        }

    private:
        static PrefabDocument SerializePrefabImpl(const GameObject& root, bool preserveSceneObjectIds)
        {
            if (root.GetScene() && root.GetScene()->IsSerializationReadOnly())
                throw std::runtime_error("Prefab save blocked: source scene contains unresolved plugin types.");
            SerializationContext context(preserveSceneObjectIds ? root.GetScene() : nullptr);
            PrefabDocument prefab;
            prefab.graph.format = "Nullus.ObjectGraph.Prefab";
            prefab.graph.version = 2;
            prefab.graph.documentId = NLS::Guid::NewDeterministic("ObjectGraph.Prefab.Document:" + root.GetName());
            PreassignGameObjectIds(root, context);
            prefab.graph.objects.reserve(context.ObjectCount());
            const auto rootId = context.GetId(&root, "");
            prefab.graph.root = rootId;
            WriteGameObjectRecursive(root, rootId, context, prefab.graph, GameObjectOwnershipMode::OwnedHierarchy);
            return prefab;
        }

        class SerializationContext
        {
        public:
            explicit SerializationContext(const Scene* scene = nullptr) : m_scene(scene)
            {
                if (m_scene) PersistentManager::Instance().PruneObjectGraphIds(*m_scene);
            }
            /// @brief Check whether this graph uses persistent scene identities.
            /// @return True when template labels are unnecessary.
            bool UsesSceneIds() const { return m_scene != nullptr; }

            /// @brief Count preassigned game objects and components.
            /// @return The number of identities assigned in this pass.
            size_t ObjectCount() const { return m_ids.size(); }

            ObjectId GetId(const NLS::Object* object, const std::string& label)
            {
                if (const auto found = m_ids.find(object); found != m_ids.end())
                    return found->second;

                const auto id = m_scene
                    ? PersistentManager::Instance().GetOrCreateObjectGraphId(*m_scene, *object)
                    : ObjectId(NLS::Guid::NewDeterministic(label));
                m_ids.emplace(object, id);
                return id;
            }
            std::optional<ObjectId> FindId(const void* object)const
            {const auto found=m_ids.find(object);return found==m_ids.end()?std::nullopt:std::optional<ObjectId>(found->second);}

            int64_t GetLocalIdentifier(const ObjectId& id) const
            {
                if (m_scene)
                {
                    if (const auto stored = PersistentManager::Instance().FindObjectGraphLocalIdentifier(*m_scene, id))
                        return *stored;
                }
                return MakeLocalIdentifierInFile(id);
            }

        private:
            const Scene* m_scene;
            std::unordered_map<const void*, ObjectId> m_ids;
        };

        static std::string MakeGameObjectLabel(const GameObject& gameObject, size_t index)
        {
            return "GameObject:" + std::to_string(index) + ":" + gameObject.GetName() + ":" + gameObject.GetTag();
        }

        static std::string MakeComponentLabel(const ObjectId& ownerId, const Component& component, size_t index)
        {
            const auto type = component.GetType();
            return "Component:" + ownerId.GetGuid().ToString() + ":" + std::to_string(index) + ":" +
                   (type.IsValid() ? type.GetName() : component.GetObjectTypeName());
        }

        static void WriteGameObject(
            const GameObject& gameObject,
            ObjectId objectId,
            SerializationContext& context,
            ObjectGraphDocument& document,
            GameObjectOwnershipMode ownershipMode)
        {
            auto record = SerializeObjectRecord(gameObject, objectId);
            record.localIdentifierInFile = context.GetLocalIdentifier(objectId);
            record.debugName = gameObject.GetName();
            record.debugPath = "/" + gameObject.GetName();

            if (auto* parent = gameObject.GetParent())
            {
                record.properties.push_back({
                    "parent",
                    PropertyValue::ObjectReference(
                        ObjectIdentifier::LocalObject(context.GetLocalIdentifier(context.GetId(parent, ""))))
                });
            }
            else
                record.properties.push_back({"parent", PropertyValue::Null()});

            PropertyValue::ArrayValue components;
            const auto& sourceComponents = gameObject.GetComponents();
            components.reserve(sourceComponents.size());
            for (size_t index = 0; index < sourceComponents.size(); ++index)
            {
                auto* component = sourceComponents[index].get();
                if (!component)
                    continue;

                const auto componentId = context.GetId(component, "");
                components.push_back(PropertyValue::OwnedReference(componentId));
                WriteComponent(*component, componentId, document,context);
            }
            record.properties.push_back({"components", PropertyValue::Array(std::move(components))});

            if (ownershipMode == GameObjectOwnershipMode::OwnedHierarchy)
            {
                PropertyValue::ArrayValue children;
                children.reserve(gameObject.GetChildren().size());
                for (auto* child : gameObject.GetChildren())
                {
                    if (child)
                        children.push_back(PropertyValue::OwnedReference(context.GetId(child, "")));
                }
                record.properties.push_back({"children", PropertyValue::Array(std::move(children))});
            }

            document.objects.push_back(std::move(record));
        }

        static void PreassignGameObjectIds(const GameObject& root, SerializationContext& context)
        {
            size_t index = 0;
            PreassignGameObjectIdsRecursive(root, context, index);
        }

        static void PreassignGameObjectIdsRecursive(const GameObject& gameObject, SerializationContext& context, size_t& index)
        {
            context.GetId(&gameObject, context.UsesSceneIds() ? std::string{} : MakeGameObjectLabel(gameObject, index));
            ++index;
            PreassignComponentIds(gameObject,context);
            for (auto* child : gameObject.GetChildren())
            {
                if (child)
                    PreassignGameObjectIdsRecursive(*child, context, index);
            }
        }

        static void WriteGameObjectRecursive(
            const GameObject& gameObject,
            ObjectId objectId,
            SerializationContext& context,
            ObjectGraphDocument& document,
            GameObjectOwnershipMode ownershipMode)
        {
            WriteGameObject(gameObject, objectId, context, document, ownershipMode);
            for (auto* child : gameObject.GetChildren())
            {
                if (!child)
                    continue;

                WriteGameObjectRecursive(*child, context.GetId(child, ""), context, document, ownershipMode);
            }
        }

        static void PreassignComponentIds(const GameObject& object, SerializationContext& context)
        {
            const auto owner = context.GetId(&object, "");
            const auto& components = object.GetComponents();
            for (size_t index = 0; index < components.size(); ++index)
            {
                if (const auto* component = components[index].get())
                {
                    const auto label = context.UsesSceneIds() ? std::string{} : MakeComponentLabel(owner, *component, index);
                    context.GetId(component, label);
                }
            }
        }

        static void WriteComponent(const Component& component, ObjectId componentId, ObjectGraphDocument& document,const SerializationContext& context)
        {
            auto record = SerializeObjectRecord(component, componentId,[&context](InstanceID instance)->std::optional<ObjectIdentifier>
            {
                const auto id=context.FindId(NLS::Object::IDToPointer(instance));
                return id?std::optional<ObjectIdentifier>(ObjectIdentifier::LocalObject(context.GetLocalIdentifier(*id))):std::nullopt;
            });
            record.localIdentifierInFile = context.GetLocalIdentifier(componentId);
            document.objects.push_back(std::move(record));
        }

        static void WriteReflectedFields(const NLS::Object& object, const NLS::meta::Type& type, ObjectRecord& record,const SceneReferenceMapper& mapper)
        {
            auto instance = NLS::meta::Variant(
                const_cast<NLS::Object*>(&object),
                NLS::meta::variant_policy::WrapObject {});
            const auto& fields = type.GetFields();
            record.properties.reserve(fields.size() + 3u);
            for (const auto& field : fields)
            {
                const auto value = field.GetValue(instance);
                record.properties.push_back({field.GetName(), ConvertVariantValue(value,mapper)});
            }
        }

        static PropertyValue ConvertVariantValue(const NLS::meta::Variant& value,const SceneReferenceMapper& mapper)
        {
            const auto valueType = value.GetType();
            if (valueType.IsArray())
            {
                PropertyValue::ArrayValue values;
                const auto array = value.GetArray();
                values.reserve(array.Size());
                for (size_t index = 0; index < array.Size(); ++index)
                    values.push_back(ConvertVariantValue(array.GetValue(index),mapper));
                return PropertyValue::Array(std::move(values));
            }
            // Preserve the field order produced by the JSON object codec, including w before x.
            switch (valueType.GetKind())
            {
                case NLS::meta::TypeKind::Vector3:
                {
                    const auto& vector = value.GetValue<Maths::Vector3>();
                    PropertyValue::ObjectValue result;
                    result.reserve(3);
                    result.emplace_back("x", PropertyValue::Number(vector.x));
                    result.emplace_back("y", PropertyValue::Number(vector.y));
                    result.emplace_back("z", PropertyValue::Number(vector.z));
                    return PropertyValue::Object(std::move(result));
                }
                case NLS::meta::TypeKind::Quaternion:
                {
                    const auto& rotation = value.GetValue<Maths::Quaternion>();
                    PropertyValue::ObjectValue result;
                    result.reserve(4);
                    result.emplace_back("w", PropertyValue::Number(rotation.w));
                    result.emplace_back("x", PropertyValue::Number(rotation.x));
                    result.emplace_back("y", PropertyValue::Number(rotation.y));
                    result.emplace_back("z", PropertyValue::Number(rotation.z));
                    return PropertyValue::Object(std::move(result));
                }
                case NLS::meta::TypeKind::Bool:
                    return PropertyValue::Bool(value.GetValue<bool>());
                default:
                    break;
            }

            if (mapper)
            {
                std::optional<InstanceID> instance;
                if (valueType == NLS_TYPEOF(ObjectRef<GameObject>))
                    instance = value.GetValue<ObjectRef<GameObject>>().GetInstanceID();
                else if (valueType == NLS_TYPEOF(ObjectRef<Component>))
                    instance = value.GetValue<ObjectRef<Component>>().GetInstanceID();
                else if (valueType == NLS_TYPEOF(ObjectRef<RigidbodyComponent>))
                    instance = value.GetValue<ObjectRef<RigidbodyComponent>>().GetInstanceID();
                else if (valueType == NLS_TYPEOF(ObjectRef<Rigidbody2DComponent>))
                    instance = value.GetValue<ObjectRef<Rigidbody2DComponent>>().GetInstanceID();
                if (instance)
                    if (const auto reference = mapper(*instance))
                        return PropertyValue::ObjectReference(*reference);
            }
            if (NLS::Engine::Internal::IsObjectRefTypeName(valueType))
                return NLS::Engine::Internal::SerializeObjectRefValueOrThrow(value);

            return ConvertJsonValue(value.SerializeJson().native());
        }

        static PropertyValue ConvertJsonValue(const nlohmann::json& json)
        {
            if (json.is_null())
                return PropertyValue::Null();
            if (json.is_boolean())
                return PropertyValue::Bool(json.get<bool>());
            if (json.is_number_integer())
                return PropertyValue::Integer(json.get<int64_t>());
            if (json.is_number_float())
                return PropertyValue::Number(json.get<double>());
            if (json.is_string())
                return PropertyValue::String(json.get<std::string>());
            if (json.is_array())
            {
                PropertyValue::ArrayValue values;
                values.reserve(json.size());
                for (const auto& item : json)
                    values.push_back(ConvertJsonValue(item));
                return PropertyValue::Array(std::move(values));
            }
            if (json.is_object())
            {
                PropertyValue::ObjectValue values;
                values.reserve(json.size());
                for (const auto& item : json.items())
                    values.push_back({item.key(), ConvertJsonValue(item.value())});
                return PropertyValue::Object(std::move(values));
            }

            return PropertyValue::Null();
        }
    };
}
