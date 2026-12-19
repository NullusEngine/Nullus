#include "GpuAssetLoaders.h"

#include "AssetLoadService.h"
#include "AssetDecoder.h"
#include "Serialize/PathNamePersistentManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Core/ResourceManagement/ShaderManager.h"
#include "Core/ServiceLocator.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Resources/Loaders/ShaderLoader.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/Assets/TextureFileIcon.h"
#include "Rendering/Resources/Loaders/MaterialLoader.h"
#include "Rendering/Resources/Loaders/TextureLoader.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Rendering/Resources/Texture2D.h"
#include "Rendering/Resources/TextureCube.h"

#include <type_traits>
#include <unordered_set>

namespace NLS::Engine
{
namespace
{
template<class T>
void BindManager(Core::AResourceManager<T>& manager, std::weak_ptr<AssetLoadService> session,
    PublishedArtifactMissPolicy missPolicy)
{
    manager.SetPublishedArtifactLoader([session, missPolicy](const std::string& path) -> std::optional<std::shared_ptr<T>>
                                       {
        if constexpr (std::is_same_v<T, Render::Shader>)
        {
            // Renderer HLSL is installed with the engine, outside the project manifest.
            if (path.starts_with(':') && path.ends_with(".hlsl") &&
                Render::ShaderLoader::IsBuiltInHlslSourcePath(std::filesystem::path(path).lexically_normal().generic_string()))
                return std::nullopt;
        }
        const auto service = session.lock();
        AssetLoadError error;
        if (!service)
        {
            const auto* files = PathNamePersistentManager::Active();
            if (!files)
                return std::shared_ptr<T>{};
            const auto* entry = files->ResolveArtifactPath(path);
            if (!entry)
                entry = files->ResolvePrimary({{}, FileType::SerializedAssetType, path});
            if (!entry)
                return std::shared_ptr<T>{};
            return files->Load<T>(entry->Reference(), {}, error).Pin().Share();
        }
        auto handle = service->LoadPublishedPath<T>(path, error);
        if (!handle)
        {
            if (missPolicy == PublishedArtifactMissPolicy::RequirePublishedArtifact)
                return std::shared_ptr<T>{};
            return std::nullopt;
        }
        return handle->Pin().Share(); });
}
}

void BindPublishedGpuAssets(const std::shared_ptr<AssetLoadService>& service, Core::MeshManager& meshes,
    Core::MaterialManager& materials, Core::TextureManager& textures, Core::ShaderManager& shaders,
    PublishedArtifactMissPolicy missPolicy)
{
    BindManager(meshes, service, missPolicy);
    BindManager(materials, service, missPolicy);
    BindManager(textures, service, missPolicy);
    BindManager(shaders, service, missPolicy);
}

std::shared_ptr<Render::Texture2D> CreateTextureFromDecodedArtifact(
    const Render::TextureArtifactData& artifact, const std::filesystem::path& resolvedPath, AssetLoadError& error)
{
    const auto path = resolvedPath.generic_string();
    auto* manager = Core::ServiceLocator::Contains<Core::TextureManager>()
        ? &Core::ServiceLocator::Get<Core::TextureManager>() : nullptr;
    if (manager)
    {
        auto existing = manager->PinArtifactResource(path);
        if (existing)
        {
            error = {};
            return existing.Share();
        }
    }
    auto* texture = Render::TextureLoader::CreateFromArtifact(artifact,
        Render::ETextureFilteringMode::LINEAR, Render::ETextureFilteringMode::LINEAR, true);
    if (!texture)
    {
        error = {AssetLoadErrorCode::DecodeFailed, "Texture GPU resource could not be created."};
        return {};
    }
    error = {};
    texture->path = path;
    auto resource = std::shared_ptr<Render::Texture2D>(texture, [](Render::Texture2D* value)
    {
        auto* owned = value;
        Render::TextureLoader::Destroy(owned);
    });
    return manager ? manager->RegisterSharedArtifactIfAbsent(path, std::move(resource)) : resource;
}

namespace
{
std::shared_ptr<Render::Shader> DecodeShaderResource(const LoadedArtifact& artifact, AssetLoadError& decodeError)
{
    const auto shader = Render::DecodeShaderArtifact(artifact.container);
    if (!shader || !Render::HasUsableShaderArtifactStage(*shader))
    {
        decodeError = {AssetLoadErrorCode::DecodeFailed, "Shader artifact has no usable compiled stages."};
        return {};
    }
    return {Render::ShaderLoader::CreateFromArtifact(*shader, artifact.resolvedPath.generic_string()),
            [](Render::Shader* value)
            { Render::ShaderLoader::Destroy(value); }};
}
const ArtifactCodec kShaderCodec{{Core::ArtifactType::Shader}, {AssetDecoder::Declare<Render::Shader, DecodeShaderResource>(AssetDecoder::Lifetime::GenericAsset)}, {.extension = ".shader"}};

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

std::shared_ptr<Render::Texture2D> DecodeTexture2DResource(const LoadedArtifact& artifact, AssetLoadError& decodeError)
{
    const auto path = artifact.resolvedPath.generic_string();
    auto* manager = Core::ServiceLocator::Contains<Core::TextureManager>() ? &Core::ServiceLocator::Get<Core::TextureManager>() : nullptr;
    if (manager)
    {
        auto existing = manager->PinArtifactResource(path);
        if (existing)
        {
            decodeError = {};
            return existing.Share();
        }
    }
    const auto decoded = Render::DecodeTextureArtifact(artifact.container);
    if (!decoded.has_value())
    {
        decodeError = {
            AssetLoadErrorCode::DecodeFailed,
            "Texture artifact payload could not be decoded."};
        return std::shared_ptr<Render::Texture2D>{};
    }
    return CreateTextureFromDecodedArtifact(*decoded, artifact.resolvedPath, decodeError);
}


std::shared_ptr<Render::TextureCube> DecodeTextureCubeResource(const LoadedArtifact& artifact, AssetLoadError& decodeError)
{
    const auto decoded = Render::DecodeTextureArtifact(artifact.container);
    if (!decoded)
    {
        decodeError = {AssetLoadErrorCode::DecodeFailed, "Cubemap artifact payload could not be decoded."};
        return std::shared_ptr<Render::TextureCube>{};
    }
    std::string error;
    auto texture = Render::TextureLoader::CreateCubeFromArtifact(*decoded, &error);
    if (!texture)
        decodeError = {AssetLoadErrorCode::DecodeFailed, std::move(error)};
    else
        decodeError = {};
    return texture;
}
const ArtifactCodec kTextureCodec{{Core::ArtifactType::Texture}, {AssetDecoder::Declare<Render::Texture2D, DecodeTexture2DResource>(AssetDecoder::Lifetime::Texture), AssetDecoder::Declare<Render::TextureCube, DecodeTextureCubeResource>(AssetDecoder::Lifetime::Texture)}, {TransferTexture}};

std::shared_ptr<Render::Mesh> DecodeMeshResource(const LoadedArtifact& artifact, AssetLoadError& decodeError)
{
    const auto bundle = Render::DecodeMeshArtifactBundle(artifact.container);
    if (!bundle)
    {
        decodeError = {AssetLoadErrorCode::DecodeFailed, "Mesh artifact payload could not be decoded."};
        return std::shared_ptr<Render::Mesh>{};
    }
    decodeError = {};
    return std::shared_ptr<Render::Mesh>(Render::Mesh::CreateFromArtifact(*bundle));
}
const ArtifactCodec kMeshCodec{{Core::ArtifactType::Mesh}, {AssetDecoder::Declare<Render::Mesh, DecodeMeshResource>(AssetDecoder::Lifetime::Mesh)}};

template<typename Load>
std::shared_ptr<Render::Material> DecodeMaterialResource(const LoadedArtifact& artifact, AssetLoadError& decodeError, const Load& load)
{
    Render::MaterialLoader::LoadOptions options;
    options.loadMissingTextures = false;
    options.loadMissingShaders = false;
    options.targetPlatform = artifact.container.metadata.targetPlatform;
    Render::MaterialAsset definition;
    std::string error;
    if (!Render::DecodeMaterialArtifact(artifact.container.payload, artifact.entry.assetId, definition, error))
    {
        decodeError = {AssetLoadErrorCode::DecodeFailed, std::move(error)};
        return std::shared_ptr<Render::Material>{};
    }
    std::vector<std::shared_ptr<void>> owners;
    std::vector<const RuntimeAssetManifestEntry*> shaderEntries;
    const auto resolveEntry = [&](const RuntimeAssetRef& reference)
    {
        return artifact.snapshot->Resolve(reference);
    };
    const auto identity = [](const RuntimeAssetManifestEntry& entry)
    {
        if (!entry.filePath.empty())
            return entry.filePath + "#" + std::to_string(entry.localIdentifierInFile);
        return entry.assetId.ToString() + "#" + entry.subAssetKey;
    };
    std::vector<const RuntimeAssetManifestEntry*> pending{&artifact.entry};
    std::unordered_set<std::string> visited;
    while (!pending.empty())
    {
        const auto* current = pending.back();
        pending.pop_back();
        for (const auto& reference : current->dependencies)
        {
            const auto* entry = resolveEntry(reference);
            if (!entry || !visited.insert(identity(*entry)).second)
                continue;
            if (entry->artifactType == Core::ArtifactType::Material)
            {
                pending.push_back(entry);
                continue;
            }
            if (entry->artifactType == Core::ArtifactType::Shader)
            {
                auto shader = load.template operator()<Render::Shader>(entry);
                if (!shader)
                    return std::shared_ptr<Render::Material>{};
                options.resolvedShaderPasses.push_back(shader.Get());
                shaderEntries.push_back(entry);
                owners.push_back(shader.Pin().Share());
            }
        }
    }
    std::unordered_map<std::string, std::shared_ptr<const Render::MaterialAsset>> parentDefinitions;
    const auto provider = [&](const Render::MaterialAssetReference& reference)
        -> std::shared_ptr<const Render::MaterialAsset>
    {
        const RuntimeAssetManifestEntry* entry = nullptr;
        if (const auto guid = Guid::TryParse(reference.guid))
            entry = resolveEntry({Core::AssetId(*guid), reference.subAssetKey});
        if (!entry && !reference.path.empty())
        {
            const auto& entries = artifact.snapshot->GetManifest().entries;
            const auto found = std::find_if(entries.begin(), entries.end(), [&](const auto& candidate)
                                            { return candidate.artifactType == Core::ArtifactType::Material && (candidate.sourcePath == reference.path || candidate.filePath == reference.path) && (reference.subAssetKey.empty() ? candidate.primary : candidate.subAssetKey == reference.subAssetKey); });
            if (found != entries.end())
                entry = &*found;
        }
        if (!entry || entry->artifactType != Core::ArtifactType::Material)
            return {};
        const auto key = identity(*entry);
        if (const auto cached = parentDefinitions.find(key); cached != parentDefinitions.end())
            return cached->second;
        auto parent = load.template operator()<Render::Material>(entry);
        if (!parent || !parent->GetAssetData())
            return {};
        const auto data = parent->GetAssetData();
        owners.push_back(parent.Pin().Share());
        parentDefinitions.emplace(key, data);
        return data;
    };
    auto resolved = Render::MaterialAssetResolver::Resolve(definition, provider, error);
    if (resolved)
    {
        const auto shaderGuid = Guid::TryParse(resolved->shader.guid);
        Render::Shader* primaryShader = nullptr;
        for (size_t index = 0; index < shaderEntries.size(); ++index)
        {
            const auto* entry = shaderEntries[index];
            const bool matches = shaderGuid ? entry->assetId == Core::AssetId(*shaderGuid) : !resolved->shader.path.empty() && (entry->sourcePath == resolved->shader.path || entry->filePath == resolved->shader.path);
            if (!matches)
                continue;
            auto* candidate = options.resolvedShaderPasses[index];
            if (!primaryShader || candidate->GetShaderLabLightMode() == "Forward")
                primaryShader = candidate;
        }
        const auto schema = primaryShader ? primaryShader->GetMaterialParameterSchema() : nullptr;
        if (schema && !schema->parameters.empty())
            resolved = Render::MaterialAssetResolver::Resolve(definition, provider, error, schema.get());
    }
    if (!resolved)
    {
        if (decodeError.message.empty())
            decodeError = {AssetLoadErrorCode::MissingDependency, std::move(error)};
        return std::shared_ptr<Render::Material>{};
    }
    const auto normalizeSourcePath = [](const std::string& path)
    {
        auto normalized = std::filesystem::path(path).lexically_normal().generic_string();
        if (normalized.starts_with("Assets/"))
            normalized.erase(0u, 7u);
        return normalized;
    };
    const auto resolveTexture = [&](const Core::AssetReference& reference)
        -> const RuntimeAssetManifestEntry*
    {
        if (!reference.guid.empty())
        {
            const auto guid = Guid::TryParse(reference.guid);
            return guid && guid->IsValid() ? resolveEntry({Core::AssetId(*guid), reference.subAssetKey}) : nullptr;
        }
        if (reference.path.empty())
            return nullptr;
        if (artifact.snapshot->PlayerFiles())
            return artifact.snapshot->ResolveSourcePath(reference.path, Core::ArtifactType::Texture);
        const auto path = normalizeSourcePath(reference.path);
        const RuntimeAssetManifestEntry* match = nullptr;
        for (const auto& entry : artifact.snapshot->GetManifest().entries)
        {
            if (entry.artifactType != Core::ArtifactType::Texture || (!reference.subAssetKey.empty() && entry.subAssetKey != reference.subAssetKey) || (normalizeSourcePath(entry.sourcePath) != path && normalizeSourcePath(entry.artifactPath) != path))
                continue;
            if (match && match->assetId != entry.assetId)
                return nullptr;
            if (!match || entry.primary)
                match = &entry;
        }
        if (match && reference.subAssetKey.empty() && normalizeSourcePath(match->artifactPath) != path)
            return resolveEntry({match->assetId, {}});
        return match;
    };
    for (const auto& [name, parameter] : resolved->parameters)
    {
        if (parameter.type != Render::UniformType::UNIFORM_SAMPLER_2D && parameter.type != Render::UniformType::UNIFORM_SAMPLER_CUBE)
            continue;
        const auto value = parameter.GetValue();
        const auto* path = std::get_if<std::string>(&value);
        if (!path || path->empty() || *path == "white" || *path == "black" || *path == "bump")
            continue;
        const auto reference = parameter.textureReference.Empty() ? Core::AssetReference::Parse(*path) : parameter.textureReference;
        const auto* entry = resolveTexture(reference);
        if (!entry || entry->artifactType != Core::ArtifactType::Texture || !visited.contains(identity(*entry)))
        {
            decodeError = {AssetLoadErrorCode::MissingDependency,
                           "Material texture dependency is absent from the manifest: " + name};
            return std::shared_ptr<Render::Material>{};
        }
        if (parameter.type == Render::UniformType::UNIFORM_SAMPLER_CUBE)
        {
            auto texture = load.template operator()<Render::TextureCube>(entry);
            if (!texture)
                return std::shared_ptr<Render::Material>{};
            options.resolvedCubeTextures.emplace(*path, texture.Pin().Share());
        }
        else
        {
            auto texture = load.template operator()<Render::Texture2D>(entry);
            if (!texture)
                return std::shared_ptr<Render::Material>{};
            options.resolvedTextures.emplace(*path, texture.Get());
            owners.push_back(texture.Pin().Share());
        }
    }
    auto* material = Render::MaterialLoader::CreateFromAsset(
        artifact.entry.artifactPath, definition, *resolved, options, &artifact.container.metadata);
    if (material == nullptr)
    {
        decodeError = {
            AssetLoadErrorCode::DecodeFailed,
            "Material artifact payload could not be constructed."};
        return std::shared_ptr<Render::Material>{};
    }
    decodeError = {};
    return std::shared_ptr<Render::Material>(
        material,
        [owners = std::move(owners)](Render::Material* value)
        {
            auto* resource = value;
            Render::MaterialLoader::Destroy(resource);
        });
}

std::shared_ptr<Render::Material> DecodeMaterial(const LoadedArtifact& artifact, AssetLoadError& error,
                                                 AssetLoadService* service, const PathNamePersistentManager* player)
{
    return DecodeMaterialResource(artifact, error, [&]<typename T>(const RuntimeAssetManifestEntry* entry)
                                  {
        if (player)
            return player->Load<T>(entry->Reference(), {}, error);
        return AssetDecoder::LoadDependency<T>(*service, artifact, entry, error); });
}
const ArtifactCodec kMaterialCodec{{Core::ArtifactType::Material}, {AssetDecoder::Declare<Render::Material, DecodeMaterial>(AssetDecoder::Lifetime::Material)}};
} // namespace
} // namespace NLS::Engine
