#pragma once

#include <functional>
#include "EngineDef.h"
#include "Assets/ArtifactWriter.h"
#include "Serialize/ObjectGraphDocument.h"

namespace NLS::Engine
{
/// @brief Encodes a scene or prefab with the same record representation as graph caches.
/// @param document Validated source graph.
/// @param artifact Destination payload with its artifact type already set.
/// @param error Receives an error when the graph has invalid object identities.
/// @param remap Optional mapping applied to external references during the transfer.
/// @param remapAsset Optional mapping for reflected fields and asset reference strings.
/// @return True after building the payload, object index and reflected type layouts.
NLS_ENGINE_API bool WriteObjectGraphArtifact(
    const ObjectGraphDocument& document, Core::ArtifactPayload& artifact, std::string& error,
    const std::function<ObjectIdentifier(const ObjectIdentifier&)>& remap = {},
    const std::function<Core::AssetReference(const Core::AssetReference&)>& remapAsset = {});

/// @brief Decodes a binary graph artifact or a legacy text payload.
/// @param bytes Raw graph payload without the SerializedFile envelope.
/// @return The decoded graph, or no value for malformed input.
NLS_ENGINE_API std::optional<ObjectGraphDocument> ReadObjectGraphArtifact(std::span<const uint8_t> bytes);
} // namespace NLS::Engine
