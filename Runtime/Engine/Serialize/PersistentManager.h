#pragma once

#include <cstdint>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "EngineDef.h"
#include "Guid.h"
#include "Object/Object.h"
#include "Serialize/ObjectId.h"

namespace NLS::Engine
{
struct RuntimeAssetManifest;
struct RuntimeAssetManifestEntry;
struct RuntimeAssetRef;
class RuntimeAssetDatabase;

using InstanceID = NLS::InstanceID;
inline constexpr InstanceID InstanceID_None = NLS::InstanceID_None;

/// @brief Kind of file referenced by an object.
enum class FileType : int32_t
{
    NonAssetType = 0,
    DeprecatedCachedAssetType = 1,
    SerializedAssetType = 2,
    MetaAssetType = 3
};

/// @brief Checks whether a serialized file kind is recognized.
/// @param type File kind from the stream.
/// @return True for a supported file kind.
inline bool IsKnownFileType(FileType type)
{
    switch (type)
    {
        case FileType::NonAssetType:
        case FileType::DeprecatedCachedAssetType:
        case FileType::SerializedAssetType:
        case FileType::MetaAssetType:
            return true;
        default:
            return false;
    }
}

/// @brief Reference relative to a serialized file and its externals.
struct LocalSerializedObjectIdentifier
{
    int32_t localSerializedFileIndex = 0;
    int64_t localIdentifierInFile = 0;

    friend bool operator==(const LocalSerializedObjectIdentifier& lhs, const LocalSerializedObjectIdentifier& rhs) = default;
};

/// @brief Validates and canonicalizes a portable serialized file path.
/// @param path Relative name in the player content namespace.
/// @return Canonical name or an empty string for a rooted or escaping path.
NLS_ENGINE_API std::string NormalizeSerializedFilePath(std::string_view path);

/// @brief File identity and path hint.
struct FileIdentifier
{
    NLS::Guid guid;
    FileType type = FileType::NonAssetType;
    std::string path;

    friend bool operator==(const FileIdentifier& lhs, const FileIdentifier& rhs)
    {
        return lhs.guid == rhs.guid && lhs.type == rhs.type && (lhs.guid.IsValid() || lhs.path == rhs.path);
    }
};

/// @brief Process file index and persistent object number.
struct SerializedObjectIdentifier
{
    int32_t serializedFileIndex = 0;
    int64_t localIdentifierInFile = 0;

    friend bool operator==(const SerializedObjectIdentifier& lhs, const SerializedObjectIdentifier& rhs) = default;
};

/// @brief Persistent identity independent of runtime slot allocation.
struct ObjectIdentifier
{
    NLS::Guid guid;
    int64_t localIdentifierInFile = 0;
    FileType fileType = FileType::NonAssetType;
    std::string filePath;

    /// @brief Identifies an object in the current serialized file.
    /// @param localIdentifierInFile Nonzero file-local identifier.
    /// @return A local object identity.
    static ObjectIdentifier LocalObject(int64_t localIdentifierInFile)
    {
        ObjectIdentifier identifier;
        identifier.localIdentifierInFile = localIdentifierInFile;
        identifier.fileType = FileType::NonAssetType;
        return identifier;
    }

    /// @brief Identifies an object supplied by an imported asset.
    /// @param asset Owning asset.
    /// @param localIdentifierInFile Persistent object number.
    /// @param filePath Optional path hint.
    /// @return External object identity.
    static ObjectIdentifier Asset(AssetId asset, int64_t localIdentifierInFile, std::string filePath = {})
    {
        ObjectIdentifier identifier;
        identifier.localIdentifierInFile = localIdentifierInFile;
        identifier.guid = asset.GetGuid();
        identifier.fileType = FileType::SerializedAssetType;
        identifier.filePath = std::move(filePath);
        return identifier;
    }

    /// @brief Identifies an object in a packaged serialized file.
    /// @param path Portable file name.
    /// @param localIdentifierInFile Nonzero object number in that file.
    /// @return Path identity or an invalid identifier.
    static ObjectIdentifier Packaged(std::string_view path, int64_t localIdentifierInFile)
    {
        return {{}, localIdentifierInFile, FileType::SerializedAssetType, NormalizeSerializedFilePath(path)};
    }

    /// @brief Checks whether the identifier is usable.
    /// @return True for a local or external object.
    bool IsValid() const
    {
        return IsLocalObject() || IsAsset();
    }

