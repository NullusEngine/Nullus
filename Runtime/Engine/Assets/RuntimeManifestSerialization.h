#pragma once

#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "EngineDef.h"

#include <optional>
#include <string>

namespace NLS::Engine
{
/// @brief Encodes a development or packaged runtime manifest.
/// @param manifest Versioned reference and file metadata.
/// @return JSON containing GUID keys in v1 or path and local ID pairs in v2.
/// @throws std::invalid_argument For unsupported schemas or invalid packaged references.
NLS_ENGINE_API std::string SerializeRuntimeAssetManifest(const RuntimeAssetManifest& manifest);
/// @brief Decodes runtime metadata and validates packaged roots, references and preload lists.
/// @param json Serialized manifest.
/// @param diagnostics Optional failure detail.
/// @return A readable manifest or no value on failure.
NLS_ENGINE_API std::optional<RuntimeAssetManifest> DeserializeRuntimeAssetManifest(
    const std::string& json,
    std::string* diagnostics = nullptr);
} // namespace NLS::Engine
