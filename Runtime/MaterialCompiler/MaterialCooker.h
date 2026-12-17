#pragma once
#include "MaterialShaderCompiler.h"
#include "Rendering/Assets/MaterialAsset.h"
#include "Assets/ArtifactWriter.h"

namespace NLS::MaterialCompiler
{
struct MaterialCookEntry
{
    Core::AssetId id;
    std::string path;
    Render::ResolvedMaterialAsset resolved;
};
struct MaterialCookTexture
{
    Core::AssetId id;
    std::string subAssetKey;
    std::vector<uint8_t> nativeArtifact;
};
struct MaterialCookOptions
{
    MaterialShaderCompileOptions compiler;
    std::filesystem::path outputRoot;
    Core::AssetId shaderId;
    std::string targetPlatform="editor";
    std::vector<Render::ShaderLabKeywordSet> variantCollection;
    std::map<std::string,MaterialCookTexture> frozenTextures;
    std::function<std::optional<MaterialCookTexture>(std::string_view)> textureProvider;
};
struct MaterialCookResult
{
    std::vector<Core::ArtifactManifest> manifests;
    std::filesystem::path databasePath;
    std::string snapshotId;
    std::string error;
    bool Succeeded() const{return error.empty() && !databasePath.empty();}
};
// Cooks the actual resolved static assignments, plus an explicit collection.
// Authoring graphs/functions, sparse parents and source archives stay in the
// build cache. ArtifactDB is the final publication commit point.
MaterialCookResult CookMaterialFamily(const Render::ShaderLabAssetDesc& shader,
    const Render::MaterialParameterSchema& schema,const std::vector<MaterialCookEntry>& materials,
    const MaterialCookOptions& options);
}
