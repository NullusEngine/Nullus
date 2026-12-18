#include "Object/Object.h"

#include "Profiling/AllocationTracker.h"
#include "Containers/Map.h"
#include "Containers/Set.h"
#include "Reflection/Type.h"

#include <limits>
#include <mutex>
#include <unordered_set>

namespace NLS
{
namespace
{
struct ObjectRegistryState
{
    // Lock order: registry mutex -> tracker mutex; the tracker never takes
    // the registry mutex.
    InstanceID nextInstanceID = 1;
    NLS::Map<InstanceID, Object*, Base::AllocationCategory::Engine> objectByInstanceID;
    NLS::Set<InstanceID, Base::AllocationCategory::Engine> reservedInstanceIDs;

    /// <summary>
    /// Per-slot generation that increments every time an InstanceID is reused.
    /// A handle issued in an earlier generation must not resolve to the current
    /// occupant of the slot.
    /// </summary>
    NLS::Map<InstanceID, uint32_t, Base::AllocationCategory::Engine> generationByInstanceID;

    std::recursive_mutex mutex;
};

ObjectRegistryState& Registry()
{
    static ObjectRegistryState registry;
    return registry;
}

InstanceID TakeNextInstanceIDNoLock(ObjectRegistryState& registry)
{
    while (registry.nextInstanceID == InstanceID_None || registry.objectByInstanceID.contains(registry.nextInstanceID) || registry.reservedInstanceIDs.contains(registry.nextInstanceID))
    {
        if (registry.nextInstanceID == std::numeric_limits<InstanceID>::max())
            registry.nextInstanceID = 1;
        else
            ++registry.nextInstanceID;
    }

    const InstanceID allocated = registry.nextInstanceID;
    if (registry.nextInstanceID == std::numeric_limits<InstanceID>::max())
        registry.nextInstanceID = 1;
    else
        ++registry.nextInstanceID;
    return allocated;
}
}

Object::Object()
    : Object(InstanceID_None)
{
}

Object::Object(const InstanceID instanceID)
    : m_instanceID(instanceID)
{
    RegisterInstance(*this);
}

Object::~Object()
{
    UnregisterInstance(*this);
}

InstanceID Object::GetInstanceID() const
{
    return m_instanceID;
}

uint32_t Object::GetGeneration() const
{
    return m_generation;
}

Object::Handle Object::GetHandle() const
{
    return { m_instanceID, m_generation };
}

bool Object::IsInstanceIDCreated() const
{
    return m_instanceID != InstanceID_None;
}

meta::Type Object::GetType() const
{
    // Prefer the interned key: generated reflection returns a compile-time
    // constant, so this avoids building a std::string and hashing the full
    // type name on every call. Fall back to the name lookup for subclasses
    // that still only override GetObjectTypeName().
    const auto key = GetObjectTypeKey();
    if (key != meta::InvalidTypeKey)
    {
        if (const auto id = meta::ResolveTypeIDByKey(key); id != meta::InvalidTypeID)
            return meta::Type(id);
    }

    return meta::Type::GetFromName(GetObjectTypeName());
}

meta::TypeKey Object::GetObjectTypeKey() const
{
    return meta::InvalidTypeKey;
}

const char* Object::GetObjectTypeName() const
{
    return "NLS::Object";
}

void Object::MainThreadCleanup()
{
}

void Object::ThreadedCleanup()
{
}

void Object::AwakeFromLoad(AwakeFromLoadMode)
{
}

void Object::AwakeFromLoadThreaded()
{
}

void Object::CheckConsistency()
{
}

void Object::Reset()
{
}

void Object::SmartReset()
{
}

Object* Object::IDToPointer(const InstanceID instanceID)
{
    return IDToPointerThreadSafe(instanceID);
}

Object* Object::IDToPointerThreadSafe(const InstanceID instanceID)
{
    if (instanceID == InstanceID_None)
        return nullptr;

    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    return IDToPointerNoThreadCheck(instanceID);
}

Object* Object::IDToPointerNoThreadCheck(const InstanceID instanceID)
{
    if (instanceID == InstanceID_None)
        return nullptr;

    auto& registry = Registry();
    const auto found = registry.objectByInstanceID.find(instanceID);
    return found != registry.objectByInstanceID.end() ? found->second : nullptr;
}

Object* Object::HandleToPointer(const Handle& handle)
{
    return HandleToPointerThreadSafe(handle);
}

Object* Object::HandleToPointerThreadSafe(const Handle& handle)
{
    if (handle.instanceID == InstanceID_None)
        return nullptr;

    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);

