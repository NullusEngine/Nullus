#pragma once

#include <array>
#include <optional>
#include <stdexcept>
#include <string>

#include "Reflection/Field.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Serialize/ObjectRef.h"
#include "Serialize/ObjectRefResourceTypes.h"
#include "GameObject.h"
#include "Components/Component.h"
#include "Components/RigidbodyComponent.h"
#include "Components/Rigidbody2DComponent.h"

namespace NLS::Engine
{
    namespace Internal
    {
        enum class ObjectRefApplyResult
        {
            Applied,
            ShapeMismatch
        };

        struct ObjectRefObjectGraphHandler
        {
            NLS::meta::Type valueType;
            PropertyValue (*serializeValue)(const NLS::meta::Variant& value);
            std::optional<NLS::meta::Variant> (*deserializeValue)(const ObjectIdentifier& identifier);
            ObjectRefApplyResult (*applyValue)(
                NLS::meta::Variant& instance,
                const NLS::meta::Field& field,
                const PropertyValue& value);
            ObjectRefApplyResult (*applyArray)(
                NLS::meta::Variant& instance,
                const NLS::meta::Field& field,
                const PropertyValue& value);
        };

        // Accepts both spellings so documents written before the
        // PPtr -> ObjectRef rename keep deserializing.
        inline bool IsObjectRefTypeName(const NLS::meta::Type& type)
        {
            const auto name = type.GetName();
            return name.rfind("NLS::Engine::ObjectRef<", 0) == 0 ||
                name.rfind("NLS::Engine::PPtr<", 0) == 0;
        }

        inline ObjectIdentifier ToObjectIdentifier(const InstanceID instanceID)
        {
            if (instanceID == InstanceID_None)
                return {};

            ObjectIdentifier identifier;
            if (!PersistentManager::Instance().InstanceIDToObjectIdentifier(instanceID, identifier))
                // engine-style transient object references can be visible at runtime but have no persistent fileID.
                return {};
            return identifier;
        }

        inline std::runtime_error UnsupportedObjectRefTypeError(const NLS::meta::Type& type)
        {
            return std::runtime_error(
                "Unsupported reflected ObjectRef object reference type: " + type.GetName());
        }

        template <typename T>
        PropertyValue SerializeObjectRefValue(const NLS::meta::Variant& value)
        {
            static_assert(
                Detail::IsCompleteObjectTargetV<T>,
                "Reflected ObjectRef object references require Object-derived targets.");
            const auto& reference = value.GetValue<ObjectRef<T>>();
            return PropertyValue::ObjectReference(ToObjectIdentifier(reference.GetInstanceID()));
        }

        template <typename T>
        std::optional<NLS::meta::Variant> DeserializeObjectRefValue(const ObjectIdentifier& identifier)
        {
            static_assert(
                Detail::IsCompleteObjectTargetV<T>,
                "Reflected ObjectRef object references require Object-derived targets.");
            if (!identifier.IsValid())
                return NLS::meta::Variant(ObjectRef<T> {});
            const auto instanceID = PersistentManager::Instance().ObjectIdentifierToInstanceID(identifier);
            if (instanceID == InstanceID_None)
                return std::nullopt;
            return NLS::meta::Variant(ObjectRef<T>(instanceID));
        }

        template <typename T>
        ObjectRefApplyResult ApplyObjectRefValue(
            NLS::meta::Variant& instance,
            const NLS::meta::Field& field,
            const PropertyValue& value)
        {
            static_assert(
                Detail::IsCompleteObjectTargetV<T>,
                "Reflected ObjectRef object references require Object-derived targets.");
            if (value.GetKind() != PropertyValue::Kind::ObjectReference)
                return ObjectRefApplyResult::ShapeMismatch;

            ObjectRef<T> reference(
                PersistentManager::Instance().ObjectIdentifierToInstanceID(value.GetObjectReference()));
            field.SetValue(instance, NLS::meta::Variant(reference, NLS::meta::variant_policy::NoCopy {}));
            return ObjectRefApplyResult::Applied;
        }

