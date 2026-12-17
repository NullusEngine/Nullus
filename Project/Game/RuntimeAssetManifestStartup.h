#pragma once

#include "Engine/Assets/PlayerDescriptor.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Core/ResourceManagement/ResourceHandle.h"
#include "Core/Filesystem/IniFile.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace NLS::Render
{
class Material;
}

namespace NLS::Engine
{
class AssetLoadService;
}

namespace NLS::Game
{
    // Describes a packaged player installation. When detected, the runtime
    // reads content exclusively from the shipped packages and manifest; it
    // never falls back to Library/ArtifactDB or the development project tree.
    struct PackagedRuntime
    {
        std::filesystem::path installRoot;
        std::filesystem::path contentRoot;      // <install>/Data/User
        std::filesystem::path packagesRoot;     // <install>/Data/User/Packages
        std::filesystem::path manifestPath;     // <install>/Data/User/RuntimeAssetManifest.json
        std::vector<std::filesystem::path> packages;
        NLS::Engine::PlayerDescriptor descriptor;
    };

    // Returns the packaged layout when <installRoot>/Data/User/Game.ini and a
    // player descriptor exist. Development runs return std::nullopt.
    std::optional<PackagedRuntime> DetectPackagedRuntime(const std::filesystem::path& installRoot);

    std::filesystem::path ResolveRuntimeArtifactDatabasePathForProjectSettings(
        const std::filesystem::path& projectSettingsPath);

    // Loads the runtime asset database. Packaged installs mount the shipped
    // .npak archives and read the manifest next to them; development runs keep
    // reading Library/ArtifactDB.
    std::optional<NLS::Engine::RuntimeAssetDatabase> LoadRuntimeAssetDatabaseForProjectSettings(
        const std::filesystem::path& projectSettingsPath,
        const PackagedRuntime* packagedRuntime = nullptr);

    /// @brief Resolves the configured startup object in the installed player publication.
    /// @param database Loaded package manifest.
    /// @param settings Game.ini for this installation.
    /// @param expectedType Scene or ECS scene required by the host.
    /// @return A root reference in the manifest's identity format.
    /// @throws std::invalid_argument When the configured object is absent or has the wrong type.
    Engine::RuntimeAssetRef ResolvePlayerStartScene(
        const Engine::RuntimeAssetDatabase& database, Filesystem::IniFile& settings, Core::ArtifactType expectedType);

    // Validates Player.info against the running runtime before content loads.
    // Returns false and fills `error` when the player and packages disagree.
    bool ValidatePackagedRuntimeCompatibility(
        const PackagedRuntime& runtime,
        std::string* error);

    struct RuntimeMaterialPrewarmOptions
    {
        std::vector<NLS::Engine::RuntimeAssetRef> roots;
        std::vector<std::pair<std::string, std::string>> assetPacks;
    };

    std::vector<NLS::Engine::RuntimeAssetRef> CollectRuntimeMaterialPrewarmTargets(
        const NLS::Engine::RuntimeAssetDatabase& runtimeDatabase,
        const RuntimeMaterialPrewarmOptions& options = {});

    std::vector<NLS::Core::ResourceHandle<NLS::Render::Material>> PrewarmRuntimeMaterialAssets(
        NLS::Engine::AssetLoadService& assets,
        const RuntimeMaterialPrewarmOptions& options = {});
}
