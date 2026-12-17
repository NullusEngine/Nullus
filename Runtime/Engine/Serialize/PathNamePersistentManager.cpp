#include "Serialize/PathNamePersistentManager.h"

#include "Assets/ArtifactReader.h"
#include "Assets/ContentSource.h"

#include <algorithm>
#include <charconv>
#include <unordered_set>
#include <stdexcept>

namespace NLS::Engine
{
PathNamePersistentManager::PathNamePersistentManager(RuntimeAssetManifest manifest)
    : PersistentManager(std::move(manifest))
{
    const auto& entries = GetManifest().entries;
    for (size_t index = 0; index < entries.size(); ++index)
    {
        const auto& entry = entries[index];
        if (entry.assetId.IsValid() || entry.filePath.empty() || NormalizeSerializedFilePath(entry.filePath) != entry.filePath || !entry.localIdentifierInFile || !m_objects[entry.filePath].emplace(entry.localIdentifierInFile, index).second)
            throw std::invalid_argument("Invalid or duplicate packaged object in " + entry.filePath);
        const auto portable = Core::TryMakePortableContentArtifactPath(entry.artifactPath);
        if (!portable.empty())
        {
            const auto [found, inserted] = m_storage.try_emplace(portable, index);
            if (!inserted)
                found->second = entries.size();
        }
    }
}

const PathNamePersistentManager* PathNamePersistentManager::Active()
{
    return Core::ServiceLocator::Contains<RuntimeAssetDatabase>() ? Core::ServiceLocator::Get<RuntimeAssetDatabase>().PlayerFiles() : nullptr;
}

std::shared_ptr<const RuntimeAssetDatabase> PathNamePersistentManager::CurrentManifestSnapshot() const
{
    if (Active() != this)
        return {};
    const std::lock_guard lock(m_resourceMutex);
    auto snapshot = m_snapshot.lock();
    if (!snapshot)
    {
        snapshot = std::make_shared<const RuntimeAssetDatabase>(Core::ServiceLocator::Get<RuntimeAssetDatabase>());
        m_snapshot = snapshot;
    }
    return snapshot;
}

Core::ResourceLifetimeResourceType PathNamePersistentManager::LifetimeType(Core::ArtifactType type)
{
    using Lifetime = Core::ResourceLifetimeResourceType;
    static const std::unordered_map<Core::ArtifactType, Lifetime> kinds{
        {Core::ArtifactType::Mesh, Lifetime::Mesh},
        {Core::ArtifactType::Texture, Lifetime::Texture},
        {Core::ArtifactType::Material, Lifetime::Material}};
    const auto found = kinds.find(type);
    return found == kinds.end() ? Lifetime::GenericAsset : found->second;
}

std::shared_ptr<void> PathNamePersistentManager::GetOrCreate(
    const std::string& key, AssetLoadError& error, const std::function<std::shared_ptr<void>()>& create) const
{
    const std::lock_guard lock(m_resourceMutex);
    if (auto resource = m_resources[key].lock())
    {
        error = {};
        return resource;
    }
    thread_local std::unordered_set<std::string> decoding;
    if (!decoding.insert(key).second)
    {
        error = {AssetLoadErrorCode::DependencyCycle, "Recursive packaged resource load: " + key};
        return {};
    }
    struct EndDecode
    {
        std::unordered_set<std::string>& active;
        const std::string& key;
        ~EndDecode() { active.erase(key); }
    } guard{decoding, key};
    try
    {
        auto resource = create();
        if (resource)
            m_resources[key] = resource;
        else
            m_resources.erase(key);
        return resource;
    }
    catch (const std::exception& failure)
    {
        m_resources.erase(key);
        error = {AssetLoadErrorCode::DecodeFailed, failure.what()};
        return {};
    }
}

const RuntimeAssetManifestEntry* PathNamePersistentManager::Resolve(const RuntimeAssetRef& reference) const
{
    if (reference.assetId.IsValid() || !reference.subAssetKey.empty())
        return nullptr;
    const FileIdentifier file{{}, FileType::SerializedAssetType, reference.filePath};
    return reference.localIdentifierInFile ? ResolveByLocalIdentifierInFile(file, reference.localIdentifierInFile) : ResolvePrimary(file);
}

const RuntimeAssetManifestEntry* PathNamePersistentManager::ResolvePrimary(const FileIdentifier& file) const
{
    if (file.guid.IsValid() || file.type != FileType::SerializedAssetType)
        return nullptr;
    const auto found = m_objects.find(NormalizeSerializedFilePath(file.path));
    if (found == m_objects.end())
        return nullptr;
    const RuntimeAssetManifestEntry* primary = nullptr;
    for (const auto& [local, index] : found->second)
    {
        const auto& entry = GetManifest().entries[index];
        if (entry.primary || found->second.size() == 1u)
        {
            if (primary)
                return nullptr;
            primary = &entry;
        }
    }
    return primary;
}

const RuntimeAssetManifestEntry* PathNamePersistentManager::ResolveByLocalIdentifierInFile(
    const FileIdentifier& file, int64_t localIdentifierInFile) const
{
    if (file.guid.IsValid() || file.type != FileType::SerializedAssetType || !localIdentifierInFile)
        return nullptr;
    const auto found = m_objects.find(NormalizeSerializedFilePath(file.path));
    if (found == m_objects.end())
        return nullptr;
    const auto object = found->second.find(localIdentifierInFile);
    return object == found->second.end() ? nullptr : &GetManifest().entries[object->second];
}

const RuntimeAssetManifestEntry* PathNamePersistentManager::ResolveArtifactPath(const std::string& path) const
{
    const auto found = m_storage.find(Core::TryMakePortableContentArtifactPath(path));
    return found == m_storage.end() || found->second >= GetManifest().entries.size() ? nullptr : &GetManifest().entries[found->second];
}

const RuntimeAssetManifestEntry* PathNamePersistentManager::ResolveRoot(
    std::string_view path, std::string_view localId, Core::ArtifactType expectedType) const
{
    int64_t id = 0;
    const auto parsed = std::from_chars(localId.data(), localId.data() + localId.size(), id);
    if (parsed.ec != std::errc{} || parsed.ptr != localId.data() + localId.size() || !id || path.empty() || NormalizeSerializedFilePath(path) != path)
        return nullptr;
    const RuntimeAssetRef key{{}, {}, std::string(path), id};
    const auto& roots = GetManifest().roots;
    if (std::find(roots.begin(), roots.end(), key) == roots.end())
        return nullptr;
    const auto* entry = Resolve(key);
    return entry && entry->artifactType == expectedType ? entry : nullptr;
}

std::optional<Core::SerializedFile> PathNamePersistentManager::Read(
    const RuntimeAssetRef& reference, Core::ArtifactType expectedType, std::string& error) const
{
    const auto* entry = Resolve(reference);
    if (!entry || !IsRuntimePackagedAssetPath(entry->artifactPath) || entry->contentHash.empty() || !Core::ContentSourceTable::Get().Exists(entry->artifactPath))
    {
        error = "Missing packaged serialized file " + reference.filePath;
        return std::nullopt;
    }
    Core::ArtifactReadOptions options;
    options.expectedType = entry->artifactType;
    auto file = Core::ReadArtifactFileChunked(entry->artifactPath, options, &error, entry->contentHash);
    if (!file)
        return std::nullopt;
    const auto& metadata = file->metadata;
    const auto* object = metadata.FindObject(entry->localIdentifierInFile);
    if (metadata.sourceAssetId.IsValid() || !metadata.dependencies.empty() || !object || metadata.types.empty() || object->typeIndex >= metadata.types.size() || metadata.types[object->typeIndex].artifactType != entry->artifactType || metadata.types.front().artifactType != entry->artifactType || (expectedType != Core::ArtifactType::Unknown && metadata.types.front().artifactType != expectedType) || !IsRuntimeAssetPlatformCompatible(metadata.artifactType, metadata.targetPlatform, GetManifest().targetPlatform))
    {
        error = "Packaged object type, identity or target mismatch in " + entry->filePath;
        return std::nullopt;
    }
    std::unordered_set<std::string> externals;
    for (const auto& dep : entry->dependencies)
    {
        if (!Resolve(dep))
        {
            error = "Missing external reference " + dep.filePath + " in " + entry->filePath;
            return std::nullopt;
        }
        externals.insert(dep.filePath);
    }
    for (const auto& item : metadata.externals)
    {
        if (item.assetId.IsValid() || !externals.erase(item.path))
        {
            error = "Unexpected external file in " + entry->filePath;
            return std::nullopt;
        }
    }
    if (!externals.empty())
    {
        error = "Incomplete external file table in " + entry->filePath;
        return std::nullopt;
    }
    error.clear();
    return file;
}
} // namespace NLS::Engine