    const auto object = registry.objectByInstanceID.find(handle.instanceID);
    if (object == registry.objectByInstanceID.end() || object->second == nullptr)
        return nullptr;

    const auto generation = registry.generationByInstanceID.find(handle.instanceID);
    if (generation == registry.generationByInstanceID.end() || generation->second != handle.generation)
        return nullptr;

    return object->second;
}

bool Object::IsHandleAlive(const Handle& handle)
{
    return HandleToPointerThreadSafe(handle) != nullptr;
}

void Object::RegisterInstanceID(Object* object)
{
    if (object == nullptr)
        return;

    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    RegisterInstanceIDNoLock(object);
}

void Object::RegisterInstanceIDNoLock(Object* object)
{
    if (object == nullptr || object->m_instanceID == InstanceID_None)
        return;

    auto& registry = Registry();
    registry.objectByInstanceID[object->m_instanceID] = object;
    registry.reservedInstanceIDs.erase(object->m_instanceID);

    // Publish the slot's current generation onto the object. A slot that was
    // never occupied starts at generation 1; a recycled slot keeps the value
    // ReleaseSlot incremented, so any handle taken from a previous occupant
    // stops resolving.
    auto& slotGeneration = registry.generationByInstanceID[object->m_instanceID];
    if (slotGeneration == 0u)
        slotGeneration = 1u;
    object->m_generation = slotGeneration;

    if (object->m_instanceID >= registry.nextInstanceID)
    {
        if (object->m_instanceID == std::numeric_limits<InstanceID>::max())
            registry.nextInstanceID = 1;
        else
            registry.nextInstanceID = object->m_instanceID + 1;
    }
    if (registry.nextInstanceID == InstanceID_None)
        registry.nextInstanceID = 1;

    // Object-level registration for memory snapshots. Registration from
    // the base constructor observes the base virtual dispatch, so
    // constructor-time records initially report the NLS::Object type (and
    // base-subobject size); post-construction AssignInstanceID calls
    // re-register with the concrete type name. Category is Engine, like
    // the registry containers above.
    Base::AllocationTracker::RegisterTrackedObject(
        object,
        object->GetObjectTypeName(),
        "instance:" + std::to_string(object->m_instanceID),
        sizeof(Object),
        Base::AllocationCategory::Engine);
}

InstanceID Object::ReserveInstanceID()
{
    return AllocateInstanceID();
}

void Object::ReserveInstanceID(const InstanceID instanceID)
{
    if (instanceID == InstanceID_None)
        return;

    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    if (registry.objectByInstanceID.contains(instanceID))
        return;

    registry.reservedInstanceIDs.insert(instanceID);
    if (instanceID >= registry.nextInstanceID)
    {
        if (instanceID == std::numeric_limits<InstanceID>::max())
            registry.nextInstanceID = 1;
        else
            registry.nextInstanceID = instanceID + 1;
        if (registry.nextInstanceID == InstanceID_None)
            registry.nextInstanceID = 1;
    }
}

void Object::ReleaseReservedInstanceID(const InstanceID instanceID)
{
    if (instanceID == InstanceID_None)
        return;

    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    registry.reservedInstanceIDs.erase(instanceID);
}

void Object::AssignInstanceID(Object* object, const InstanceID instanceID)
{
    if (object == nullptr)
        return;

    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    AssignInstanceIDNoLock(object, instanceID);
}

void Object::ReleaseSlotNoLock(const InstanceID instanceID)
{
    if (instanceID == InstanceID_None)
        return;

    auto& registry = Registry();

    // The slot may still be reserved by a constructor that never registered
    // (for example when an InstanceID is replaced before the object was
    // published). Dropping the reservation keeps AllocateInstanceID from
    // permanently skipping a leaked slot.
    registry.reservedInstanceIDs.erase(instanceID);
    registry.objectByInstanceID.erase(instanceID);

    // Bump the slot generation so handles captured while this object was alive
    // stop resolving once the InstanceID is reused.
    auto& slotGeneration = registry.generationByInstanceID[instanceID];
    if (slotGeneration == std::numeric_limits<uint32_t>::max())
        slotGeneration = 1u;
    else
        ++slotGeneration;
}

