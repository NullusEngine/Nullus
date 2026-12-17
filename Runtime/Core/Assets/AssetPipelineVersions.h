#pragma once

#include "Assets/AssetMeta.h"

#include <cstdint>
#include <string>

namespace NLS::Core
{
// Shared build identity for every compiler that emits texture artifacts.  This
// lives in Runtime/Core so Cook and Editor cannot silently drift apart.
inline constexpr uint32_t kExternalTextureBuildPipelineVersion = 5u;
inline constexpr const char* kExternalTextureBuildPipelineDependencyName =
    "external-texture-build-pipeline";

/// @brief Resolves the artifact table target for editor and model dependencies.
/// @param type Type of the dependency to load or compile.
/// @param requestedPlatform Target of the consuming asset.
/// @return Native editor texture target on Windows, otherwise the requested target.
inline std::string ResolveArtifactTargetPlatform(
    [[maybe_unused]] AssetType type, const std::string& requestedPlatform = "editor")
{
#if defined(_WIN32)
    if (type == AssetType::Texture && requestedPlatform == "editor")
        return "win64-dx12";
#endif
    return requestedPlatform;
}
}
