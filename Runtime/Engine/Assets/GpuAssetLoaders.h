#pragma once

#include "EngineDef.h"
#include <filesystem>
#include <memory>

namespace NLS::Render { class Texture2D; struct TextureArtifactData; }

namespace NLS::Engine
{
class AssetLoadService;
struct AssetLoadError;
}

namespace NLS::Core
{
class MeshManager;
class MaterialManager;
class TextureManager;
class ShaderManager;
}

namespace NLS::Engine
{
enum class PublishedArtifactMissPolicy
{
    AllowSourceFallback,
    RequirePublishedArtifact
};

NLS_ENGINE_API void BindPublishedGpuAssets(const std::shared_ptr<AssetLoadService>& service,
    Core::MeshManager& meshes, Core::MaterialManager& materials, Core::TextureManager& textures, Core::ShaderManager& shaders,
    PublishedArtifactMissPolicy missPolicy);

// Registers the GPU-backed Artifact routes that already have native payload
// decoders. The service remains the owner of identity, cache and lifetime
// acquisition while the existing rendering loaders own GPU construction.
NLS_ENGINE_API bool RegisterBuiltinGpuAssetLoaders(
    AssetLoadService& service,
    AssetLoadError* error = nullptr);
NLS_ENGINE_API std::shared_ptr<Render::Texture2D> CreateTextureFromDecodedArtifact(
    const Render::TextureArtifactData& artifact, const std::filesystem::path& path, AssetLoadError& error);
}
