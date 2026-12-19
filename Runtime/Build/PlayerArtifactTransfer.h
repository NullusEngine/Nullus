#pragma once

#include "Assets/SerializedFile.h"
#include "Assets/AssetReference.h"
#include "Engine/Serialize/PersistentManager.h"

#include <functional>
#include <string>

namespace NLS::Build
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
    void (*rewrite)(Core::SerializedFile&, const PlayerTransferContext&);
    bool level = false;
    bool includeSiblings = false;
    bool prefab = false;
    std::string_view extension;
};

/// @brief Selects the payload conversion and packaging policy for a cooked file.
/// @param type Validated artifact identity.
/// @return Immutable transfer policy for this type.
/// @throws std::invalid_argument For unknown or invalid artifact types.
const PlayerArtifactTransfer& GetPlayerArtifactTransfer(Core::ArtifactType type);
} // namespace NLS::Build
