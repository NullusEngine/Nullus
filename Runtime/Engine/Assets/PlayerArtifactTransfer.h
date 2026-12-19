#pragma once

#include "Assets/SerializedFile.h"
#include "Assets/AssetReference.h"
#include "Engine/Serialize/PersistentManager.h"
#include "EngineDef.h"

#include <functional>
#include <string>
#include <string_view>

namespace NLS::Engine
{
/// @brief Resolves references against the current player publication during one payload conversion.
struct PlayerTransferContext
{
    std::string_view fileName;
    std::function<Core::AssetReference(const Core::AssetReference&)> reference;
    std::function<Engine::ObjectIdentifier(const Engine::ObjectIdentifier&)> object;
    std::function<std::string(Core::AssetId, const std::string&, std::string&)> resource;
};

/// @brief Describes the file layout and conversion required by an artifact type.
struct PlayerArtifactTransfer
{
    /// @brief Rewrites references in a structured payload and discards editor object offsets.
    /// @param file Serialized file to convert.
    /// @param context Reference resolvers for the current output.
    static void TransferFields(Core::SerializedFile& file, const PlayerTransferContext& context);

    void (*rewrite)(Core::SerializedFile&, const PlayerTransferContext&) = TransferFields;
    bool level = false;
    bool includeSiblings = false;
    bool prefab = false;
    std::string_view extension;
};

/// @brief Selects the payload conversion and packaging policy for a cooked file.
/// @param type Validated artifact identity.
/// @return Immutable transfer policy for this type.
/// @throws std::invalid_argument For unknown or invalid artifact types.
NLS_ENGINE_API const PlayerArtifactTransfer& GetPlayerArtifactTransfer(Core::ArtifactType type);
} // namespace NLS::Engine
