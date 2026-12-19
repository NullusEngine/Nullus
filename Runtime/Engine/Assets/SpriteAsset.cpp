#include "Serialize/ObjectReferenceResolver.h"
#include "Assets/SpriteAsset.h"
#include "Assets/AssetDecoder.h"

namespace NLS::Engine
{
namespace
{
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

const ArtifactCodec kSpriteCodec{{Core::ArtifactType::Sprite}, {AssetDecoder::Declare<SpriteAsset, ReloadAsset<SpriteAsset>>()}, {TransferSprite}};
} // namespace

bool SpriteAsset::Reload(const LoadedArtifact& artifact, std::string hash, std::string& error)
{
    if (artifact.entry.artifactType != Core::ArtifactType::Sprite)
    { error = "Runtime artifact is not a Sprite"; return false; }
    auto sprite = Core::DeserializeSpriteArtifact(artifact.container.payload, error);
    if (!sprite) return false;
    const auto* packaged = artifact.snapshot ? artifact.snapshot->PlayerFiles() : nullptr;
    const auto* texture = packaged ? packaged->ResolvePrimary({{}, FileType::SerializedAssetType, sprite->textureFile}) : nullptr;
    const bool valid = packaged ? texture && texture->artifactType == Core::ArtifactType::Texture && texture->subAssetKey == sprite->textureSubAssetKey && std::find(artifact.entry.dependencies.begin(), artifact.entry.dependencies.end(), texture->Reference()) != artifact.entry.dependencies.end() :
                                  artifact.container.metadata.sourceAssetId == sprite->textureAssetId && sprite->textureFile.empty();
    if (artifact.entry.subAssetKey != sprite->SubAssetKey() || !valid)
    {
        error = "Sprite payload identity does not match its artifact metadata";
        return false;
    }
    m_data = std::make_shared<const Core::SpriteArtifact>(std::move(*sprite));
    m_hash = std::move(hash);
    error.clear();
    return true;
}

std::shared_ptr<SpriteAsset> LoadSpriteAsset(const ObjectIdentifier& identifier, std::string& error)
{
    auto handle = LoadReferencedAsset<SpriteAsset>(identifier, error);
    if (!handle) return {};
    auto* sprite = handle.Get();
    // Component capture batches share one lease for this asset revision.
    return {std::make_shared<Core::ResourceHandle<SpriteAsset>>(std::move(handle)), sprite};
}
}
