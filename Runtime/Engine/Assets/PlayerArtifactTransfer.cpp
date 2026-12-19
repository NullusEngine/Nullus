#include "Assets/AssetDecoder.h"

#include "Assets/SerializedFile.h"
#include "Engine/Serialize/ObjectGraphArtifact.h"
#include "ECS/Serialization/WorldArchive.h"
#include "Serialize/BinaryTransfer.h"

#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace NLS::Engine
{
namespace
{
using Core::ArtifactType;

constinit std::array<const ArtifactCodec*, static_cast<size_t>(ArtifactType::Count)> codecs{};

const ArtifactCodec* Lookup(ArtifactType type)
{
    if (type <= ArtifactType::Unknown || type >= ArtifactType::Count)
        return nullptr;
    return codecs[static_cast<size_t>(type)];
}

const ArtifactCodec kModelCodec{{ArtifactType::Model}, {}, {.includeSiblings = true}};

void TransferGraph(Core::SerializedFile& file, const PlayerTransferContext& context)
{
    auto graph = Engine::ReadObjectGraphArtifact(file.payload);
    if (!graph)
        throw std::invalid_argument("Invalid scene or prefab graph.");
    Engine::ObjectGraphReferenceRemap ids;
    int64_t next = 2;
    const auto root = std::find_if(graph->objects.begin(), graph->objects.end(), [&](const auto& object)
                                   { return object.id == graph->root; });
    if (root != graph->objects.end())
        ids.localIdentifiers.emplace(root->localIdentifierInFile, 1);
    else
        next = 1;
    for (const auto& record : graph->objects)
    {
        if (!ids.localIdentifiers.contains(record.localIdentifierInFile))
            ids.localIdentifiers.emplace(record.localIdentifierInFile, next++);
    }
    for (const auto& instance : graph->prefabInstances)
        for (const auto& record : instance.addedObjects)
            if (!ids.localIdentifiers.contains(record.localIdentifierInFile))
                ids.localIdentifiers.emplace(record.localIdentifierInFile, next++);
    Engine::ObjectGraphReferenceRemapper::Apply(*graph, ids);
    Core::ArtifactPayload artifact;
    artifact.artifactType = file.metadata.artifactType;
    std::string error;
    if (!Engine::WriteObjectGraphArtifact(*graph, artifact, error, context.object, context.reference))
        throw std::invalid_argument(error);
    file.payload.assign(artifact.payload.begin(), artifact.payload.end());
    file.metadata.objects = std::move(artifact.objects);
    file.metadata.types.resize(1u);
    file.metadata.types.insert(file.metadata.types.end(), artifact.objectTypes.begin(), artifact.objectTypes.end());
}

const ArtifactCodec kSceneCodec{{ArtifactType::Scene}, {}, {TransferGraph, true}};
const ArtifactCodec kPrefabCodec{{ArtifactType::Prefab}, {}, {.rewrite = TransferGraph, .includeSiblings = true, .prefab = true}};

void TransferEcs(Core::SerializedFile& file, const PlayerTransferContext& context)
{
    auto document = ECS::WorldArchive::Parse({reinterpret_cast<const char*>(file.payload.data()), file.payload.size()});
    std::map<std::pair<std::string, std::string>, std::string> identities;
    std::unordered_map<std::string, std::string> unique;
    for (auto& resource : document.resources)
    {
        const auto source = std::make_pair(resource.guid, resource.subAssetKey);
        const auto guid = Guid::TryParse(resource.guid);
        if (!guid || !guid->IsValid())
            throw std::invalid_argument("Invalid ECS resource " + resource.guid);
        resource.guid = context.resource(Core::AssetId(*guid), resource.subAssetKey, resource.hashOrVersion);
        identities.emplace(source, resource.guid);
        auto [item, added] = unique.emplace(source.first, resource.guid);
        if (!added && item->second != resource.guid)
            item->second.clear();
    }
    const auto rewrite = [&](const auto& self, ECS::ComponentJson& value) -> void
    {
        if (value.is_object())
        {
            const auto guid = value.find("guid");
            if (guid != value.end() && guid->is_string())
            {
                const auto source = guid->get<std::string>();
                const auto key = value.value("sub_asset_key", std::string{});
                const auto exact = identities.find({source, key});
                const auto only = unique.find(source);
                if (exact != identities.end())
                    *guid = exact->second;
                else if (only != unique.end())
                {
                    if (!key.empty() || only->second.empty())
                        throw std::invalid_argument("Missing or ambiguous ECS sub-asset " + source + "#" + key);
                    *guid = only->second;
                }
            }
        }
        if (value.is_structured())
            for (auto& child : value)
                self(self, child);
    };
    for (auto& entity : document.entities)
        for (auto& component : entity.components)
            rewrite(rewrite, component.value);
    const auto serialized = ECS::WorldArchive::Encode(document);
    file.payload.assign(serialized.begin(), serialized.end());
    file.metadata.objects.clear();
}

const ArtifactCodec kEcsSceneCodec{{ArtifactType::ECSScene}, {}, {TransferEcs, true}};
const ArtifactCodec kEcsPrefabCodec{{ArtifactType::ECSPrefab}, {}, {TransferEcs}};
} // namespace

void PlayerArtifactTransfer::TransferFields(Core::SerializedFile& file, const PlayerTransferContext& context)
{
    if (Core::IsBinaryTransfer(file.payload))
        file.payload = Core::TransferBinaryForPlayer(file.payload, file.metadata.sourceAssetId, context.fileName, context.reference);
    file.metadata.objects.clear();
}

ArtifactCodec::ArtifactCodec(std::initializer_list<Core::ArtifactType> types,
                             std::initializer_list<AssetDecoder> views, PlayerArtifactTransfer transfer)
    : m_views(views)
    , m_transfer(transfer)
{
    if (types.size() == 0u || !transfer.rewrite)
        throw std::logic_error("Incomplete artifact codec declaration.");
    for (auto current = m_views.begin(); current != m_views.end(); ++current)
    {
        if (!current->decode || std::any_of(m_views.begin(), current, [&](const auto& other)
                                            { return other.cppType == current->cppType; }))
            throw std::logic_error("Invalid or duplicate runtime view in an artifact codec.");
    }
    for (const auto type : types)
    {
        if (type <= Core::ArtifactType::Unknown || type >= Core::ArtifactType::Count || Lookup(type))
            throw std::logic_error("Invalid or duplicate artifact codec declaration.");
        codecs[static_cast<size_t>(type)] = this;
    }
}

const AssetDecoder* ArtifactCodec::Find(Core::ArtifactType type, std::type_index resource)
{
    const auto* codec = Lookup(type);
    if (!codec)
        return nullptr;
    for (const auto& view : codec->m_views)
        if (view.cppType == resource)
            return &view;
    return nullptr;
}

const PlayerArtifactTransfer& GetPlayerArtifactTransfer(Core::ArtifactType type)
{
    if (type <= Core::ArtifactType::Unknown || type >= Core::ArtifactType::Count)
        throw std::invalid_argument("Unknown artifact type during player transfer.");
    static const PlayerArtifactTransfer fields{};
    const auto* codec = Lookup(type);
    return codec ? codec->m_transfer : fields;
}
} // namespace NLS::Engine
