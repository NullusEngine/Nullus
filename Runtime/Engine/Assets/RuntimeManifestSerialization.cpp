#include "Engine/Assets/RuntimeManifestSerialization.h"

#include <Json/json.hpp>

#include <algorithm>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <unordered_set>
#include "Serialize/PersistentManager.h"

namespace NLS::Engine
{
namespace
{
constexpr uint32_t kRuntimeManifestSchemaVersion = 1u;

using Json = nlohmann::json;

Json PackagedReference(const RuntimeAssetRef& reference)
{
    if (reference.assetId.IsValid() || !reference.subAssetKey.empty() || !reference.localIdentifierInFile || reference.filePath.empty() || NormalizeSerializedFilePath(reference.filePath) != reference.filePath)
        throw std::invalid_argument("Invalid packaged object identity.");
    return {{"file", reference.filePath}, {"localId", reference.localIdentifierInFile}};
}

Json PackagedReferences(const std::vector<RuntimeAssetRef>& references)
{
    auto values = Json::array();
    for (const auto& reference : references)
        values.push_back(PackagedReference(reference));
    return values;
}

Json SerializePackagedManifest(const RuntimeAssetManifest& manifest)
{
    Json json = {
        {"schemaVersion", kPathNameManifestVersion},
        {"targetPlatform", manifest.targetPlatform},
        {"roots", PackagedReferences(manifest.roots)},
        {"entries", Json::array()},
        {"assetPacks", Json::array()},
        {"preloadData", Json::array()}};
    for (const auto& entry : manifest.entries)
    {
        if (entry.assetId.IsValid())
            throw std::invalid_argument("A packaged file cannot carry a source GUID.");
        auto object = PackagedReference(entry.Reference());
        object["artifactType"] = static_cast<uint32_t>(entry.artifactType);
        object["artifactPath"] = entry.artifactPath;
        object["contentHash"] = entry.contentHash;
        object["primary"] = entry.primary;
        object["sourcePath"] = entry.sourcePath;
        object["subAssetKey"] = entry.subAssetKey;
        object["dependencies"] = PackagedReferences(entry.dependencies);
        json["entries"].push_back(std::move(object));
    }
    for (const auto& pack : manifest.assetPacks)
    {
        auto references = Json::array();
        for (const auto& entry : pack.entries)
            references.push_back(PackagedReference(entry.reference));
        json["assetPacks"].push_back({{"packName", pack.packName}, {"packVariant", pack.packVariant}, {"entries", std::move(references)}});
    }
    for (const auto& preload : manifest.preloadData)
        json["preloadData"].push_back({{"root", PackagedReference(preload.root)}, {"objects", PackagedReferences(preload.objects)}});
    return json;
}

RuntimeAssetRef ReadPackagedReference(const Json& json)
{
    if (!json.is_object() || json.contains("assetId") || !json.at("localId").is_number_integer())
        throw std::invalid_argument("Expected a packaged file and an integer localId.");
    RuntimeAssetRef reference;
    reference.filePath = json.at("file").get<std::string>();
    reference.localIdentifierInFile = json.at("localId").get<int64_t>();
    if (json.at("localId").is_number_unsigned() && reference.localIdentifierInFile < 0)
        throw std::invalid_argument("Packaged localId is out of range.");
    if (reference.filePath.empty() || !reference.localIdentifierInFile || NormalizeSerializedFilePath(reference.filePath) != reference.filePath)
        throw std::invalid_argument("Invalid packaged object in " + reference.filePath);
    return reference;
}

RuntimeAssetManifest ReadPackagedManifest(const Json& json)
{
    RuntimeAssetManifest manifest;
    manifest.schemaVersion = kPathNameManifestVersion;
    manifest.targetPlatform = json.at("targetPlatform").get<std::string>();
    if (manifest.targetPlatform.empty() || !json.at("entries").is_array() || json.at("entries").empty() || !json.at("assetPacks").is_array() || !json.at("preloadData").is_array())
        throw std::invalid_argument("Incomplete packaged runtime manifest.");

    std::unordered_map<RuntimeAssetRef, size_t, RuntimeAssetRefHash> indices;
    std::unordered_set<std::string> primaryFiles;
    for (const auto& object : json.at("entries"))
    {
        const auto ref = ReadPackagedReference(object);
        if (!indices.emplace(ref, manifest.entries.size()).second)
            throw std::invalid_argument("Duplicate packaged object in " + ref.filePath);
        RuntimeAssetManifestEntry entry;
        entry.filePath = ref.filePath;
        entry.localIdentifierInFile = ref.localIdentifierInFile;
        entry.artifactType = static_cast<Core::ArtifactType>(object.at("artifactType").get<int>());
        entry.artifactPath = object.at("artifactPath").get<std::string>();
        entry.contentHash = object.at("contentHash").get<std::string>();
        entry.primary = object.at("primary").get<bool>();
        entry.sourcePath = object.value("sourcePath", std::string{});
        entry.subAssetKey = object.value("subAssetKey", std::string{});
        const auto portable = Core::TryMakePortableContentArtifactPath(entry.artifactPath);
        if (entry.artifactType <= Core::ArtifactType::Unknown || entry.artifactType >= Core::ArtifactType::Count || portable.empty() || !IsRuntimePackagedAssetPath(entry.artifactPath) || entry.contentHash != "sha256:" + std::filesystem::path(portable).filename().generic_string() || (entry.primary && !primaryFiles.insert(entry.filePath).second))
            throw std::invalid_argument("Invalid packaged storage or type for " + ref.filePath);
        manifest.entries.push_back(std::move(entry));
    }

    const auto readReferences = [&](const Json& values)
    {
        if (!values.is_array())
            throw std::invalid_argument("Expected an array of packaged references.");
        std::vector<RuntimeAssetRef> references;
        std::unordered_set<RuntimeAssetRef, RuntimeAssetRefHash> seen;
        for (const auto& value : values)
        {
            auto ref = ReadPackagedReference(value);
            if (!indices.contains(ref) || !seen.insert(ref).second)
                throw std::invalid_argument("Missing or duplicate packaged reference to " + ref.filePath);
            references.push_back(std::move(ref));
        }
        return references;
    };
    manifest.roots = readReferences(json.at("roots"));
    for (size_t i = 0; i < manifest.entries.size(); ++i)
    {
        auto& entry = manifest.entries[i];
        entry.dependencies = readReferences(json.at("entries").at(i).at("dependencies"));
        if (entry.artifactType == Core::ArtifactType::Prefab)
            manifest.prefabEntries.push_back({entry.Reference(), entry.artifactPath, entry.dependencies});
    }
    std::set<std::pair<std::string, std::string>> packNames;
    for (const auto& group : json.at("assetPacks"))
    {
        RuntimeAssetPack pack;
        pack.packName = group.at("packName").get<std::string>();
        pack.packVariant = group.at("packVariant").get<std::string>();
        if (pack.packName.empty() || !packNames.emplace(pack.packName, pack.packVariant).second)
            throw std::invalid_argument("Missing or duplicate asset pack name.");
        for (const auto& ref : readReferences(group.at("entries")))
        {
            const auto& entry = manifest.entries[indices.at(ref)];
            pack.entries.push_back({ref, entry.artifactType, {}, entry.artifactPath, entry.contentHash, entry.dependencies, {}});
        }
        manifest.assetPacks.push_back(std::move(pack));
    }
    std::unordered_set<RuntimeAssetRef, RuntimeAssetRefHash> pending(manifest.roots.begin(), manifest.roots.end());
    for (const auto& preload : json.at("preloadData"))
    {
        PreloadData data;
        data.root = ReadPackagedReference(preload.at("root"));
        data.objects = readReferences(preload.at("objects"));
        if (!pending.erase(data.root) || data.objects.empty() || data.objects.back() != data.root)
            throw std::invalid_argument("Invalid preload root " + data.root.filePath);
        std::unordered_set<RuntimeAssetRef, RuntimeAssetRefHash> required;
        std::vector<RuntimeAssetRef> stack{data.root};
        while (!stack.empty())
        {
            auto ref = std::move(stack.back());
            stack.pop_back();
            if (required.insert(ref).second)
            {
                const auto& edges = manifest.entries[indices.at(ref)].dependencies;
                stack.insert(stack.end(), edges.begin(), edges.end());
            }
        }
        if (required.size() != data.objects.size() || std::any_of(data.objects.begin(), data.objects.end(), [&](const auto& item)
                                                                  { return !required.contains(item); }))
            throw std::invalid_argument("Preload data does not match the dependencies of " + data.root.filePath);
        manifest.preloadData.push_back(std::move(data));
    }
    if (!pending.empty())
        throw std::invalid_argument("Missing preload data for a packaged root.");
    return manifest;
}

nlohmann::json ReferenceToJson(const RuntimeAssetRef& reference)
{
    nlohmann::json json;
    json["assetId"] = reference.assetId.ToString();
    json["subAssetKey"] = reference.subAssetKey;
    return json;
}

std::optional<RuntimeAssetRef> ReferenceFromJson(const nlohmann::json& json)
{
    const auto guid = NLS::Guid::TryParse(json.value("assetId", std::string {}));
    if (!guid.has_value())
        return std::nullopt;
    RuntimeAssetRef reference;
    reference.assetId = NLS::Core::AssetId(*guid);
    reference.subAssetKey = json.value("subAssetKey", std::string {});
    return reference;
}
} // namespace

std::string SerializeRuntimeAssetManifest(const RuntimeAssetManifest& manifest)
{
    if (manifest.schemaVersion == kPathNameManifestVersion)
        return SerializePackagedManifest(manifest).dump(2);
    if (manifest.schemaVersion != kRuntimeManifestSchemaVersion)
        throw std::invalid_argument("Unsupported runtime manifest schema.");

    nlohmann::json json;
    json["schemaVersion"] = manifest.schemaVersion;
    json["targetPlatform"] = manifest.targetPlatform;

    nlohmann::json roots = nlohmann::json::array();
    for (const auto& root : manifest.roots)
        roots.push_back(ReferenceToJson(root));
    json["roots"] = std::move(roots);

    nlohmann::json entries = nlohmann::json::array();
    for (const auto& entry : manifest.entries)
    {
        nlohmann::json dependencies = nlohmann::json::array();
        for (const auto& dependency : entry.dependencies)
            dependencies.push_back(ReferenceToJson(dependency));
        entries.push_back({
            {"assetId", entry.assetId.ToString()},
            {"subAssetKey", entry.subAssetKey},
            {"artifactType", static_cast<uint32_t>(entry.artifactType)},
            {"loaderId", entry.loaderId},
            {"artifactPath", entry.artifactPath},
            {"contentHash", entry.contentHash},
            {"codecId", entry.codecId},
            {"primary", entry.primary},
            {"sourcePath", entry.sourcePath},
            {"dependencies", std::move(dependencies)}});
    }
    json["entries"] = std::move(entries);

    nlohmann::json prefabs = nlohmann::json::array();
    for (const auto& prefab : manifest.prefabEntries)
    {
        nlohmann::json dependencies = nlohmann::json::array();
        for (const auto& dependency : prefab.dependencies)
            dependencies.push_back(ReferenceToJson(dependency));
        prefabs.push_back({
            {"prefab", ReferenceToJson(prefab.prefab)},
            {"graphArtifactPath", prefab.graphArtifactPath},
            {"dependencies", std::move(dependencies)}});
    }
    json["prefabEntries"] = std::move(prefabs);

    nlohmann::json packs = nlohmann::json::array();
    for (const auto& pack : manifest.assetPacks)
    {
        nlohmann::json packEntries = nlohmann::json::array();
        for (const auto& entry : pack.entries)
        {
            nlohmann::json dependencies = nlohmann::json::array();
            for (const auto& dependency : entry.dependencies)
                dependencies.push_back(ReferenceToJson(dependency));
            packEntries.push_back({
                {"reference", ReferenceToJson(entry.reference)},
                {"artifactType", static_cast<uint32_t>(entry.artifactType)},
                {"loaderId", entry.loaderId},
                {"artifactPath", entry.artifactPath},
                {"contentHash", entry.contentHash},
                {"codecId", entry.codecId},
                {"dependencies", std::move(dependencies)}});
        }
        packs.push_back({
            {"packName", pack.packName},
            {"packVariant", pack.packVariant},
            {"entries", std::move(packEntries)}});
    }
    json["assetPacks"] = std::move(packs);

    return json.dump(2);
}

std::optional<RuntimeAssetManifest> DeserializeRuntimeAssetManifest(
    const std::string& json,
    std::string* diagnostics)
{
    try
    {
        const auto parsed = nlohmann::json::parse(json);
        RuntimeAssetManifest manifest;
        if (diagnostics)
            diagnostics->clear();
        manifest.schemaVersion = parsed.value("schemaVersion", kRuntimeManifestSchemaVersion);
        if (manifest.schemaVersion == kPathNameManifestVersion)
            return ReadPackagedManifest(parsed);
        if (manifest.schemaVersion != kRuntimeManifestSchemaVersion)
            throw std::invalid_argument("Unsupported runtime manifest schema.");
        manifest.targetPlatform = parsed.value("targetPlatform", std::string {});

        if (parsed.contains("roots") && parsed["roots"].is_array())
        {
            for (const auto& root : parsed["roots"])
            {
                if (auto reference = ReferenceFromJson(root); reference.has_value())
                    manifest.roots.push_back(std::move(*reference));
            }
        }
        if (parsed.contains("entries") && parsed["entries"].is_array())
        {
            for (const auto& entryJson : parsed["entries"])
            {
                const auto guid = NLS::Guid::TryParse(entryJson.value("assetId", std::string {}));
                if (!guid.has_value())
                    continue;
                RuntimeAssetManifestEntry entry;
                entry.assetId = NLS::Core::AssetId(*guid);
                entry.subAssetKey = entryJson.value("subAssetKey", std::string {});
                entry.artifactType = static_cast<NLS::Core::ArtifactType>(
                    entryJson.value("artifactType", 0u));
                entry.loaderId = entryJson.value("loaderId", std::string {});
                entry.artifactPath = entryJson.value("artifactPath", std::string {});
                entry.contentHash = entryJson.value("contentHash", std::string {});
                entry.codecId = entryJson.value("codecId", std::string {});
                entry.sourcePath = entryJson.value("sourcePath", std::string {});
                entry.primary = entryJson.value("primary", false);
                if (entryJson.contains("dependencies") && entryJson["dependencies"].is_array())
                {
                    for (const auto& dependency : entryJson["dependencies"])
                    {
                        if (auto reference = ReferenceFromJson(dependency); reference.has_value())
                            entry.dependencies.push_back(std::move(*reference));
                    }
                }
                manifest.entries.push_back(std::move(entry));
            }
        }
        if (parsed.contains("prefabEntries") && parsed["prefabEntries"].is_array())
        {
            for (const auto& prefabJson : parsed["prefabEntries"])
            {
                RuntimePrefabManifestEntry prefab;
                if (prefabJson.contains("prefab"))
                {
                    if (auto reference = ReferenceFromJson(prefabJson["prefab"]); reference.has_value())
                        prefab.prefab = std::move(*reference);
                }
                prefab.graphArtifactPath = prefabJson.value("graphArtifactPath", std::string {});
                if (prefabJson.contains("dependencies") && prefabJson["dependencies"].is_array())
                {
                    for (const auto& dependency : prefabJson["dependencies"])
                    {
                        if (auto reference = ReferenceFromJson(dependency); reference.has_value())
                            prefab.dependencies.push_back(std::move(*reference));
                    }
                }
                manifest.prefabEntries.push_back(std::move(prefab));
            }
        }
        if (parsed.contains("assetPacks") && parsed["assetPacks"].is_array())
        {
            for (const auto& packJson : parsed["assetPacks"])
            {
                RuntimeAssetPack pack;
                pack.packName = packJson.value("packName", std::string {});
                pack.packVariant = packJson.value("packVariant", std::string {});
                if (packJson.contains("entries") && packJson["entries"].is_array())
                {
                    for (const auto& entryJson : packJson["entries"])
                    {
                        RuntimeAssetPackEntry entry;
                        if (entryJson.contains("reference"))
                        {
                            if (auto reference = ReferenceFromJson(entryJson["reference"]); reference.has_value())
                                entry.reference = std::move(*reference);
                        }
                        entry.artifactType = static_cast<NLS::Core::ArtifactType>(
                            entryJson.value("artifactType", 0u));
                        entry.loaderId = entryJson.value("loaderId", std::string {});
                        entry.artifactPath = entryJson.value("artifactPath", std::string {});
                        entry.contentHash = entryJson.value("contentHash", std::string {});
                        entry.codecId = entryJson.value("codecId", std::string {});
                        if (entryJson.contains("dependencies") && entryJson["dependencies"].is_array())
                        {
                            for (const auto& dependency : entryJson["dependencies"])
                            {
                                if (auto reference = ReferenceFromJson(dependency); reference.has_value())
                                    entry.dependencies.push_back(std::move(*reference));
                            }
                        }
                        pack.entries.push_back(std::move(entry));
                    }
                }
                manifest.assetPacks.push_back(std::move(pack));
            }
        }

        if (manifest.entries.empty())
        {
            if (diagnostics != nullptr)
                *diagnostics = "runtime manifest contains no entries";
            return std::nullopt;
        }
        return manifest;
    }
    catch (const std::exception& exception)
    {
        if (diagnostics != nullptr)
            *diagnostics = exception.what();
        return std::nullopt;
    }
}
} // namespace NLS::Engine
