#include "ECSSceneStartup.h"
#include <Core/Assets/AssetMeta.h>
#include <Engine/ECS/ECSAssets.h>
#include <Engine/ECS/TransformHierarchy.h>
#include <Engine/ECS/RenderWorld.h>
#include <stdexcept>

namespace NLS::Game
{
bool IsECSStartScene(std::string_view path)
{ return NLS::Core::InferAssetType(std::filesystem::path(path)) == NLS::Core::AssetType::ECSScene; }

Engine::RuntimeAssetRef ResolveECSStartSceneAsset(std::string_view assetId,
    std::string_view subAssetKey, const std::filesystem::path& developmentSource)
{
    NLS::Core::AssetId id;
    if (!assetId.empty())
    {
        const auto guid = Guid::TryParse(std::string(assetId));
        if (!guid || !guid->IsValid()) throw std::invalid_argument("ECS start_scene_asset is not a valid GUID");
        id = NLS::Core::AssetId(*guid);
    }
    else if (!developmentSource.empty())
    {
        const auto meta = NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(developmentSource));
        if (meta && (meta->assetType == NLS::Core::AssetType::ECSScene ||
            (meta->assetType == NLS::Core::AssetType::Unknown && IsECSStartScene(developmentSource.generic_string())))) id = meta->id;
    }
    if (!id.IsValid()) throw std::invalid_argument("ECS startup requires start_scene_asset; rebuild the player or configure a valid ECS scene GUID");
    return {id, subAssetKey.empty() ? "ecs-scene:main" : std::string(subAssetKey)};
}

void ConfigureECSStartScene(Scripting::RuntimePlaySession& session,
                            Engine::ECSAssetLoader reader,
                            Engine::RuntimeAssetRef scene,
                            Scripting::RuntimePlaySession::ECSSetup registerGame)
{
    if (!reader.IsScene(scene))
        throw std::invalid_argument("ECS startup asset is absent or is not a cooked ECS scene.");
    auto resources = Engine::CreateRenderResourceResolver();
    auto loader = std::make_shared<const Engine::ECSAssetLoader>(std::move(reader));
    session.EnableECS([loader = std::move(loader), resources = std::move(resources), scene = std::move(scene), registerGame = std::move(registerGame)]
        (Engine::RuntimeWorld& runtime, Engine::Scene& host)
    {
        Engine::RegisterTransformSystem(runtime.GetWorld());
        runtime.EnableRendering(resources);
        runtime.EnablePhysics();
        runtime.ConfigureAssets(loader);
        if (registerGame) registerGame(runtime, host);
        constexpr uint64_t startupChunk = 1;
        const auto loaded = runtime.Streaming().Wait(runtime.RequestSceneAsset(startupChunk, scene));
        if (loaded.status != ECS::SceneLoadStatus::Loaded)
            throw std::runtime_error("Cannot load ECS start scene: " + loaded.error);
    });
}
}
