#pragma once
#include <Scripting/RuntimePlaySession.h>
#include <Engine/Assets/RuntimeAssetDatabase.h>
#include <filesystem>
#include <memory>
#include <string_view>

namespace NLS::Engine
{
class ECSAssetLoader;
}

namespace NLS::Game
{
bool IsECSStartScene(std::string_view path);

/// @brief Resolves a development or legacy ECS scene reference.
/// @param assetId Optional source GUID.
/// @param subAssetKey Scene object key or empty for the default.
/// @param developmentSource Optional source whose metadata supplies the GUID.
/// @return Development scene reference.
Engine::RuntimeAssetRef ResolveECSStartSceneAsset(
    std::string_view assetId, std::string_view subAssetKey,
    const std::filesystem::path& developmentSource = {});

/// @brief Loads the initial ECS scene before the Play session begins.
/// @param session Session owning the resulting world.
/// @param loader Reader bound to the same publication as the startup scene.
/// @param scene Resolved scene identity.
/// @param registerGame Optional game registration run before decoding components.
void ConfigureECSStartScene(Scripting::RuntimePlaySession& session,
                            Engine::ECSAssetLoader loader,
                            Engine::RuntimeAssetRef scene,
                            Scripting::RuntimePlaySession::ECSSetup registerGame = {});
}
