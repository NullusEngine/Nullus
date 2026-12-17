#pragma once

#include "Serialize/PersistentManager.h"
#include "Reflection/TypeConfig.h"

#include <type_traits>

namespace NLS::Engine
{
    namespace Detail
    {
        template <typename T, typename = void>
        struct IsCompleteObjectTarget : std::false_type
        {
        };

        template <typename T>
        struct IsCompleteObjectTarget<T, std::void_t<decltype(sizeof(std::remove_cv_t<T>))>>
            : std::bool_constant<std::is_base_of_v<NLS::Object, std::remove_cv_t<T>>>
        {
        };

        template <typename T>
        inline constexpr bool IsCompleteObjectTargetV = IsCompleteObjectTarget<T>::value;
    }

    template <typename T>
        requires Detail::IsCompleteObjectTargetV<T>
    class ObjectRef
    {
    public:
        ObjectRef() = default;
        explicit ObjectRef(InstanceID instanceID)
            : m_instanceID(instanceID)
        {
        }
        explicit ObjectRef(const T* object)
        {
            AssignObject(object);
        }

        InstanceID GetInstanceID() const
        {
            return m_instanceID;
        }

        /// <summary>
        /// Generation captured when the reference was bound to a live object.
        /// Serialization never writes this: it is runtime-only state that lets
        /// Get() reject a reference whose target slot was recycled.
        /// </summary>
        uint32_t GetGeneration() const
        {
            return m_generation;
        }

        void SetInstanceID(InstanceID instanceID)
        {
            m_instanceID = instanceID;
            // A raw ID carries no generation information, so a rebind through
            // the serialized path must not pretend the target is still alive.
            m_generation = 0u;
        }

        /// <summary>
        /// Binds from a serialized identifier. The generation is deliberately
        /// left unverified until an object later claims that InstanceID.
        /// </summary>
        void SetInstanceIDWithGeneration(InstanceID instanceID, uint32_t generation)
        {
            m_instanceID = instanceID;
            m_generation = generation;
        }

        void AssignObject(const T* object)
        {
            m_instanceID = object != nullptr ? object->GetInstanceID() : InstanceID_None;
            m_generation = object != nullptr ? object->GetGeneration() : 0u;
        }

        ObjectRef& operator=(const T* object)
        {
            AssignObject(object);
            return *this;
        }

        bool IsNull() const
        {
            return m_instanceID == InstanceID_None;
        }

        bool IsValid() const
        {
            return Get() != nullptr;
        }

        T* Get() const
        {
            // A reference loaded from a document carries only the InstanceID.
            // Generation 0 means "not bound to a live object yet", so fall back
            // to the ID lookup the loader relies on. A reference bound in
            // memory records the generation and is rejected once the slot is
            // recycled.
            if (m_generation != 0u)
            {
                return NLS::Object::HandleToPointer<std::remove_cv_t<T>>(
                    NLS::Object::Handle{m_instanceID, m_generation});
            }

            return NLS::Object::IDToPointer<std::remove_cv_t<T>>(m_instanceID);
        }

        operator T*() const
        {
            return Get();
        }

        T* operator->() const
        {
            return Get();
        }

        T& operator*() const
        {
            return *Get();
        }

        bool operator==(const ObjectRef& other) const
        {
            return m_instanceID == other.m_instanceID;
        }

        bool operator!=(const ObjectRef& other) const
        {
            return !(*this == other);
        }

        bool operator<(const ObjectRef& other) const
        {
            return m_instanceID < other.m_instanceID;
        }

        static const char* StaticMetaTypeName()
        {
            static const std::string name = std::string("NLS::Engine::ObjectRef<") + GetObjectRefElementTypeName<T>() + ">";
            return name.c_str();
        }

        static NLS::meta::TypeKey StaticMetaTypeKey()
        {
            return NLS::meta::MakeTypeKey(StaticMetaTypeName());
        }

        // Legacy spelling accepted during the PPtr -> ObjectRef migration. It
        // keeps reading old generated keys and hand-authored asset text from
        // failing while the rename rolls out.
        static const char* LegacyStaticMetaTypeName()
        {
            static const std::string name = std::string("NLS::Engine::PPtr<") + GetObjectRefElementTypeName<T>() + ">";
            return name.c_str();
        }

    private:
        template <typename U>
        static const char* GetObjectRefElementTypeName()
        {
            using Clean = std::remove_cv_t<std::remove_pointer_t<std::remove_reference_t<U>>>;
            if (const auto* name = NLS::meta::GetStaticTypeName<Clean>())
                return name;
            return typeid(Clean).name();
        }

        InstanceID m_instanceID = InstanceID_None;
        // 0 means "unbound": the reference came from a serialized identifier
        // and has to resolve by InstanceID alone.
        uint32_t m_generation = 0u;
    };
}
