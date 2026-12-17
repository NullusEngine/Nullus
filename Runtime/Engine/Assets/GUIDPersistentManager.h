#pragma once

#include "Assets/RuntimeAssetDatabase.h"
#include "Containers/Map.h"
#include "Serialize/PersistentManager.h"

namespace NLS::Engine
{
/// @brief Resolves editor and development-game assets through an immutable GUID publication.
class NLS_ENGINE_API GUIDPersistentManager final : public PersistentManager
{
public:
    /// @brief Indexes a publication by object key, local identifier and content path.
    /// @param manifest Accepted runtime manifest.
    explicit GUIDPersistentManager(RuntimeAssetManifest manifest);

    /// @brief Looks up a GUID and sub-asset key.
    /// @param reference Published asset key.
    /// @return Matching entry, or null.
    const RuntimeAssetManifestEntry* Resolve(const RuntimeAssetRef& reference) const override;

    /// @brief Looks up the primary entry in a GUID-owned file.
    /// @param file GUID and serialized file kind.
    /// @return Unique primary entry, or null.
    const RuntimeAssetManifestEntry* ResolvePrimary(const FileIdentifier& file) const override;

    /// @brief Looks up the local identifier of an object in a source file.
    /// @param file GUID and serialized file kind.
    /// @param localIdentifierInFile Object number in the file.
    /// @return Matching entry, or null.
    const RuntimeAssetManifestEntry* ResolveByLocalIdentifierInFile(
        const FileIdentifier& file, int64_t localIdentifierInFile) const override;

    /// @brief Looks up the published content location independently of its installation root.
    /// @param path Content storage path.
    /// @return Matching entry, or null.
    const RuntimeAssetManifestEntry* ResolveArtifactPath(const std::string& path) const override;

private:
    NLS::Map<RuntimeAssetRef, size_t, NLS::Base::AllocationCategory::Engine, RuntimeAssetRefHash> m_entryIndex;
    NLS::Map<std::string, size_t, NLS::Base::AllocationCategory::Engine> m_storageIndex;
    NLS::Map<RuntimeAssetLocalIdentifier, size_t, NLS::Base::AllocationCategory::Engine, RuntimeAssetLocalIdentifierHash> m_localIdentifierIndex;
};
} // namespace NLS::Engine