void Object::AssignInstanceIDNoLock(Object* object, const InstanceID instanceID)
{
    if (object == nullptr || instanceID == InstanceID_None)
        return;

    if (object->m_instanceID == instanceID)
    {
        RegisterInstanceIDNoLock(object);
        return;
    }

    auto& registry = Registry();
    const auto existing = registry.objectByInstanceID.find(instanceID);
    if (existing != registry.objectByInstanceID.end() && existing->second != object)
        return;

    // A restored editor snapshot reserves its original ID before constructing
    // a replacement object. Retire the constructor-assigned slot completely --
    // registry entry, reservation and generation bump -- before publishing the
    // original ID. Releasing the reservation here is what keeps the allocator
    // from slowly leaking one ID per reassignment, and going through
    // ReleaseSlotNoLock also guarantees the generation advances exactly once.
    const InstanceID abandoned = object->m_instanceID;
    if (abandoned != InstanceID_None)
    {
        ReleaseSlotNoLock(abandoned);
        object->m_instanceID = InstanceID_None;
    }

    object->m_instanceID = instanceID;
    RegisterInstanceIDNoLock(object);
}

Object* Object::AllocateAndAssignInstanceID(Object* object)
{
    if (object == nullptr)
        return nullptr;

    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    return AllocateAndAssignInstanceIDNoLock(object);
}

Object* Object::AllocateAndAssignInstanceIDNoLock(Object* object)
{
    if (object == nullptr)
        return nullptr;

    AssignInstanceIDNoLock(object, AllocateInstanceID());
    return object;
}

size_t Object::GetLoadedObjectCount()
{
    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    return registry.objectByInstanceID.size();
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void ObjectTestAccess::ClearObjectRegistry()
{
    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    for (const auto& [instanceID, object] : registry.objectByInstanceID)
    {
        (void)instanceID;
        Base::AllocationTracker::UnregisterTrackedObject(object);
    }
    registry.nextInstanceID = 1;
    registry.objectByInstanceID.clear();
    registry.reservedInstanceIDs.clear();
    registry.generationByInstanceID.clear();
}

bool ObjectTestAccess::IsInstanceIDReserved(const InstanceID instanceID)
{
    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    return registry.reservedInstanceIDs.contains(instanceID);
}
#endif

InstanceID Object::AllocateInstanceID()
{
    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    const auto allocated = TakeNextInstanceIDNoLock(registry);
    registry.reservedInstanceIDs.insert(allocated);
    return allocated;
}

void Object::RegisterInstance(Object& object)
{
    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);
    // Only IDs that escape the lock before publication need a reservation.
    if (object.m_instanceID == InstanceID_None)
        object.m_instanceID = TakeNextInstanceIDNoLock(registry);
    RegisterInstanceIDNoLock(&object);
}

void Object::UnregisterInstance(const Object& object)
{
    if (object.m_instanceID == InstanceID_None)
        return;

    auto& registry = Registry();
    std::lock_guard lock(registry.mutex);

    // Only the current occupant may release the slot: an object that lost the
    // slot to AssignInstanceIDNoLock must not clear its replacement.
    const auto found = registry.objectByInstanceID.find(object.m_instanceID);
    if (found != registry.objectByInstanceID.end() && found->second == &object)
    {
        ReleaseSlotNoLock(object.m_instanceID);
        Base::AllocationTracker::UnregisterTrackedObject(
            const_cast<void*>(static_cast<const void*>(&object)));
    }
}

void Object::SetInstanceID(const InstanceID instanceID)
{
    // Reassignment goes through AssignInstanceID so the slot is retired exactly
    // once (entry, reservation and generation) before the new ID is published.
    AssignInstanceID(this, instanceID);
}

NamedObject::NamedObject() = default;

NamedObject::NamedObject(std::string name)
    : m_name(std::move(name))
{
}

NamedObject::NamedObject(const InstanceID instanceID)
    : Object(instanceID)
{
}

NamedObject::NamedObject(const InstanceID instanceID, std::string name)
    : Object(instanceID)
    , m_name(std::move(name))
{
}

const std::string& NamedObject::GetName() const
{
    return m_name;
}

void NamedObject::SetName(std::string name)
{
    m_name = std::move(name);
}
}
