#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#include "BaseDef.h"

namespace NLS::meta
{
    class Type;
    struct TypeKey;
}

namespace NLS
{
    using InstanceID = int32_t;
    inline constexpr InstanceID InstanceID_None = 0;

    enum class AwakeFromLoadMode : int32_t
    {
        Default = 0,
        DidLoadFromDisk = 1 << 0,
        DidLoadThreaded = 1 << 1,
        InstantiateOrCreateFromCode = 1 << 2,
        Activate = 1 << 3,
        Animation = 1 << 4,
        WillUnloadAfterWritingBuildData = 1 << 5,
        PersistentManager = DidLoadFromDisk | DidLoadThreaded,
        Invalid = -1
    };

    class NLS_BASE_API Object
    {
    public:
        /// <summary>
        /// Identity handle: an InstanceID plus the generation it was issued
        /// with. InstanceIDs are recycled, so a bare InstanceID cannot tell
        /// a live object apart from a destroyed one whose slot was reused.
        /// </summary>
        struct Handle
        {
            InstanceID instanceID = InstanceID_None;
            uint32_t generation = 0u;

            bool IsValid() const
            {
                return instanceID != InstanceID_None;
            }

            friend bool operator==(const Handle& lhs, const Handle& rhs)
            {
                return lhs.instanceID == rhs.instanceID && lhs.generation == rhs.generation;
            }
            friend bool operator!=(const Handle& lhs, const Handle& rhs) { return !(lhs == rhs); }
        };

        Object();
        explicit Object(InstanceID instanceID);
        Object(const Object&) = delete;
        Object& operator=(const Object&) = delete;
        Object(Object&&) = delete;
        Object& operator=(Object&&) = delete;
        virtual ~Object();

        InstanceID GetInstanceID() const;
        /// <summary>Generation this object was published with.</summary>
        uint32_t GetGeneration() const;
        /// <summary>Handle that stays valid only while this object lives.</summary>
        Handle GetHandle() const;
        bool IsInstanceIDCreated() const;
        meta::Type GetType() const;
        virtual const char* GetObjectTypeName() const;

        /// <summary>
        /// Interned reflection key for this object's concrete type. Defaults to
        /// the key of NLS::Object; generated reflection overrides it with a
        /// compile-time constant so GetType() can skip name hashing.
        /// </summary>
        virtual meta::TypeKey GetObjectTypeKey() const;

        virtual void MainThreadCleanup();
        virtual void ThreadedCleanup();
        virtual void AwakeFromLoad(AwakeFromLoadMode awakeMode);
        virtual void AwakeFromLoadThreaded();
        virtual void CheckConsistency();
        virtual void Reset();
        virtual void SmartReset();

        static Object* IDToPointer(InstanceID instanceID);
        static Object* IDToPointerThreadSafe(InstanceID instanceID);
        static Object* IDToPointerNoThreadCheck(InstanceID instanceID);

        /// <summary>
        /// Typed lookup that rejects a handle whose generation no longer
        /// matches the live object in that slot. Use this whenever a reference
        /// outlives the object it was taken from.
        /// </summary>
        static Object* HandleToPointer(const Handle& handle);
        static Object* HandleToPointerThreadSafe(const Handle& handle);

        /// <summary>True when the handle still refers to a live object.</summary>
        static bool IsHandleAlive(const Handle& handle);
        static void RegisterInstanceID(Object* object);
        static void RegisterInstanceIDNoLock(Object* object);
        static InstanceID ReserveInstanceID();
        static void ReserveInstanceID(InstanceID instanceID);
        static void ReleaseReservedInstanceID(InstanceID instanceID);
        static void AssignInstanceID(Object* object, InstanceID instanceID);
        static void AssignInstanceIDNoLock(Object* object, InstanceID instanceID);
        // Drops the registry entry, reservation and advances the slot generation
        // for one InstanceID. The caller must already hold the registry lock.
        static void ReleaseSlotNoLock(InstanceID instanceID);
        static Object* AllocateAndAssignInstanceID(Object* object);
        static Object* AllocateAndAssignInstanceIDNoLock(Object* object);
        static size_t GetLoadedObjectCount();

        template <typename T>
        static T* IDToPointer(InstanceID instanceID)
        {
            static_assert(std::is_base_of_v<Object, T>, "Object registry lookups require Object-derived types.");
            return dynamic_cast<T*>(IDToPointer(instanceID));
        }

        template <typename T>
        static T* HandleToPointer(const Handle& handle)
        {
            static_assert(std::is_base_of_v<Object, T>, "Object registry lookups require Object-derived types.");
            return dynamic_cast<T*>(HandleToPointer(handle));
        }

    private:
        static InstanceID AllocateInstanceID();
        static void RegisterInstance(Object& object);
        static void UnregisterInstance(const Object& object);
        void SetInstanceID(InstanceID instanceID);

        InstanceID m_instanceID = InstanceID_None;
        uint32_t m_generation = 0u;

#if defined(NLS_ENABLE_TEST_HOOKS)
        friend class ObjectTestAccess;
#endif
    };

#if defined(NLS_ENABLE_TEST_HOOKS)
    class NLS_BASE_API ObjectTestAccess final
    {
    public:
        static void ClearObjectRegistry();
        static bool IsInstanceIDReserved(InstanceID instanceID);
    };
#endif

    class NLS_BASE_API NamedObject : public Object
    {
    public:
        NamedObject();
        explicit NamedObject(std::string name);
        explicit NamedObject(InstanceID instanceID);
        NamedObject(InstanceID instanceID, std::string name);
        ~NamedObject() override = default;

        /// <summary>
        /// Returns the authored/display name. Asset overrides route this call
        /// to the reflected asset definition field so editor, serialization
        /// and runtime callers observe one value.
        /// </summary>
        virtual const std::string& GetName() const;
        /// <summary>Updates the authored/display name.</summary>
        virtual void SetName(std::string name);

    private:
        std::string m_name;
    };
}
