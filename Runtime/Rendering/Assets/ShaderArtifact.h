#pragma once

#include "Rendering/RenderDef.h"
#include "Rendering/Resources/ShaderReflection.h"
#include "Rendering/Resources/MaterialParameterSchema.h"
#include "Rendering/ShaderCompiler/ShaderCompilationTypes.h"
#include "Rendering/ShaderLab/ShaderLabTypes.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Core { struct SerializedFile; }

namespace NLS::Render
{
struct ShaderArtifactStage
{
    ShaderCompilationStage stage = ShaderCompilationStage::Vertex;
    ShaderTargetPlatform targetPlatform = ShaderTargetPlatform::Unknown;
    std::string entryPoint;
    std::string targetProfile;
    ShaderCompilationOutput output;
    uint64_t keywordHash = 0u;
};

struct ShaderArtifact
{
    std::string sourcePath;
    std::string subAssetKey;
    std::string targetPlatform = "editor";
    ShaderReflection reflection;
    std::string shaderLabLightMode;
    std::optional<ShaderLabPassState> shaderLabPassState;
    std::vector<ShaderArtifactStage> stages;
    std::vector<ShaderVariantReflection> variantReflections;
    MaterialParameterSchema parameterSchema;
    std::string dependencySnapshotId;
    MaterialShaderInterface materialInterface;
};

NLS_RENDER_API std::vector<uint8_t> SerializeShaderArtifactPayload(const ShaderArtifact& artifact);
NLS_RENDER_API std::vector<uint8_t> SerializeShaderArtifact(const ShaderArtifact& artifact);
NLS_RENDER_API std::optional<ShaderArtifact> DeserializeShaderArtifact(std::string_view text);
NLS_RENDER_API std::optional<ShaderArtifact> DeserializeShaderArtifact(const std::vector<uint8_t>& bytes);
NLS_RENDER_API std::optional<ShaderArtifact> DecodeShaderArtifact(const Core::SerializedFile& artifact);
NLS_RENDER_API std::optional<ShaderArtifact> LoadShaderArtifact(
    const std::filesystem::path& path,
    bool requireRuntimeAuthorization = true);
NLS_RENDER_API void AppendGlslShaderArtifactStages(ShaderArtifact& artifact);
NLS_RENDER_API bool HasUsableShaderArtifactStage(const ShaderArtifact& artifact);
NLS_RENDER_API bool HasUsableShaderArtifactStage(
    const ShaderArtifact& artifact,
    ShaderTargetPlatform targetPlatform);
}
