#include "Serialize/PersistentManager.h"
#include "Assets/GUIDPersistentManager.h"
#include "Assets/NpakArchive.h"
#include <filesystem>

#include <algorithm>
#include <unordered_set>

#include <limits>

namespace NLS::Engine
{
struct PersistentManager::ObjectBindings
{
    std::unordered_map<InstanceID, ObjectIdentifier> identifierByInstanceID;
    std::vector<ObjectIdentifier> reservationOrder;
    std::unordered_map<NLS::Guid, std::vector<std::weak_ptr<void>>> resourcesBySource;
    std::unordered_map<ObjectIdentifier, InstanceID, ObjectIdentifierHash> instanceIDByIdentifier;
    std::unordered_map<FileIdentifier, int32_t, FileIdentifierHash> serializedFileIndexByFileIdentifier;
    std::unordered_map<int32_t, FileIdentifier> fileIdentifierBySerializedFileIndex;
    int32_t nextSerializedFileIndex = 1;
    // Keep negative local IDs unique across Clear so old Undo targets never alias new objects.
    int64_t nextRuntimeLocalIdentifier = -1;
    struct ObjectGraphScope
    {
        std::optional<NLS::Guid> documentId;
        std::unordered_map<InstanceID, ObjectId> byInstance;
        std::unordered_map<ObjectId, InstanceID> byId;
        std::unordered_map<ObjectId, int64_t> localIdentifierById;
    };
    std::unordered_map<InstanceID, ObjectGraphScope> objectGraphScopes;
    std::mutex mutex;
};

namespace
{
// libc++ has no std::atomic<std::shared_ptr<T>> specialisation, so the active manager is
// guarded by a mutex. Acquire, Activate and Deactivate run on manager lifetime changes
// rather than per frame, where the lock is not measurable.
struct ActiveManagerSlot
{
    std::mutex mutex;
    std::shared_ptr<PersistentManager> value;
};

ActiveManagerSlot& ActiveManager()
{
    static ActiveManagerSlot active;
    return active;
}
} // namespace

PersistentManager::PersistentManager(RuntimeAssetManifest manifest)
    : m_bindings([]() -> ObjectBindings&
                 {
          static ObjectBindings bindings;
          return bindings; }())
    , m_manifest(std::make_unique<const RuntimeAssetManifest>(std::move(manifest)))
{
}

PersistentManager::~PersistentManager() = default;

std::shared_ptr<PersistentManager> PersistentManager::Acquire()
{
    {
        const std::lock_guard lock(ActiveManager().mutex);
        if (auto active = ActiveManager().value)
            return active;
    }
    static const auto initial = std::make_shared<GUIDPersistentManager>(RuntimeAssetManifest{});
    return initial;
}

PersistentManager& PersistentManager::Instance()
{
    thread_local std::shared_ptr<PersistentManager> retained;
    retained = Acquire();
    return *retained;
}

void PersistentManager::Activate(const std::shared_ptr<PersistentManager>& manager)
{
    const std::lock_guard lock(ActiveManager().mutex);
    ActiveManager().value = manager;
}

void PersistentManager::Deactivate(const std::shared_ptr<PersistentManager>& manager)
{
    const std::lock_guard lock(ActiveManager().mutex);
    if (ActiveManager().value == manager)
        ActiveManager().value.reset();
}

const RuntimeAssetManifest& PersistentManager::GetManifest() const
{
    return *m_manifest;
}

const RuntimeAssetManifestEntry* PersistentManager::ResolveObject(const ObjectIdentifier& identifier) const
{
    return identifier.IsAsset() ? ResolveByLocalIdentifierInFile(
                                      MakeFileIdentifier(identifier), identifier.localIdentifierInFile) :
                                  nullptr;
}

void PersistentManager::TrackLoadedResource(const NLS::Guid& source, const std::shared_ptr<void>& resource)
{
    if (!source.IsValid() || !resource)
        return;
    const std::lock_guard lock(m_bindings.mutex);
    auto& resources = m_bindings.resourcesBySource[source];
    std::erase_if(resources, [](const auto& item)
                  { return item.expired(); });
    if (std::none_of(resources.begin(), resources.end(), [&](const auto& item)
                     { return !resource.owner_before(item) && !item.owner_before(resource); }))
        resources.emplace_back(resource);
}

std::vector<NLS::Guid> PersistentManager::LoadedAssetGuids() const
{
    const std::lock_guard lock(m_bindings.mutex);
    std::unordered_set<NLS::Guid> loaded;
    for (const auto& [instance, identifier] : m_bindings.identifierByInstanceID)
    {
        if (identifier.IsAsset() && identifier.guid.IsValid() && NLS::Object::IDToPointerThreadSafe(instance))
            loaded.insert(identifier.guid);
    }
    auto& tracked = m_bindings.resourcesBySource;
    for (auto it = tracked.begin(); it != tracked.end();)
    {
        std::erase_if(it->second, [](const auto& item)
                      { return item.expired(); });
        if (it->second.empty())
            it = tracked.erase(it);
        else
        {
            loaded.insert(it->first);
            ++it;
        }
    }
    return {loaded.begin(), loaded.end()};
}

void PersistentManager::Clear()
{
    std::lock_guard lock(m_bindings.mutex);
    for (const auto& [instanceID, identifier] : m_bindings.identifierByInstanceID)
    {
        if (NLS::Object::IDToPointer(instanceID) == nullptr)
            NLS::Object::ReleaseReservedInstanceID(instanceID);
    }
    m_bindings.reservationOrder.clear();
    m_bindings.resourcesBySource.clear();
    m_bindings.identifierByInstanceID.clear();
    m_bindings.instanceIDByIdentifier.clear();
    m_bindings.serializedFileIndexByFileIdentifier.clear();
    m_bindings.fileIdentifierBySerializedFileIndex.clear();
    m_bindings.nextSerializedFileIndex = 1;
    m_bindings.objectGraphScopes.clear();
}

std::optional<ObjectId> PersistentManager::FindObjectGraphId(
    const NLS::Object& scope, const NLS::Object& object) const
{
    std::lock_guard lock(m_bindings.mutex);
    const auto found = m_bindings.objectGraphScopes.find(scope.GetInstanceID());
    if (found == m_bindings.objectGraphScopes.end())
        return std::nullopt;
    const auto entry = found->second.byInstance.find(object.GetInstanceID());
    return entry == found->second.byInstance.end() ? std::nullopt : std::optional(entry->second);
}

ObjectId PersistentManager::GetOrCreateObjectGraphId(
    const NLS::Object& scope, const NLS::Object& object)
{
    std::lock_guard lock(m_bindings.mutex);
    auto& ids = m_bindings.objectGraphScopes[scope.GetInstanceID()];
    if (const auto found = ids.byInstance.find(object.GetInstanceID()); found != ids.byInstance.end())
        return found->second;
    const ObjectId id(NLS::Guid::New());
    ids.byInstance.emplace(object.GetInstanceID(), id);
    ids.byId.emplace(id, object.GetInstanceID());
    return id;
}

bool PersistentManager::BindObjectGraphId(
    const NLS::Object& scope, const NLS::Object& object, ObjectId id)
{
    if (!id.IsValid())
        return false;
    std::lock_guard lock(m_bindings.mutex);
    auto& ids = m_bindings.objectGraphScopes[scope.GetInstanceID()];
    if (const auto owner = ids.byId.find(id); owner != ids.byId.end() && owner->second != object.GetInstanceID())
    {
        if (NLS::Object::IDToPointer(owner->second) != nullptr)
            return false;
        ids.byInstance.erase(owner->second);
        ids.byId.erase(owner);
        ids.localIdentifierById.erase(id);
    }
    if (const auto old = ids.byInstance.find(object.GetInstanceID()); old != ids.byInstance.end())
    {
        if (old->second != id)
            ids.localIdentifierById.erase(old->second);
        ids.byId.erase(old->second);
    }
    ids.byInstance[object.GetInstanceID()] = id;
    ids.byId[id] = object.GetInstanceID();
    return true;
}

std::optional<int64_t> PersistentManager::FindObjectGraphLocalIdentifier(
    const NLS::Object& scope, ObjectId id) const
{
    std::lock_guard lock(m_bindings.mutex);
    const auto scopeFound = m_bindings.objectGraphScopes.find(scope.GetInstanceID());
    if (scopeFound == m_bindings.objectGraphScopes.end())
        return std::nullopt;

    const auto found = scopeFound->second.localIdentifierById.find(id);
    return found == scopeFound->second.localIdentifierById.end() ? std::nullopt : std::optional(found->second);
}

void PersistentManager::BindObjectGraphLocalIdentifier(
    const NLS::Object& scope, ObjectId id, int64_t localIdentifierInFile)
{
    if (!id.IsValid() || localIdentifierInFile == 0)
        return;

    std::lock_guard lock(m_bindings.mutex);
    m_bindings.objectGraphScopes[scope.GetInstanceID()].localIdentifierById[id] = localIdentifierInFile;
}

void PersistentManager::PruneObjectGraphIds(const NLS::Object& scope)
{
    std::lock_guard lock(m_bindings.mutex);
    const auto found = m_bindings.objectGraphScopes.find(scope.GetInstanceID());
    if (found == m_bindings.objectGraphScopes.end())
        return;
    auto& ids = found->second;
    for (auto entry = ids.byInstance.begin(); entry != ids.byInstance.end();)
    {
        if (NLS::Object::IDToPointer(entry->first) != nullptr)
        {
            ++entry;
            continue;
        }
        ids.byId.erase(entry->second);
        entry = ids.byInstance.erase(entry);
    }
    for (auto entry = ids.localIdentifierById.begin(); entry != ids.localIdentifierById.end();)
    {
        if (ids.byId.contains(entry->first))
            ++entry;
        else
            entry = ids.localIdentifierById.erase(entry);
    }
}

void PersistentManager::ClearObjectGraphIds(const NLS::Object& scope)
{
    std::lock_guard lock(m_bindings.mutex);
    m_bindings.objectGraphScopes.erase(scope.GetInstanceID());
}

std::optional<NLS::Guid> PersistentManager::FindObjectGraphDocumentId(const NLS::Object& scope) const
{
    std::lock_guard lock(m_bindings.mutex);
    const auto found = m_bindings.objectGraphScopes.find(scope.GetInstanceID());
    return found == m_bindings.objectGraphScopes.end() ? std::nullopt : found->second.documentId;
}

void PersistentManager::BindObjectGraphDocumentId(const NLS::Object& scope, const NLS::Guid& id)
{
    std::lock_guard lock(m_bindings.mutex);
    m_bindings.objectGraphScopes[scope.GetInstanceID()].documentId = id;
}

std::string NormalizeSerializedFilePath(std::string_view path)
{
    if (path.empty() || path.size() > 1024u || path.find_first_of("\\:") != std::string_view::npos)
        return {};
    const auto normalized = std::filesystem::path(path).lexically_normal().generic_string();
    if (!Core::IsValidNpakPath(normalized) || normalized.starts_with("Assets/") || normalized.starts_with("Packages/") || normalized.starts_with("Library/"))
        return {};
    return normalized;
}

FileIdentifier PersistentManager::MakeFileIdentifier(const ObjectIdentifier& identifier)
{
    return {
        identifier.guid,
        identifier.fileType,
        identifier.filePath};
}

void PersistentManager::RefreshPathHintLocked(InstanceID instanceID, const ObjectIdentifier& hint)
{
    if (instanceID == InstanceID_None || hint.filePath.empty())
        return;

    const auto existing = m_bindings.identifierByInstanceID.find(instanceID);
    if (existing == m_bindings.identifierByInstanceID.end() || existing->second != hint || existing->second.filePath == hint.filePath)
    {
        return;
    }

    ObjectIdentifier updated = existing->second;
    updated.filePath = hint.filePath;
    m_bindings.instanceIDByIdentifier.erase(existing->second);
    existing->second = updated;
    m_bindings.instanceIDByIdentifier[updated] = instanceID;
    RegisterExternalFileLocked(updated);
}

void PersistentManager::RegisterExternalFileLocked(const ObjectIdentifier& identifier)
{
    (void)GetOrCreateExternalFileIndexLocked(identifier);
}

void PersistentManager::ReleaseReservedInstanceIDIfOrphanedLocked(InstanceID instanceID) const
{
    if (instanceID == InstanceID_None || NLS::Object::IDToPointer(instanceID) != nullptr)
        return;

    NLS::Object::ReleaseReservedInstanceID(instanceID);
}

void PersistentManager::EraseInstanceMappingLocked(InstanceID instanceID, bool releaseReservedInstanceID)
{
    const auto existingIdentifier = m_bindings.identifierByInstanceID.find(instanceID);
    if (existingIdentifier == m_bindings.identifierByInstanceID.end())
        return;

    m_bindings.instanceIDByIdentifier.erase(existingIdentifier->second);
    m_bindings.identifierByInstanceID.erase(existingIdentifier);
    if (releaseReservedInstanceID)
        ReleaseReservedInstanceIDIfOrphanedLocked(instanceID);
}

int32_t PersistentManager::GetOrCreateExternalFileIndexLocked(const ObjectIdentifier& identifier) const
{
    if (!identifier.IsAsset())
        return 0;

    const auto file = MakeFileIdentifier(identifier);
    if (const auto found = m_bindings.serializedFileIndexByFileIdentifier.find(file);
        found != m_bindings.serializedFileIndexByFileIdentifier.end())
    {
        if (!identifier.filePath.empty())
            m_bindings.fileIdentifierBySerializedFileIndex[found->second].path = identifier.filePath;
        return found->second;
    }

    const auto fileIndex = m_bindings.nextSerializedFileIndex++;
    m_bindings.serializedFileIndexByFileIdentifier.emplace(file, fileIndex);
    m_bindings.fileIdentifierBySerializedFileIndex.emplace(fileIndex, file);
    return fileIndex;
}

InstanceID PersistentManager::RegisterObjectIdentifier(const ObjectIdentifier& identifier)
{
    if (!identifier.IsValid())
        return InstanceID_None;

    std::lock_guard lock(m_bindings.mutex);
    if (const auto found = m_bindings.instanceIDByIdentifier.find(identifier); found != m_bindings.instanceIDByIdentifier.end())
    {
        const auto instanceID = found->second;
        RefreshPathHintLocked(instanceID, identifier);
        return instanceID;
    }

    const InstanceID instanceID = NLS::Object::ReserveInstanceID();
    m_bindings.identifierByInstanceID.emplace(instanceID, identifier);
    m_bindings.instanceIDByIdentifier.emplace(identifier, instanceID);
    m_bindings.reservationOrder.push_back(identifier);
    RegisterExternalFileLocked(identifier);
    return instanceID;
}

void PersistentManager::RegisterInstanceID(InstanceID instanceID, const ObjectIdentifier& identifier)
{
    if (instanceID == InstanceID_None || !identifier.IsValid())
        return;

    std::lock_guard lock(m_bindings.mutex);
    if (NLS::Object::IDToPointer(instanceID) == nullptr)
        NLS::Object::ReserveInstanceID(instanceID);

    if (const auto existingIdentifier = m_bindings.identifierByInstanceID.find(instanceID);
        existingIdentifier != m_bindings.identifierByInstanceID.end())
    {
        m_bindings.instanceIDByIdentifier.erase(existingIdentifier->second);
    }

    if (const auto existingInstanceID = m_bindings.instanceIDByIdentifier.find(identifier);
        existingInstanceID != m_bindings.instanceIDByIdentifier.end())
    {
        const auto conflictingInstanceID = existingInstanceID->second;
        RefreshPathHintLocked(conflictingInstanceID, identifier);
        EraseInstanceMappingLocked(conflictingInstanceID, true);
    }

    m_bindings.identifierByInstanceID[instanceID] = identifier;
    m_bindings.instanceIDByIdentifier[identifier] = instanceID;
    RegisterExternalFileLocked(identifier);
}

InstanceID PersistentManager::BindObjectIdentifier(NLS::Object& object, const ObjectIdentifier& identifier)
{
    if (!identifier.IsValid())
        return InstanceID_None;

    std::lock_guard lock(m_bindings.mutex);
    const InstanceID oldObjectInstanceID = object.GetInstanceID();
    InstanceID instanceID = InstanceID_None;
    if (const auto found = m_bindings.instanceIDByIdentifier.find(identifier); found != m_bindings.instanceIDByIdentifier.end())
    {
        instanceID = found->second;
        RefreshPathHintLocked(instanceID, identifier);
    }
    else
        instanceID = oldObjectInstanceID != InstanceID_None ? oldObjectInstanceID : NLS::Object::ReserveInstanceID();

    if (auto* existingObject = NLS::Object::IDToPointer(instanceID);
        existingObject != nullptr && existingObject != &object)
    {
        return InstanceID_None;
    }

    if (oldObjectInstanceID != InstanceID_None && oldObjectInstanceID != instanceID)
    {
        if (const auto oldIdentifier = m_bindings.identifierByInstanceID.find(oldObjectInstanceID);
            oldIdentifier != m_bindings.identifierByInstanceID.end())
        {
            m_bindings.instanceIDByIdentifier.erase(oldIdentifier->second);
            m_bindings.identifierByInstanceID.erase(oldIdentifier);
        }
    }

    if (const auto existingIdentifier = m_bindings.identifierByInstanceID.find(instanceID);
        existingIdentifier != m_bindings.identifierByInstanceID.end())
    {
        m_bindings.instanceIDByIdentifier.erase(existingIdentifier->second);
    }

    if (const auto existingInstanceID = m_bindings.instanceIDByIdentifier.find(identifier);
        existingInstanceID != m_bindings.instanceIDByIdentifier.end())
    {
        const auto conflictingInstanceID = existingInstanceID->second;
        RefreshPathHintLocked(conflictingInstanceID, identifier);
        EraseInstanceMappingLocked(conflictingInstanceID, true);
    }

    m_bindings.identifierByInstanceID[instanceID] = identifier;
    m_bindings.instanceIDByIdentifier[identifier] = instanceID;
    RegisterExternalFileLocked(identifier);
    if (oldObjectInstanceID != instanceID)
    {
        for (auto& [scope, ids] : m_bindings.objectGraphScopes)
        {
            if (const auto old = ids.byInstance.find(oldObjectInstanceID); old != ids.byInstance.end())
            {
                const auto id = old->second;
                ids.byInstance.erase(old);
                if (const auto occupied = ids.byInstance.find(instanceID); occupied != ids.byInstance.end())
                {
                    ids.byId.erase(occupied->second);
                    ids.byInstance.erase(occupied);
                }
                ids.byInstance[instanceID] = id;
                ids.byId[id] = instanceID;
            }
        }
        if (auto scope = m_bindings.objectGraphScopes.extract(oldObjectInstanceID); !scope.empty())
        {
            scope.key() = instanceID;
            m_bindings.objectGraphScopes.insert(std::move(scope));
        }
    }
    NLS::Object::AssignInstanceID(&object, instanceID);
    return instanceID;
}

ObjectIdentifier PersistentManager::GetOrCreateLocalObjectIdentifier(NLS::Object& object)
{
    const InstanceID instanceID = object.GetInstanceID();
    if (instanceID == InstanceID_None)
        return {};

    std::lock_guard lock(m_bindings.mutex);
    if (NLS::Object::IDToPointer(instanceID) != &object)
        return {};

    if (const auto existing = m_bindings.identifierByInstanceID.find(instanceID);
        existing != m_bindings.identifierByInstanceID.end())
    {
        // A scene object must not overwrite an asset identity that another
        // system already attached to this Object instance.
        return existing->second.IsLocalObject() ? existing->second : ObjectIdentifier{};
    }

    while (m_bindings.nextRuntimeLocalIdentifier < 0)
    {
        const auto localIdentifier = m_bindings.nextRuntimeLocalIdentifier;
        if (m_bindings.nextRuntimeLocalIdentifier == std::numeric_limits<int64_t>::min())
            m_bindings.nextRuntimeLocalIdentifier = 0;
        else
            --m_bindings.nextRuntimeLocalIdentifier;

        const auto identifier = ObjectIdentifier::LocalObject(localIdentifier);
        if (m_bindings.instanceIDByIdentifier.contains(identifier))
            continue;

        m_bindings.identifierByInstanceID.emplace(instanceID, identifier);
        m_bindings.instanceIDByIdentifier.emplace(identifier, instanceID);
        return identifier;
    }

    // Exhaustion would require more than 2^63 runtime object identities in a
    // single process.  Returning an invalid identifier fails the command
    // safely instead of reusing a stale target identity.
    return {};
}

bool PersistentManager::InstanceIDToObjectIdentifier(InstanceID instanceID, ObjectIdentifier& identifier) const
{
    std::lock_guard lock(m_bindings.mutex);
    const auto found = m_bindings.identifierByInstanceID.find(instanceID);
    if (found == m_bindings.identifierByInstanceID.end())
        return false;

    identifier = found->second;
    return true;
}

bool PersistentManager::TryGetInstanceID(
    const ObjectIdentifier& identifier,
    InstanceID& instanceID) const
{
    instanceID = InstanceID_None;
    if (!identifier.IsValid())
        return false;

    std::lock_guard lock(m_bindings.mutex);
    const auto found = m_bindings.instanceIDByIdentifier.find(identifier);
    if (found == m_bindings.instanceIDByIdentifier.end())
        return false;

    instanceID = found->second;
    return true;
}

bool PersistentManager::ReserveObjectIdentifier(const ObjectIdentifier& identifier)
{
    if (!identifier.IsValid())
        return false;

    std::lock_guard lock(m_bindings.mutex);
    const auto found = m_bindings.instanceIDByIdentifier.find(identifier);
    if (found == m_bindings.instanceIDByIdentifier.end() || found->second == InstanceID_None || NLS::Object::IDToPointer(found->second) != nullptr)
    {
        return false;
    }

    NLS::Object::ReserveInstanceID(found->second);
    return true;
}

void PersistentManager::ReleaseReservedObjectIdentifier(const ObjectIdentifier& identifier)
{
    if (!identifier.IsValid())
        return;

    std::lock_guard lock(m_bindings.mutex);
    const auto found = m_bindings.instanceIDByIdentifier.find(identifier);
    if (found == m_bindings.instanceIDByIdentifier.end() || found->second == InstanceID_None || NLS::Object::IDToPointer(found->second) != nullptr)
    {
        return;
    }

    NLS::Object::ReleaseReservedInstanceID(found->second);
}

bool PersistentManager::InstanceIDToSerializedObjectIdentifier(
    InstanceID instanceID,
    SerializedObjectIdentifier& identifier) const
{
    std::lock_guard lock(m_bindings.mutex);
    const auto found = m_bindings.identifierByInstanceID.find(instanceID);
    if (found == m_bindings.identifierByInstanceID.end())
        return false;

    identifier = {
        found->second.IsAsset() ? GetOrCreateExternalFileIndexLocked(found->second) : 0,
        found->second.localIdentifierInFile};
    return true;
}

InstanceID PersistentManager::ObjectIdentifierToInstanceID(const ObjectIdentifier& identifier)
{
    return RegisterObjectIdentifier(identifier);
}

std::size_t PersistentManager::ReservationMark() const
{
    std::lock_guard lock(m_bindings.mutex);
    return m_bindings.reservationOrder.size();
}

void PersistentManager::ReleaseReservationsSince(const std::size_t mark)
{
    std::lock_guard lock(m_bindings.mutex);
    while (m_bindings.reservationOrder.size() > mark)
    {
        const auto identifier = m_bindings.reservationOrder.back();
        m_bindings.reservationOrder.pop_back();

        const auto found = m_bindings.instanceIDByIdentifier.find(identifier);
        if (found == m_bindings.instanceIDByIdentifier.end())
            continue;

        const auto instanceID = found->second;
        // An identifier that has since been bound to a live object must keep
        // both its reservation and its mapping: the load reached that object,
        // and dropping the mapping would lose the identity it was just given.
        if (instanceID != InstanceID_None && NLS::Object::IDToPointer(instanceID) != nullptr)
            continue;

        if (instanceID != InstanceID_None)
            NLS::Object::ReleaseReservedInstanceID(instanceID);

        m_bindings.instanceIDByIdentifier.erase(identifier);
        m_bindings.identifierByInstanceID.erase(instanceID);
    }
}

void PersistentManager::InstanceIDToLocalSerializedObjectIdentifier(
    InstanceID instanceID,
    LocalSerializedObjectIdentifier& identifier) const
{
    SerializedObjectIdentifier serializedIdentifier;
    if (!InstanceIDToSerializedObjectIdentifier(instanceID, serializedIdentifier))
    {
        identifier = {};
        return;
    }

    identifier.localSerializedFileIndex = serializedIdentifier.serializedFileIndex;
    identifier.localIdentifierInFile = serializedIdentifier.localIdentifierInFile;
}

void PersistentManager::LocalSerializedObjectIdentifierToInstanceID(
    const LocalSerializedObjectIdentifier& identifier,
    InstanceID& instanceID)
{
    if (identifier.localIdentifierInFile == 0)
    {
        instanceID = InstanceID_None;
        return;
    }

    if (identifier.localSerializedFileIndex == 0)
    {
        instanceID = ObjectIdentifierToInstanceID(ObjectIdentifier::LocalObject(identifier.localIdentifierInFile));
        return;
    }

    ObjectIdentifier objectIdentifier;
    {
        std::lock_guard lock(m_bindings.mutex);
        const auto file = m_bindings.fileIdentifierBySerializedFileIndex.find(identifier.localSerializedFileIndex);
        if (file == m_bindings.fileIdentifierBySerializedFileIndex.end())
        {
            instanceID = InstanceID_None;
            return;
        }
        objectIdentifier.guid = file->second.guid;
        objectIdentifier.fileType = file->second.type;
        objectIdentifier.filePath = file->second.path;
        objectIdentifier.localIdentifierInFile = identifier.localIdentifierInFile;
    }
    instanceID = RegisterObjectIdentifier(objectIdentifier);
}

} // namespace NLS::Engine