    /// @brief Checks whether this reference stays in the current file.
    /// @return True for a valid local reference.
    bool IsLocalObject() const
    {
        return localIdentifierInFile != 0 && !guid.IsValid() && fileType == FileType::NonAssetType && filePath.empty();
    }

    /// @brief Checks whether this identity belongs to an external file.
    /// @return True when the asset identity and file kind are valid.
    bool IsAsset() const
    {
        if (!localIdentifierInFile || !IsKnownFileType(fileType) || fileType == FileType::NonAssetType)
            return false;
        return guid.IsValid() || (fileType == FileType::SerializedAssetType && !filePath.empty() && filePath == NormalizeSerializedFilePath(filePath));
    }

    /// @brief Returns the owning asset identity.
    /// @return Asset GUID, invalid for a local object.
    AssetId ToAssetId() const
    {
        return AssetId(guid);
    }

    /// @brief Expresses this identity in a single-external file context.
    /// @return File slot and local object number.
    SerializedObjectIdentifier ToSerializedObjectIdentifier() const
    {
        return {IsAsset() ? 1 : 0, localIdentifierInFile};
    }

    friend bool operator==(const ObjectIdentifier& lhs, const ObjectIdentifier& rhs)
    {
        return lhs.guid == rhs.guid && lhs.localIdentifierInFile == rhs.localIdentifierInFile && lhs.fileType == rhs.fileType && (lhs.guid.IsValid() || lhs.filePath == rhs.filePath);
    }
};

/// @brief Manages object identities, reservations and scene-scoped mappings.
class NLS_ENGINE_API PersistentManager
{
public:
    /// @brief Releases the manifest snapshot owned by this manager.
    virtual ~PersistentManager();

    /// @brief Resolves an exact published asset reference.
    /// @param reference Object key in the current publication.
    /// @return Matching entry for the lifetime of the manager, or null.
    [[nodiscard]] virtual const RuntimeAssetManifestEntry* Resolve(const RuntimeAssetRef& reference) const = 0;

    /// @brief Resolves a file's unambiguous primary object.
    /// @param file Persistent file identity.
    /// @return Primary object, or null for an absent or ambiguous file.
    [[nodiscard]] virtual const RuntimeAssetManifestEntry* ResolvePrimary(const FileIdentifier& file) const = 0;

    /// @brief Resolves an object number scoped to its owning file.
    /// @param file Persistent file identity.
    /// @param localIdentifierInFile Object number in that file.
    /// @return Matching published object, or null.
    [[nodiscard]] virtual const RuntimeAssetManifestEntry* ResolveByLocalIdentifierInFile(
        const FileIdentifier& file, int64_t localIdentifierInFile) const
        = 0;

    /// @brief Resolves a published artifact by its storage location.
    /// @param path Physical or portable artifact path.
    /// @return First published entry for the stored bytes, or null.
    [[nodiscard]] virtual const RuntimeAssetManifestEntry* ResolveArtifactPath(const std::string& path) const = 0;

    /// @brief Resolves the file and object number of an external reference.
    /// @param identifier Persistent external object identity.
    /// @return Matching published object, or null for local or unknown identities.
    [[nodiscard]] const RuntimeAssetManifestEntry* ResolveObject(const ObjectIdentifier& identifier) const;

    /// @brief Provides the retained publication used by all queries on this manager.
    /// @return Immutable runtime manifest.
    [[nodiscard]] const RuntimeAssetManifest& GetManifest() const;

    /// @brief Accesses the process persistence manager.
    /// @note Retain Acquire() instead when an operation can span a publication change.
    /// @return Active manager for the current host.
    static PersistentManager& Instance();

    /// @brief Pins the active manager across asynchronous work or snapshot replacement.
    /// @return Active manager, or the initial GUID manager before a project is mounted.
    [[nodiscard]] static std::shared_ptr<PersistentManager> Acquire();

    /// @brief Tracks a decoded resource without keeping it alive.
    /// @param source Source GUID from the active import manifest.
    /// @param resource Shared resource owned by the caller.
    void TrackLoadedResource(const NLS::Guid& source, const std::shared_ptr<void>& resource);
    /// @brief Returns source GUIDs with live object bindings or loaded resources.
    /// @return Unique identifiers, excluding unbound reservations.
    [[nodiscard]] std::vector<NLS::Guid> LoadedAssetGuids() const;

