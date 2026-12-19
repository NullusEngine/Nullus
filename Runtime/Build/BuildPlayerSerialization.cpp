#include "BuildDependencyCollector.h"

#include "Assets/ArtifactReader.h"
#include "Engine/Assets/PlayerArtifactTransfer.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace NLS::Build
{
namespace
{
using Engine::GetPlayerArtifactTransfer;
using Engine::RuntimeAssetManifestEntry;
using Engine::RuntimeAssetRef;
using Engine::RuntimeAssetRefHash;

std::string PlayerFileName(const RuntimeAssetManifestEntry& entry, size_t ordinal)
{
    const auto& transfer = GetPlayerArtifactTransfer(entry.artifactType);
    if (transfer.level)
        return "levels/" + std::to_string(ordinal);
    const auto folder = entry.sourcePath.find("/Resources/") != std::string::npos ? "resources/" : "sharedassets/";
    return folder + std::to_string(ordinal) + std::string(transfer.extension);
}

void StorePlayerFile(const std::filesystem::path& path, const std::string& hash, const std::vector<uint8_t>& bytes)
{
    if (std::filesystem::exists(path))
    {
        if (Core::BuildArtifactStorageFileNameFromFile(path) != hash)
            throw std::runtime_error("Player cache content mismatch at " + path.generic_string());
        return;
    }
    std::filesystem::create_directories(path.parent_path());
    const auto staging = path.parent_path() / Guid::New().ToString();
    std::ofstream output(staging, std::ios::binary);
    if (!output)
        throw std::runtime_error("Cannot open player cache file " + staging.generic_string());
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    std::error_code error;
    if (output)
        std::filesystem::rename(staging, path, error);
    if (!output || error)
    {
        std::filesystem::remove(staging, error);
        if (Core::BuildArtifactStorageFileNameFromFile(path) != hash)
            throw std::runtime_error("Cannot commit player cache file " + path.generic_string());
    }
}

std::vector<RuntimeAssetRef> OrderedDependencies(
    const RuntimeAssetRef& root, const std::unordered_map<RuntimeAssetRef, size_t, RuntimeAssetRefHash>& index,
    const std::vector<RuntimeAssetManifestEntry>& entries)
{
    std::vector<RuntimeAssetRef> result;
    std::unordered_set<RuntimeAssetRef, RuntimeAssetRefHash> visited{root};
    std::vector<std::pair<size_t, size_t>> stack{{index.at(root), 0u}};
    while (!stack.empty())
    {
        auto& [current, offset] = stack.back();
        const auto& entry = entries[current];
        if (offset == entry.dependencies.size())
        {
            result.push_back(entry.Reference());
            stack.pop_back();
            continue;
        }
        const auto& child = entry.dependencies[offset++];
        if (visited.insert(child).second)
            stack.emplace_back(index.at(child), 0u);
    }
    return result;
}
} // namespace

bool BuildDependencyCollector::SerializeForPlayer(
    DependencyCollectionResult& collection, const std::filesystem::path& outputRoot, std::string& error)
{
    std::string transferring;
    try
    {
        if (collection.manifest.schemaVersion != 1u || collection.manifest.entries.empty() || collection.manifest.roots.empty() || outputRoot.empty())
            throw std::invalid_argument("A player needs cooked roots and a writable output cache.");
        const Engine::RuntimeAssetDatabase source(collection.manifest);
        const auto& catalog = source.GetManifest();
        const auto& entries = catalog.entries;
        std::unordered_map<std::string, const CollectedArtifact*> inputs;
        for (const auto& artifact : collection.artifacts)
            inputs.try_emplace(artifact.artifactPath, &artifact);
        std::vector<size_t> order(entries.size());
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](size_t left, size_t right)
                  {
            const auto& a = entries[left];
            const auto& b = entries[right];
            return std::tie(a.sourcePath, a.subAssetKey, a.contentHash) < std::tie(b.sourcePath, b.subAssetKey, b.contentHash); });
        std::vector<RuntimeAssetRef> targets(entries.size());
        std::unordered_map<Core::AssetId, std::vector<size_t>> siblings;
        for (size_t i = 0; i < order.size(); ++i)
        {
            const auto index = order[i];
            const auto& entry = entries[index];
            if (!entry.assetId.IsValid() || source.Resolve(entry.Reference()) != &entry)
                throw std::invalid_argument("Duplicate or invalid development object.");
            targets[index] = {{}, {}, PlayerFileName(entry, i), 1};
            siblings[entry.assetId].push_back(index);
        }
        const auto lookup = [&](const RuntimeAssetRef& ref)
        {
            const auto* entry = source.Resolve(ref);
            if (!entry)
                throw std::invalid_argument("No imported object for " + ref.assetId.ToString() + "#" + ref.subAssetKey);
            return static_cast<size_t>(entry - entries.data());
        };
        DependencyCollectionResult result;
        result.manifest.schemaVersion = Engine::kPathNameManifestVersion;
        result.manifest.targetPlatform = catalog.targetPlatform;
        std::vector<size_t> pending;
        std::unordered_set<size_t> queued;
        const auto enqueue = [&](size_t index)
        {
            if (queued.insert(index).second)
                pending.push_back(index);
            return targets[index];
        };
        for (const auto& root : catalog.roots)
        {
            const auto index = lookup(root);
            const auto reference = enqueue(index);
            if (std::find(result.manifest.roots.begin(), result.manifest.roots.end(), reference) == result.manifest.roots.end())
                result.manifest.roots.push_back(reference);
            const auto type = entries[index].artifactType;
            if (GetPlayerArtifactTransfer(type).includeSiblings)
                for (auto sibling : siblings.at(root.assetId))
                    enqueue(sibling);
        }
        for (const auto& pack : catalog.assetPacks)
            for (const auto& item : pack.entries)
                enqueue(lookup(item.reference));

        std::unordered_map<RuntimeAssetRef, size_t, RuntimeAssetRefHash> outputIndex;
        std::unordered_map<std::string, std::string> packageByPath;
        std::unordered_set<size_t> writing;
        const auto serialize = [&](const auto& self, size_t index) -> void
        {
            if (outputIndex.contains(targets[index]))
                return;
            if (!writing.insert(index).second)
                throw std::invalid_argument("Cyclic content hash dependency in resource " + entries[index].sourcePath);
            const auto& original = entries[index];
            transferring = original.sourcePath + "#" + original.subAssetKey;
            const auto* input = inputs.at(original.artifactPath);
            Core::ArtifactReadOptions options;
            options.expectedType = original.artifactType;
            options.expectedCodecId = original.codecId;
            options.requireRuntimeAuthorization = false;
            std::string readError;
            auto file = Core::ReadArtifactFileChunked(input->hostPath, options, &readError, original.contentHash);
            if (!file)
                throw std::invalid_argument(readError);
            auto& metadata = file->metadata;
            if (metadata.sourceAssetId != original.assetId || metadata.subAssetKey != original.subAssetKey || !Engine::IsRuntimeAssetPlatformCompatible(original.artifactType, metadata.targetPlatform, catalog.targetPlatform))
                throw std::invalid_argument("Cooked file identity does not match the catalog.");
            RuntimeAssetManifestEntry entry;
            entry.filePath = targets[index].filePath;
            entry.localIdentifierInFile = 1;
            entry.primary = original.primary;
            entry.artifactType = original.artifactType;
            entry.sourcePath = original.sourcePath;
            entry.subAssetKey = original.subAssetKey;
            const auto external = [&](size_t destination)
            {
                const auto ref = enqueue(destination);
                if (index != destination && std::find(entry.dependencies.begin(), entry.dependencies.end(), ref) == entry.dependencies.end())
                    entry.dependencies.push_back(ref);
                return ref;
            };
            const auto mapReference = [&](const Core::AssetReference& value) -> Core::AssetReference
            {
                const auto* target = source.ResolveSourceReference(value);
                if (!target)
                    throw std::invalid_argument("Unresolved or ambiguous transferred reference " + value.Key() + " (local ID " + std::to_string(value.localId) + ")");
                const auto ref = external(static_cast<size_t>(target - entries.data()));
                return {{}, target->subAssetKey, ref.filePath, ref.localIdentifierInFile};
            };
            const auto mapIdentifier = [&](const Engine::ObjectIdentifier& identifier)
            {
                const auto* target = source.ResolveObject(identifier);
                if (!target)
                    throw std::invalid_argument("Unresolved object reference " + identifier.guid.ToString() + "#" + std::to_string(identifier.localIdentifierInFile));
                const auto ref = external(static_cast<size_t>(target - entries.data()));
                return Engine::ObjectIdentifier::Packaged(ref.filePath, ref.localIdentifierInFile);
            };
            const auto mapResource = [&](Core::AssetId id, const std::string& key, std::string& hash)
            {
                const auto target = lookup({id, key});
                if (!hash.empty() && hash != entries[target].contentHash)
                    throw std::invalid_argument("Stale resource " + id.ToString() + "#" + key);
                const auto ref = external(target);
                if (!hash.empty() || !writing.contains(target))
                {
                    self(self, target);
                    transferring = original.sourcePath + "#" + original.subAssetKey;
                    hash = result.manifest.entries.at(outputIndex.at(ref)).contentHash;
                }
                return ref.filePath;
            };
            const auto& transfer = GetPlayerArtifactTransfer(entry.artifactType);
            transfer.rewrite(*file, {entry.filePath, mapReference, mapIdentifier, mapResource});
            for (const auto& dep : original.dependencies)
                external(lookup(dep));
            metadata.externals.clear();
            for (const auto& dep : entry.dependencies)
                metadata.externals.push_back({{}, dep.filePath});
            metadata.sourceAssetId = {};
            metadata.dependencies.clear();
            metadata.subAssetKey.clear();
            metadata.importerId.clear();
            metadata.importerVersion = 0;
            metadata.displayName.clear();
            const auto bytes = Core::WriteSerializedFile(std::move(metadata), file->payload);
            if (bytes.empty())
                throw std::invalid_argument("Cannot serialize the player file.");
            const auto hash = Core::BuildArtifactStorageFileName(bytes.data(), bytes.size());
            entry.contentHash = "sha256:" + hash;
            entry.artifactPath = (std::filesystem::path("Artifacts") / Core::BuildArtifactStorageRelativePath(hash)).generic_string();
            auto output = *input;
            output.hostPath = outputRoot / entry.artifactPath;
            output.artifactPath = entry.artifactPath;
            output.size = bytes.size();
            output.reference = entry.filePath + "#1";
            const auto [owner, added] = packageByPath.emplace(entry.artifactPath, output.package);
            if (!added && owner->second != output.package)
                owner->second = "base";
            if (added)
            {
                StorePlayerFile(output.hostPath, hash, bytes);
                result.artifacts.push_back(std::move(output));
            }
            if (transfer.prefab)
                result.manifest.prefabEntries.push_back({entry.Reference(), entry.artifactPath, entry.dependencies});
            outputIndex.emplace(entry.Reference(), result.manifest.entries.size());
            result.manifest.entries.push_back(std::move(entry));
            writing.erase(index);
        };
        for (size_t cursor = 0; cursor < pending.size(); ++cursor)
            serialize(serialize, pending[cursor]);
        for (auto& file : result.artifacts)
            file.package = packageByPath.at(file.artifactPath);
        for (const auto& root : result.manifest.roots)
            result.manifest.preloadData.push_back({root, OrderedDependencies(root, outputIndex, result.manifest.entries)});
        for (const auto& input : catalog.assetPacks)
        {
            Engine::RuntimeAssetPack pack;
            pack.packName = input.packName;
            pack.packVariant = input.packVariant;
            std::vector<std::string> paths;
            for (const auto& item : input.entries)
            {
                const auto key = targets[lookup(item.reference)];
                const auto& entry = result.manifest.entries[outputIndex.at(key)];
                pack.entries.push_back({key, entry.artifactType, {}, entry.artifactPath, entry.contentHash, entry.dependencies, {}});
                if (packageByPath.at(entry.artifactPath) == input.packName && std::find(paths.begin(), paths.end(), entry.artifactPath) == paths.end())
                    paths.push_back(entry.artifactPath);
            }
            result.manifest.assetPacks.push_back(std::move(pack));
            result.packageArtifactPaths.emplace_back(input.packName, std::move(paths));
        }
        result.rawFiles = std::move(collection.rawFiles);
        collection = std::move(result);
        error.clear();
        return true;
    }
    catch (const std::exception& exception)
    {
        error = "Cannot serialize " + transferring + " for Player: " + exception.what();
        return false;
    }
}
} // namespace NLS::Build
