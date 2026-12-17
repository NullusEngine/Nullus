#include "Assets/GUIDPersistentManager.h"
#include "Serialize/ObjectGraphDocument.h"

#include <filesystem>

namespace NLS::Engine
{
GUIDPersistentManager::GUIDPersistentManager(RuntimeAssetManifest manifest)
    : PersistentManager(std::move(manifest))
{
    m_entryIndex.reserve(GetManifest().entries.size());
    m_localIdentifierIndex.reserve(GetManifest().entries.size());
    for (size_t index = 0u; index < GetManifest().entries.size(); ++index)
    {
        const auto& entry = GetManifest().entries[index];
        const auto portable = Core::TryMakePortableContentArtifactPath(entry.artifactPath);
        if (!portable.empty())
            m_storageIndex.emplace(std::filesystem::path(portable).filename().string(), index);
        m_entryIndex[{entry.assetId, entry.subAssetKey}] = index;
        m_localIdentifierIndex[{
            entry.assetId,
            MakeLocalIdentifierInFile(entry.assetId.GetGuid(), entry.subAssetKey)}]
            = index;
    }
}

const RuntimeAssetManifestEntry* GUIDPersistentManager::Resolve(const RuntimeAssetRef& reference) const
{
    const auto found = m_entryIndex.find(reference);
    if (found != m_entryIndex.end() && found->second < GetManifest().entries.size())
        return &GetManifest().entries[found->second];
    return nullptr;
}

const RuntimeAssetManifestEntry* GUIDPersistentManager::ResolvePrimary(
    const FileIdentifier& file) const
{
    const NLS::Core::AssetId assetId(file.guid);
    if (!assetId.IsValid())
        return nullptr;

    const RuntimeAssetManifestEntry* primary = nullptr;
    const RuntimeAssetManifestEntry* only = nullptr;
    size_t count = 0;
    for (const auto& entry : GetManifest().entries)
    {
        if (entry.assetId != assetId)
            continue;
        if (entry.primary || entry.subAssetKey.empty())
        {
            if (primary)
                return nullptr;
            primary = &entry;
        }
        only = &entry;
        ++count;
    }
    if (primary || count <= 1)
        return primary ? primary : only;
    // Older manifests carry primary references in roots. Multiple selected
    // sub-assets without a declared primary cannot resolve a GUID-only request.
    for (const auto& root : GetManifest().roots)
        if (root.assetId == assetId && !root.subAssetKey.empty())
        {
            const auto* entry = Resolve(root);
            if (primary && primary != entry)
                return nullptr;
            primary = entry;
        }
    return primary;
}

const RuntimeAssetManifestEntry* GUIDPersistentManager::ResolveByLocalIdentifierInFile(
    const FileIdentifier& file,
    int64_t localIdentifierInFile) const
{
    const NLS::Core::AssetId assetId(file.guid);
    const auto found = m_localIdentifierIndex.find({assetId, localIdentifierInFile});
    if (found != m_localIdentifierIndex.end() && found->second < GetManifest().entries.size())
        return &GetManifest().entries[found->second];
    if (assetId.IsValid() && localIdentifierInFile == MakeLocalIdentifierInFile(assetId.GetGuid()))
        return ResolvePrimary(file);
    return nullptr;
}

const RuntimeAssetManifestEntry* GUIDPersistentManager::ResolveArtifactPath(const std::string& path) const
{
    const auto portable = Core::TryMakePortableContentArtifactPath(path);
    if (portable.empty())
        return nullptr;
    const auto found = m_storageIndex.find(std::filesystem::path(portable).filename().string());
    return found != m_storageIndex.end() ? &GetManifest().entries[found->second] : nullptr;
}
} // namespace NLS::Engine