    /// @brief Drops all mappings, graph scopes and unbound reservations.
    void Clear();
    /// @brief Reserves an instance slot for a persistent identity.
    /// @param identifier Local or external identity.
    /// @return Existing or reserved instance ID.
    InstanceID RegisterObjectIdentifier(const ObjectIdentifier& identifier);
    /// @brief Associates an existing instance slot with a persistent identity.
    /// @param instanceID Runtime slot.
    /// @param identifier Persistent identity.
    void RegisterInstanceID(InstanceID instanceID, const ObjectIdentifier& identifier);
    /// @brief Binds a live object to its persistent slot.
    /// @param object Live object to bind.
    /// @param identifier Persistent identity.
    /// @return Bound instance ID, or the null ID on conflict.
    InstanceID BindObjectIdentifier(NLS::Object& object, const ObjectIdentifier& identifier);
    /// @brief Marks the beginning of a load for rollback.
    /// @return Current reservation cursor.
    [[nodiscard]] std::size_t ReservationMark() const;
    /// @brief Releases unbound slots allocated after a mark.
    /// @param mark Cursor obtained before the load.
    void ReleaseReservationsSince(std::size_t mark);
    /// @brief Gets a stable process-local identity for an editor object.
    /// @param object Live object.
    /// @return A local identity that survives panel refreshes.
    [[nodiscard]] ObjectIdentifier GetOrCreateLocalObjectIdentifier(NLS::Object& object);
    /// @brief Looks up a scene-scoped object identity.
    /// @param scope Scene or document owner.
    /// @param object Object to find.
    /// @return Existing graph ID if present.
    [[nodiscard]] std::optional<ObjectId> FindObjectGraphId(
        const NLS::Object& scope, const NLS::Object& object) const;
    /// @brief Finds or allocates a scene-scoped object identity.
    /// @param scope Scene or document owner.
    /// @param object Object to identify.
    /// @return Its stable graph ID.
    [[nodiscard]] ObjectId GetOrCreateObjectGraphId(
        const NLS::Object& scope, const NLS::Object& object);
    /// @brief Records an authored graph identity.
    /// @param scope Scene or document owner.
    /// @param object Object to bind.
    /// @param id Authored graph ID.
    /// @return True when the mapping was accepted.
    [[nodiscard]] bool BindObjectGraphId(
        const NLS::Object& scope, const NLS::Object& object, ObjectId id);
    /// @brief Looks up an authored local file identifier.
    /// @param scope Scene or document owner.
    /// @param id Graph identity.
    /// @return Assigned file identifier if present.
    [[nodiscard]] std::optional<int64_t> FindObjectGraphLocalIdentifier(
        const NLS::Object& scope, ObjectId id) const;
    /// @brief Preserves a local identifier while rebuilding a graph.
    /// @param scope Scene or document owner.
    /// @param id Graph identity.
    /// @param localIdentifierInFile Authored file identifier.
    void BindObjectGraphLocalIdentifier(
        const NLS::Object& scope, ObjectId id, int64_t localIdentifierInFile);
    /// @brief Drops mappings for objects no longer alive.
    /// @param scope Scene or document owner.
    void PruneObjectGraphIds(const NLS::Object& scope);
    /// @brief Drops a single graph scope.
    /// @param scope Scene or document owner.
    void ClearObjectGraphIds(const NLS::Object& scope);
    /// @brief Looks up the document owning an object graph.
    /// @param scope Scene or document owner.
    /// @return Associated document ID if present.
    [[nodiscard]] std::optional<NLS::Guid> FindObjectGraphDocumentId(const NLS::Object& scope) const;
    /// @brief Associates a graph with a document.
    /// @param scope Scene or document owner.
    /// @param id Document ID.
    void BindObjectGraphDocumentId(const NLS::Object& scope, const NLS::Guid& id);
    /// @brief Looks up a persistent identity without allocating a slot.
    /// @param instanceID Runtime slot.
    /// @param identifier Receives the stored identity.
    /// @return True if the slot was registered.
    bool InstanceIDToObjectIdentifier(InstanceID instanceID, ObjectIdentifier& identifier) const;
    /// @brief Looks up a slot without reserving a new one.
    /// @param identifier Persistent identity.
    /// @param instanceID Receives the runtime slot.
    /// @return True when an associated slot exists.
    [[nodiscard]] bool TryGetInstanceID(
        const ObjectIdentifier& identifier,
        InstanceID& instanceID) const;
    /// @brief Keeps an identity reserved during reconstruction.
    /// @param identifier Identity to retain.
    /// @return True if the slot could be retained.
    [[nodiscard]] bool ReserveObjectIdentifier(const ObjectIdentifier& identifier);
    /// @brief Releases the reservation held for an identity.
    /// @param identifier Identity no longer needed.
    void ReleaseReservedObjectIdentifier(const ObjectIdentifier& identifier);
    /// @brief Resolves a runtime slot to file coordinates.
    /// @param instanceID Runtime slot.
    /// @param identifier Receives file coordinates.
    /// @return True if the identity could be converted.
    bool InstanceIDToSerializedObjectIdentifier(InstanceID instanceID, SerializedObjectIdentifier& identifier) const;
    /// @brief Resolves a persistent identity, reserving a slot as needed.
    /// @param identifier Persistent identity.
    /// @return Bound or reserved instance ID.
    InstanceID ObjectIdentifierToInstanceID(const ObjectIdentifier& identifier);
    /// @brief Maps a runtime slot to a local file reference.
    /// @param instanceID Runtime slot.
    /// @param identifier Receives file coordinates.
    void InstanceIDToLocalSerializedObjectIdentifier(InstanceID instanceID, LocalSerializedObjectIdentifier& identifier) const;
    /// @brief Resolves a file-local reference.
    /// @param identifier File coordinates.
    /// @param instanceID Receives the runtime slot.
    void LocalSerializedObjectIdentifierToInstanceID(const LocalSerializedObjectIdentifier& identifier, InstanceID& instanceID);

protected:
    /// @brief Retains one immutable publication while sharing the host's live object bindings.
    /// @param manifest Published asset metadata.
    explicit PersistentManager(RuntimeAssetManifest manifest);

private:
    friend class RuntimeAssetDatabase;
    /// @brief Selects the identity indexes associated with a newly accepted publication.
    /// @param manager New active manager.
    static void Activate(const std::shared_ptr<PersistentManager>& manager);
    /// @brief Detaches the publication only if it is still current.
    /// @param manager Owner being shut down.
    static void Deactivate(const std::shared_ptr<PersistentManager>& manager);

