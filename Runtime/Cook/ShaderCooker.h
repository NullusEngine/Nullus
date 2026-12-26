#pragma once

#include "CookDef.h"
#include "CookTypes.h"

#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactWriter.h"
#include "Rendering/ShaderCompiler/ShaderCompilationTypes.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Cook
{
/// @brief Shader bytecode format and its identity in the artifact cache.
struct ShaderCookTarget
{
    Render::ShaderTargetPlatform format;
    std::string dependencyKey;
};

/// @brief Resolve the shader format consumed by a build profile or the host editor.
/// @param target Shader target from the cook options.
/// @return Bytecode format and the matching dependency key.
NLS_COOK_API ShaderCookTarget ResolveShaderCookTarget(std::string_view target);

struct ShaderCookOutput
{
    std::vector<NLS::Core::ArtifactPayload> payloads;
    std::vector<NLS::Core::AssetDependencyRecord> dependencies;
    std::vector<CookDiagnostic> diagnostics;
    std::string primarySubAssetKey;
};

// Cooks a ShaderLab asset into one or more native shader artifacts. Every
// LightMode pass becomes a sub-asset; the Forward pass (or the first pass when
// no Forward pass exists) is the primary artifact.
NLS_COOK_API bool CookShaderAsset(
    const CookOptions& options,
    const std::filesystem::path& source,
    const NLS::Core::AssetMeta& meta,
    ShaderCookOutput& output,
    std::string& error);
bool CookShaderGraphAsset(
    const CookOptions& options,
    const std::filesystem::path& source,
    ShaderCookOutput& output,
    std::string& error);
} // namespace NLS::Cook
