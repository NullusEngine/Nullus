#include "PlayerArtifactTransfer.h"

#include "Assets/AudioWaveform.h"
#include "Assets/SerializedFile.h"
#include "Assets/SpriteArtifact.h"
#include "Rendering/Assets/TextureFileIcon.h"
#include "Engine/Serialize/ObjectGraphArtifact.h"
#include "ECS/Serialization/WorldArchive.h"
#include "Serialize/BinaryTransfer.h"
#include "UI/Documents/VisualTreeAssetCodec.h"
#include "VFX/CompiledSystem.h"

#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace NLS::Build
{
namespace
{
using Core::ArtifactType;

void TransferFields(Core::SerializedFile& file, const PlayerTransferContext& context)
{
    if (Core::IsBinaryTransfer(file.payload))
        file.payload = Core::TransferBinaryForPlayer(file.payload, file.metadata.sourceAssetId, context.fileName, context.reference);
    file.metadata.objects.clear();
}

template<ArtifactType>
constexpr PlayerArtifactTransfer policy{TransferFields};

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::Shader>{.rewrite = TransferFields, .extension = ".shader"};

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::Model>{.rewrite = TransferFields, .includeSiblings = true};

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

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::Scene>{.rewrite = TransferGraph, .level = true};

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::Prefab>{.rewrite = TransferGraph, .includeSiblings = true, .prefab = true};

void TransferVisualTree(Core::SerializedFile& file, const PlayerTransferContext& context)
{
    auto asset = UI::VisualTreeAssetCodec::Decode({reinterpret_cast<const char*>(file.payload.data()), file.payload.size()});
    if (!asset)
        throw std::invalid_argument("Invalid cooked visual tree.");
    auto styles = asset->GetStyleSheets();
    for (auto& style : styles)
        style = context.reference(Core::AssetReference::Parse(style)).path;
    asset->SetStyleSheets(std::move(styles));
    asset->SetDependencies({});
    asset->SetTemplates({});
    const auto transfer = [&](auto& resource)
    {
        if (resource.IsNull())
            return;
        const auto target = context.reference({resource.GetAssetIdString(), resource.GetSubAssetKey(), resource.GetResourcePath()});
        resource.SetAssetId({});
        resource.SetResourcePath(target.path);
        resource.SetSubAssetKey(target.subAssetKey);
    };
    std::vector<UI::VisualElementAsset*> pending;
    if (asset->GetRoot())
        pending.push_back(asset->GetRoot());
    while (!pending.empty())
    {
        auto* node = pending.back();
        pending.pop_back();
        transfer(node->texture);
        transfer(node->font);
        for (const auto& child : node->children)
            pending.push_back(child.get());
    }
    const auto encoded = UI::VisualTreeAssetCodec::Encode(*asset);
    file.payload.assign(encoded.begin(), encoded.end());
    file.metadata.objects.clear();
}

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::VisualTreeAsset>{TransferVisualTree};

void TransferVfx(Core::SerializedFile& file, const PlayerTransferContext& context)
{
    VFX::CompiledSystem system;
    std::string error;
    if (!VFX::DeserializeCompiledSystem({reinterpret_cast<const char*>(file.payload.data()), file.payload.size()}, system, error))
        throw std::invalid_argument(error);
    if (system.packaged)
        throw std::invalid_argument("Expected a development VFX program.");
    for (auto& emitter : system.asset.emitters)
    {
        VFX::VisitRendererReferences(emitter, [&](VFX::AssetReference& reference, bool active)
                                     {
            if (!active)
                reference = {};
            if (reference.Empty())
                return;
            const auto target = context.reference({reference.guid, {}, {}, reference.localId});
            reference = {{}, target.localId, target.path}; });
    }
    system.packaged = true;
    const auto bytes = VFX::SerializeCompiledSystem(system, false);
    file.payload.assign(bytes.begin(), bytes.end());
    file.metadata.objects.clear();
}

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::VfxSystem>{TransferVfx};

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

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::ECSScene>{.rewrite = TransferEcs, .level = true};

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::ECSPrefab>{TransferEcs};

void TransferTexture(Core::SerializedFile& file, const PlayerTransferContext&)
{
    auto& metadata = file.metadata;
    if (metadata.FindObject(Render::TextureFileIcon::ObjectId))
    {
        const auto size = Render::TexturePayloadSize(metadata, file.payload.size());
        if (!size)
            throw std::invalid_argument("Invalid texture icon range.");
        file.payload.resize(static_cast<size_t>(size));
        metadata.types.resize(1u);
    }
    metadata.objects.clear();
}

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::Texture>{TransferTexture};

void TransferAudio(Core::SerializedFile& file, const PlayerTransferContext&)
{
    if (file.metadata.objects.size() > 1u)
    {
        const auto stream = Core::EncodedAudioBytes(file);
        if (stream.empty())
            throw std::invalid_argument("Invalid audio object table.");
        file.payload.resize(stream.size());
        file.metadata.types.resize(1u);
    }
    file.metadata.objects.clear();
}

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::Audio>{TransferAudio};

void TransferSprite(Core::SerializedFile& file, const PlayerTransferContext& context)
{
    std::string error;
    auto sprite = Core::DeserializeSpriteArtifact(file.payload, error);
    if (!sprite)
        throw std::invalid_argument(error);
    const auto texture = context.reference({sprite->textureAssetId.ToString(), sprite->textureSubAssetKey, {}});
    sprite->textureAssetId = {};
    sprite->textureFile = texture.path;
    file.payload = Core::SerializeSpriteArtifact(*sprite);
    if (file.payload.empty())
        throw std::invalid_argument("Invalid packaged sprite.");
    file.metadata.objects.clear();
}

template<>
constexpr PlayerArtifactTransfer policy<ArtifactType::Sprite>{TransferSprite};

template<size_t... Indices>
constexpr auto MakeTransfers(std::index_sequence<Indices...>)
{
    return std::array{policy<static_cast<ArtifactType>(Indices)>...};
}
} // namespace

const PlayerArtifactTransfer& GetPlayerArtifactTransfer(Core::ArtifactType type)
{
    static constexpr auto transfers = MakeTransfers(std::make_index_sequence<static_cast<size_t>(ArtifactType::Count)>{});
    if (type == ArtifactType::Unknown || static_cast<size_t>(type) >= transfers.size())
        throw std::invalid_argument("Unknown artifact type during player transfer.");
    return transfers[static_cast<size_t>(type)];
}
} // namespace NLS::Build