    struct FileIdentifierHash
    {
        size_t operator()(const FileIdentifier& identifier) const noexcept
        {
            size_t hash = identifier.guid.IsValid() ? std::hash<NLS::Guid>{}(identifier.guid) : std::hash<std::string>{}(identifier.path);
            hash ^= std::hash<int32_t>{}(static_cast<int32_t>(identifier.type)) + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
            return hash;
        }
    };

    struct ObjectIdentifierHash
    {
        size_t operator()(const ObjectIdentifier& identifier) const noexcept
        {
            size_t hash = std::hash<int64_t>{}(identifier.localIdentifierInFile);
            hash ^= (identifier.guid.IsValid() ? std::hash<NLS::Guid>{}(identifier.guid) : std::hash<std::string>{}(identifier.filePath)) + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
            hash ^= std::hash<int32_t>{}(static_cast<int32_t>(identifier.fileType)) + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
            return hash;
        }
    };

    static FileIdentifier MakeFileIdentifier(const ObjectIdentifier& identifier);
    void RefreshPathHintLocked(InstanceID instanceID, const ObjectIdentifier& hint);
    void RegisterExternalFileLocked(const ObjectIdentifier& identifier);
    void ReleaseReservedInstanceIDIfOrphanedLocked(InstanceID instanceID) const;
    void EraseInstanceMappingLocked(InstanceID instanceID, bool releaseReservedInstanceID);
    int32_t GetOrCreateExternalFileIndexLocked(const ObjectIdentifier& identifier) const;

    struct ObjectBindings;
    ObjectBindings& m_bindings;
    std::unique_ptr<const RuntimeAssetManifest> m_manifest;
};

/// @brief Maps a runtime slot to a local file reference.
/// @param id Runtime slot.
/// @param localIdentifier Receives file coordinates.
inline void InstanceIDToLocalSerializedObjectIdentifier(InstanceID id, LocalSerializedObjectIdentifier& localIdentifier)
{
    PersistentManager::Instance().InstanceIDToLocalSerializedObjectIdentifier(id, localIdentifier);
}

/// @brief Resolves a file-local reference.
/// @param localIdentifier File coordinates.
/// @param memoryID Receives the runtime slot.
inline void LocalSerializedObjectIdentifierToInstanceID(const LocalSerializedObjectIdentifier& localIdentifier, InstanceID& memoryID)
{
    PersistentManager::Instance().LocalSerializedObjectIdentifierToInstanceID(localIdentifier, memoryID);
}
} // namespace NLS::Engine