        template <typename T>
        ObjectRefApplyResult ApplyObjectRefArray(
            NLS::meta::Variant& instance,
            const NLS::meta::Field& field,
            const PropertyValue& value)
        {
            static_assert(
                Detail::IsCompleteObjectTargetV<T>,
                "Reflected ObjectRef object references require Object-derived targets.");
            if (value.GetKind() != PropertyValue::Kind::Array)
                return ObjectRefApplyResult::ShapeMismatch;

            NLS::Array<ObjectRef<T>> references;
            references.reserve(value.GetArray().size());
            for (const auto& item : value.GetArray())
            {
                if (item.GetKind() != PropertyValue::Kind::ObjectReference)
                    return ObjectRefApplyResult::ShapeMismatch;

                references.push_back(
                    ObjectRef<T>(
                        PersistentManager::Instance().ObjectIdentifierToInstanceID(item.GetObjectReference())));
            }

            field.SetValue(instance, NLS::meta::Variant(references, NLS::meta::variant_policy::NoCopy {}));
            return ObjectRefApplyResult::Applied;
        }

        template <typename T>
        ObjectRefObjectGraphHandler MakeObjectRefObjectGraphHandler()
        {
            static_assert(
                Detail::IsCompleteObjectTargetV<T>,
                "Reflected ObjectRef object references require Object-derived targets.");
            const auto valueType = NLS_TYPEOF(ObjectRef<T>);
            if (!valueType.IsValid())
                throw UnsupportedObjectRefTypeError(NLS::meta::Type::Invalid());

            return {
                valueType,
                &SerializeObjectRefValue<T>,
                &DeserializeObjectRefValue<T>,
                &ApplyObjectRefValue<T>,
                &ApplyObjectRefArray<T>
            };
        }

        inline const std::array<ObjectRefObjectGraphHandler, kObjectRefResourceTargetCount + 4>& GetObjectRefObjectGraphHandlers()
        {
            static const std::array<ObjectRefObjectGraphHandler, kObjectRefResourceTargetCount + 4> handlers = {
                MakeObjectRefObjectGraphHandler<GameObject>(),
                MakeObjectRefObjectGraphHandler<Component>(),
                MakeObjectRefObjectGraphHandler<RigidbodyComponent>(),
                MakeObjectRefObjectGraphHandler<Rigidbody2DComponent>(),
#define NLS_ENGINE_SERIALIZE_MAKE_OBJECT_REF_OBJECT_GRAPH_HANDLER(type, label, artifactType, subAssetPrefix) MakeObjectRefObjectGraphHandler<type>(),
                NLS_ENGINE_SERIALIZE_OBJECT_REF_RESOURCE_TARGETS(NLS_ENGINE_SERIALIZE_MAKE_OBJECT_REF_OBJECT_GRAPH_HANDLER)
#undef NLS_ENGINE_SERIALIZE_MAKE_OBJECT_REF_OBJECT_GRAPH_HANDLER
            };
            return handlers;
        }

        inline const ObjectRefObjectGraphHandler* FindObjectRefObjectGraphHandler(const NLS::meta::Type& type)
        {
            for (const auto& handler : GetObjectRefObjectGraphHandlers())
            {
                if (handler.valueType == type)
                    return &handler;
            }
            return nullptr;
        }

        inline PropertyValue SerializeObjectRefValueOrThrow(const NLS::meta::Variant& value)
        {
            const auto type = value.GetType();
            const auto* handler = FindObjectRefObjectGraphHandler(type);
            if (handler == nullptr)
                throw UnsupportedObjectRefTypeError(type);
            return handler->serializeValue(value);
        }

        inline ObjectRefApplyResult ApplyObjectRefValueOrThrow(
            NLS::meta::Variant& instance,
            const NLS::meta::Field& field,
            const PropertyValue& value)
        {
            const auto fieldType = field.GetType();
            const auto* handler = FindObjectRefObjectGraphHandler(fieldType);
            if (handler == nullptr)
                throw UnsupportedObjectRefTypeError(fieldType);
            return handler->applyValue(instance, field, value);
        }

        inline ObjectRefApplyResult ApplyObjectRefArrayOrThrow(
            NLS::meta::Variant& instance,
            const NLS::meta::Field& field,
            const PropertyValue& value)
        {
            const auto elementType = field.GetType().GetArrayType();
            const auto* handler = FindObjectRefObjectGraphHandler(elementType);
            if (handler == nullptr)
                throw UnsupportedObjectRefTypeError(elementType);
            return handler->applyArray(instance, field, value);
        }
    }
}
