#include "Serialize/ObjectGraphArtifact.h"

#include "Serialize/ObjectGraphBinaryCache.h"
#include "Serialize/ObjectGraphReader.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace NLS::Engine
{
bool WriteObjectGraphArtifact(const ObjectGraphDocument& document, Core::ArtifactPayload& artifact, std::string& error,
                              const std::function<ObjectIdentifier(const ObjectIdentifier&)>& remap,
                              const std::function<Core::AssetReference(const Core::AssetReference&)>& remapAsset)
{
    const bool prefab = artifact.artifactType == Core::ArtifactType::Prefab;
    if ((!prefab && artifact.artifactType != Core::ArtifactType::Scene) || document.format != (prefab ? "Nullus.ObjectGraph.Prefab" : "Nullus.ObjectGraph.Scene"))
    {
        error = "Object graph format does not match the destination asset type.";
        return false;
    }

    std::vector<Core::SerializedObjectInfo> objects;
    auto bytes = ObjectGraphBinaryCache::Write(document, &objects, remap, remapAsset);
    if (bytes.empty() || objects.size() != document.objects.size())
    {
        error = "Could not serialize all graph objects.";
        return false;
    }
    std::unordered_set<int64_t> ids;
    std::unordered_map<std::string, uint32_t> typeIndices;
    std::vector<Core::SerializedType> types;
    for (size_t i = 0; i < objects.size(); ++i)
    {
        const auto& record = document.objects[i];
        if (!record.localIdentifierInFile || record.typeName.empty() || !ids.insert(record.localIdentifierInFile).second)
        {
            error = "Object graph contains a missing type or a missing or repeated file-local identifier.";
            return false;
        }
        const auto [type, added] = typeIndices.try_emplace(record.typeName, static_cast<uint32_t>(types.size() + 1u));
        if (added)
            types.push_back({artifact.artifactType, record.typeName, 1u, "nullus.object-graph", {}});
        objects[i].typeIndex = type->second;
        auto& layout = types[type->second - 1u].fields;
        for (const auto& property : record.properties)
        {
            if (std::none_of(layout.begin(), layout.end(), [&](const auto& field)
                             { return field.name == property.name; }))
                layout.push_back({property.name, std::to_string(static_cast<uint32_t>(property.value.GetKind()))});
        }
    }
    artifact.payload = std::move(bytes);
    artifact.objectTypes = std::move(types);
    artifact.objects = std::move(objects);
    return true;
}

std::optional<ObjectGraphDocument> ReadObjectGraphArtifact(std::span<const uint8_t> bytes)
{
    if (bytes.empty())
        return std::nullopt;
    return ObjectGraphReader::Read(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}
} // namespace NLS::Engine
