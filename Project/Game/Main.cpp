#include "Core/Application.h"
#include "Profiling/CrtAllocHook.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "Plugins/ApplicationPlugins.h"
#include "Plugins/RuntimeDeployment.h"
#include "Plugins/SourcePluginRegistry.h"
#include "LaunchArgs.h"
#include "Rendering/Context/RenderingThreadSystem.h"
#include "RuntimeAssetManifestStartup.h"
#include "ECSSceneStartup.h"
#include <Engine/ECS/ECSAssets.h>
#include <Engine/Assets/AssetLoadService.h>
#include <Engine/SceneSystem/SceneManager.h>
#include <Engine/Serialize/PathNamePersistentManager.h>
#include <Engine/Serialize/ObjectGraphArtifact.h>
#include "Platform/Process/Process.h"

#include "Assets/NpakArchive.h"
#include "Engine/Assets/PlayerDescriptor.h"
#include "Version.h"

#ifdef _WIN32
#include "Windowing/Backends/Win32/Win32Window.h"
#endif
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

using namespace NLS;

namespace
{
	int RunPackageSelfTest()
	{
		const auto installRoots = NLS::Platform::ResolveInstallResourceRoots();
		const auto packaged = NLS::Game::DetectPackagedRuntime(installRoots.installRoot);
		if (!packaged.has_value())
		{
			std::fprintf(stderr, "[package-self-test] No packaged runtime found at '%s'.\n",
				installRoots.installRoot.string().c_str());
			return 2;
		}

		std::string error;
		if (!NLS::Game::ValidatePackagedRuntimeCompatibility(*packaged, &error))
		{
			std::fprintf(stderr, "[package-self-test] Player/package compatibility failed: %s\n", error.c_str());
			return 3;
		}

		for (const auto& packagePath : packaged->packages)
		{
			auto archive = NLS::Core::NpakArchive::Open(packagePath, &error);
			if (!archive.has_value())
			{
				std::fprintf(stderr, "[package-self-test] %s\n", error.c_str());
				return 4;
			}
			if (archive->GetInfo().formatVersion != NLS::Core::NpakFormatVersion)
			{
				std::fprintf(stderr, "[package-self-test] Unsupported container version in '%s'.\n",
					packagePath.string().c_str());
				return 5;
			}
			if (archive->GetEntries().empty())
			{
				std::fprintf(stderr, "[package-self-test] Package '%s' contains no entries.\n",
					packagePath.string().c_str());
				return 6;
			}
		}

		const auto settingsPath = packaged->contentRoot / "Game.ini";
		auto database = NLS::Game::LoadRuntimeAssetDatabaseForProjectSettings(
			settingsPath, &*packaged);
		if (!database.has_value())
		{
			std::fprintf(stderr, "[package-self-test] The runtime asset manifest could not be loaded.\n");
			return 7;
		}

        try
        {
            Filesystem::IniFile settings(settingsPath.string());
            const bool ecs = Game::IsECSStartScene(packaged->descriptor.startScene);
            const auto scene = Game::ResolvePlayerStartScene(*database, settings, ecs ? Core::ArtifactType::ECSScene : Core::ArtifactType::Scene);
            if (const auto* files = database->PlayerFiles())
            {
                for (const auto& preload : files->GetManifest().preloadData)
                {
                    for (const auto& reference : preload.objects)
                    {
                        const auto file = files->Read(reference, Core::ArtifactType::Unknown, error);
                        if (!file)
                            throw std::runtime_error(error);
                        const auto type = file->metadata.types.front().artifactType;
                        if (type == Core::ArtifactType::Scene || type == Core::ArtifactType::Prefab)
                        {
                            const auto graph = Engine::ReadObjectGraphArtifact(file->payload);
                            const auto format = type == Core::ArtifactType::Scene ? "Nullus.ObjectGraph.Scene" : "Nullus.ObjectGraph.Prefab";
                            if (!graph || graph->format != format)
                                throw std::runtime_error("Invalid graph in " + reference.filePath);
                        }
                    }
                }
            }
            if (ecs)
            {
                auto loader = database->PlayerFiles() ? Engine::ECSAssetLoader(*database) :
                                                        Engine::ECSAssetLoader(std::make_shared<Engine::AssetLoadService>(*database, packaged->contentRoot));
                const auto document = loader.Read(scene);
                if (document.kind != ECS::DocumentKind::Scene)
                    throw std::invalid_argument("ECS startup document is not a scene.");
                for (const auto& resource : document.resources)
                    if (!loader.ResolveResource(resource))
                        throw std::invalid_argument("ECS startup resource is missing or has a different content version.");
            }
            else if (!database->PlayerFiles())
            {
                Engine::AssetLoadService assets(*database, packaged->contentRoot);
                if (!Engine::ReadSceneAsset(assets, scene, error))
                    throw std::runtime_error(error);
            }
        }
        catch (const std::exception& failure)
        {
            std::fprintf(stderr, "[package-self-test] Invalid start scene: %s\n", failure.what());
            return 8;
        }

        const auto& scripts = packaged->descriptor.scripts;
        for (const auto& scriptPath : {
                 scripts.managedRuntimeConfig,
                 scripts.managedAssembly,
                 scripts.scriptApiDirectory})
        {
            if (!scriptPath.empty() && !NLS::Core::FilesystemQuery::Exists(packaged->installRoot / std::filesystem::path(scriptPath)).value)
            {
                std::fprintf(stderr, "[package-self-test] Script payload is missing: %s\n", scriptPath.c_str());
                return 9;
            }
        }

        std::printf(
            "[package-self-test] OK: %zu package(s), %zu manifest entries, start scene '%s'.\n",
            packaged->packages.size(),
            database->GetManifest().entries.size(),
            packaged->descriptor.startScene.c_str());
        return 0;
    }

