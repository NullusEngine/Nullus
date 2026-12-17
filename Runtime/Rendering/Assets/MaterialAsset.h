#pragma once

#include "Assets/Asset.h"
#include "Assets/AssetReference.h"

#include <functional>
#include <filesystem>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <span>
#include "Reflection/Macros.h"
#include "Assets/MaterialAsset.generated.h"
#include "Rendering/Resources/MaterialParameterSchema.h"
#include "Rendering/RHI/RHITypes.h"

namespace NLS::Core
{
class AssetId;
struct AssetTypeId;
struct ArtifactPayload;
}

namespace NLS::Render
{
using MaterialAssetReference = Core::AssetReference;

STRUCT(NLS_RENDER_API MaterialParameterOverride)
{
    GENERATED_BODY()

    MaterialParameterOverride() = default;
    MaterialParameterOverride(MaterialParameterId id, std::string name, UniformType type, MaterialParameterValue value);

    MaterialParameterValue GetValue() const;
    void SetValue(MaterialParameterValue value);

    MaterialParameterId id = 0;
    PROPERTY() std::string name;
    UniformType type = UniformType::UNIFORM_FLOAT;
    // Built-in texture defaults stay in the value; asset textures use this reference.
    PROPERTY() Core::AssetReference textureReference;

private:
    MaterialParameterValue m_value;
};

STRUCT(NLS_RENDER_API MaterialAsset) : Core::BuiltinAsset<Core::AssetType::Material, 3u>
{
    GENERATED_BODY()

    PROPERTY() uint32_t version = DefinitionSchemaVersion;
    MaterialAssetReference identity;
    PROPERTY() Core::AssetReference shader;
    PROPERTY() Core::AssetReference parent;
    PROPERTY() std::vector<MaterialParameterOverride> parameters;
    std::map<std::string, bool> staticParameters;
    std::map<std::string, std::string> renderStateOverrides;
    std::map<std::string, SamplerDesc> samplerOverrides;
    void Transfer(Core::ObjectArchive& archive) override;
    // Copies authored fields, including the asset GUID, while preserving the Object instance.
    void CopyAuthoringStateFrom(const MaterialAsset& source);
    bool Validate(std::string& error) const;
};

struct ResolvedMaterialAsset
{
    MaterialAssetReference shader;
    std::vector<MaterialAssetReference> ancestry;
    std::map<std::string, MaterialParameterOverride> parameters;
    std::map<std::string, bool> staticParameters;
    std::map<std::string, std::string> renderStateOverrides;
    std::map<std::string, SamplerDesc> samplerOverrides;
    std::vector<MaterialParameterOverride> orphanParameters;
};

class NLS_RENDER_API MaterialAssetResolver
{
public:
    using Provider = std::function<std::shared_ptr<const MaterialAsset>(const MaterialAssetReference&)>;
    static std::optional<ResolvedMaterialAsset> Resolve(const MaterialAsset& asset,
        const Provider& provider, std::string& error, const MaterialParameterSchema* schema = nullptr);
};

// Authoring data is persisted independently of runtime material instances.
NLS_RENDER_API bool IsMaterialShaderSourcePath(std::string_view path);
NLS_RENDER_API std::string SerializeMaterialAsset(const MaterialAsset& asset);
NLS_RENDER_API std::shared_ptr<MaterialAsset> DeserializeMaterialAsset(std::string_view payload, std::string& error);
NLS_RENDER_API std::shared_ptr<MaterialAsset> LoadMaterialAsset(const std::filesystem::path& path, std::string& error);
NLS_RENDER_API bool SaveMaterialAsset(const MaterialAsset& asset, const std::filesystem::path& path, std::string& error);
NLS_RENDER_API bool EncodeMaterialDefinitionArtifact(
    const MaterialAsset& asset,
    const Core::AssetId& assetId,
    const Core::AssetTypeId& assetTypeId,
    std::string_view schemaId,
    uint32_t schemaVersion,
    Core::ArtifactPayload& artifact,
    std::string& error);
NLS_RENDER_API bool DecodeMaterialArtifact(
    std::span<const uint8_t> payload, const Core::AssetId& assetId,
    MaterialAsset& asset, std::string& error);
}