	std::string ResolveLaunchPathArgument(
		const std::filesystem::path& launchWorkingDirectory,
		const std::string& argument)
	{
		std::filesystem::path path(argument);
		if (path.is_relative())
			path = launchWorkingDirectory / path;

		std::error_code error;
		const auto canonicalPath = std::filesystem::weakly_canonical(path, error);
		return (error ? path : canonicalPath).string();
	}

	void ApplyPackagedWorkingDirectory()
	{
		// Installed players keep their working directory at the executable's
		// install root. This makes relative runtime paths stable regardless of
		// where the shell launched the process from, and it keeps content
		// resolution independent from the caller's cwd.
		const auto installRoots = NLS::Platform::ResolveInstallResourceRoots();
		std::error_code error;
		if (!installRoots.installRoot.empty() &&
			NLS::Core::FilesystemQuery::IsRegularFile(installRoots.installRoot / "Player.info").value)
		{
			std::filesystem::current_path(installRoots.installRoot, error);
			if (error)
			{
				std::fprintf(
					stderr,
					"[Game main] failed to enter install root '%s': %s\n",
					installRoots.installRoot.string().c_str(),
					error.message().c_str());
			}
		}
	}
}

int main(int argc, char** argv)
{
	NLS::Base::CrtAllocHook::InstallIfRequested();
	struct CrtAllocHookGuard
	{
		~CrtAllocHookGuard()
		{
			if (NLS::Base::CrtAllocHook::IsInstalled())
			{
				NLS::Base::CrtAllocHook::LogLiveRecordsSummary();
				NLS::Base::CrtAllocHook::Uninstall();
			}
		}
	} crtAllocHookGuard;
#ifdef _WIN32
	// Declare the process DPI aware before any window exists -- Windows caches the awareness the
	// first time a window is created, and changing it afterwards only affects new windows.
	//
	// Game used to declare nothing at all, so on a 125%/150% display Windows treated the process as
	// DPI unaware and bitmap-stretched the whole frame: blurry text and a client rect that was not
	// the real pixel size. The chain lives in NLS::Platform::Win32 so Game, Launcher and Editor
	// cannot drift apart.
	//
	// Deliberately before the logger: the awareness must be in place before the first window, and
	// the logger is not up yet here, so this reports through stderr like other start-up paths.
	switch (NLS::Platform::DeclareDpiAwareness(
		NLS::Platform::DpiAwareness::PerMonitorAware))
	{
	case NLS::Platform::DpiAwareness::PerMonitorAware:
		break; // what was asked for
	default:
		std::fprintf(stderr, "[main] DPI awareness: %s\n",
			NLS::Platform::DescribeDpiAwareness(
				NLS::Platform::GetCurrentDpiAwareness()));
		break;
	}
#endif
		const Render::ScopedGameThread gameThread;
	const auto launchWorkingDirectory = std::filesystem::current_path();
	const std::filesystem::path executableArgument = argc > 0 ? argv[0] : "";
	if (!executableArgument.empty())
	{
		std::error_code pathError;
		const auto executablePath = std::filesystem::absolute(executableArgument, pathError);
		const auto executableDirectory = executablePath.parent_path();
		if (!pathError && !executableDirectory.empty())
			std::filesystem::current_path(executableDirectory, pathError);
		if (pathError)
		{
			std::fprintf(
				stderr,
				"[Game main] failed to resolve executable directory: %s\n",
				pathError.message().c_str());
		}
	}
	ApplyPackagedWorkingDirectory();

	for (int index = 1; index < argc; ++index)
	{
		if (std::strcmp(argv[index], "--package-self-test") == 0)
			return RunPackageSelfTest();
        if (std::strcmp(argv[index], "--plugin-self-test") == 0)
            return Plugins::RunRuntimePluginSelfTest(Platform::ResolveInstallResourceRoots().installRoot,Plugins::RegisterCompiledSourcePlugins);
	}

	NLS::Game::ParsedGameLaunchArgs launchArgs = NLS::Game::ParseGameArgs(argc, argv);
	if (launchArgs.showHelp)
	{
		NLS::Game::PrintUsage(argv[0]);
		return EXIT_SUCCESS;
	}
	if (launchArgs.hasError)
		return EXIT_FAILURE;
	if (launchArgs.projectPathOverride.has_value())
	{
		launchArgs.projectPathOverride = ResolveLaunchPathArgument(
			launchWorkingDirectory,
			launchArgs.projectPathOverride.value());
	}

	try
	{
        const auto installRoot = Platform::ResolveInstallResourceRoots().installRoot;
        const bool packaged = NLS::Core::FilesystemQuery::IsRegularFile(installRoot / "Player.info").value;
        auto pluginProjectRoot = launchArgs.projectPathOverride.has_value() && !packaged
            ? std::filesystem::path(*launchArgs.projectPathOverride) : installRoot;
        // The CLI accepts both a project file and a directory. Plugin discovery
        // owns Packages beneath the project directory, while Context still needs
        // the original argument to resolve the selected project settings file.
        if (!packaged && launchArgs.projectPathOverride.has_value())
        {
            std::error_code error;
            if (NLS::Core::FilesystemQuery::IsRegularFile(pluginProjectRoot).value)
                pluginProjectRoot = pluginProjectRoot.parent_path();
        }
        Plugins::ApplicationPlugins plugins(NLS::Core::HostKind::Game,
            pluginProjectRoot, {}, packaged, Plugins::RegisterCompiledSourcePlugins);
		Game::Application app(
			launchArgs.hasRenderDocOverride
				? std::optional<Render::RenderDocSettings>(launchArgs.renderDocSettings)
				: std::nullopt,
			launchArgs.backendOverride,
			launchArgs.projectPathOverride,
			launchArgs.materialValidation);
		app.Run();
		return EXIT_SUCCESS;
	}
	catch (const std::exception& e)
	{
		std::fprintf(stderr, "[Game main] std::exception: %s\n", e.what());
		return EXIT_FAILURE;
	}
	catch (...)
	{
		std::fprintf(stderr, "[Game main] unknown exception\n");
		return EXIT_FAILURE;
	}
}
