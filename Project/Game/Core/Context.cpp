#include "Engine/Assets/GpuAssetLoaders.h"
#include <filesystem>
#include <Core/Modules/ModuleServices.h>
#include <algorithm>
#include <sstream>
#include <utility>
#include <vector>

#include "Core/Context.h"

#include <Core/ServiceLocator.h>
#include <Reflection/JsonConfig.h>
#include <fstream>
#include <UI/Documents/UIDocumentResourceResolver.h>
#include <Engine/UI/UIDocumentRuntimeResolver.h>
#include <UI/Documents/UIDocumentSourceResolver.h>
#include <Debug/Logger.h>
#include <stdexcept>
#include <Settings/ProjectLaunchOptions.h>
#include <Platform/Process/Process.h>
#include "Rendering/BaseSceneRenderer.h"
#include "Rendering/SceneRenderStoreRegistry.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Rendering/Tooling/RenderDocEnvironment.h"
#include "Utils/PathParser.h"
#include "RuntimeAssetManifestStartup.h"
#include <Scripting/ScriptComponent.h>
#include <Scripting/ScriptRuntimeSetup.h>
#include <Jobs/JobSystem.h>
#include <TaskGraph/TaskGraphSystem.h>
#include <Threading/ExecutionThreadBudget.h>
#include <Rendering/Context/RenderingThreadSystem.h>
#include <thread>
#include "Core/Filesystem/FileSystemQuery.h"
using namespace NLS;
using namespace NLS::Core;
using namespace NLS::Core;

namespace
{
	void BindScriptComponentToRuntime(
		NLS::Engine::Component* component,
		NLS::Scripting::ScriptRuntime& runtime)
	{
		if (auto* script = dynamic_cast<NLS::Scripting::ScriptComponent*>(component))
			script->SetRuntime(&runtime);
	}

	void BindScriptComponentsToRuntime(
		NLS::Engine::Scene* scene,
		NLS::Scripting::ScriptRuntime& runtime)
	{
		if (!scene)
			return;
		for (auto* gameObject : scene->GetGameObjects())
		{
			if (!gameObject)
				continue;
			for (const auto& component : gameObject->GetComponents())
				BindScriptComponentToRuntime(component.get(), runtime);
		}
	}

	std::string EnsureTrailingPathSeparator(const std::filesystem::path& path)
	{
		auto text = path.lexically_normal().string();
		if (!text.empty() && text.back() != '\\' && text.back() != '/')
			text += Utils::PathParser::Separator();
		return text;
	}

	struct ResolvedGameProjectPaths
	{
		std::string settingsPath;
		std::string assetsPath;
		std::string scriptsPath;
	};

	std::optional<std::filesystem::path> ResolveProjectSettingsPathFromInput(const std::filesystem::path& inputPath)
	{
		std::error_code error;
		const std::filesystem::path normalizedInput = std::filesystem::weakly_canonical(inputPath, error);
		const std::filesystem::path effectiveInput = error ? inputPath : normalizedInput;

		if (std::filesystem::is_regular_file(effectiveInput, error) && effectiveInput.extension() == ".nullus")
			return effectiveInput;

		if (std::filesystem::is_directory(effectiveInput, error))
		{
			for (const auto& entry : std::filesystem::directory_iterator(effectiveInput, error))
			{
				if (error)
					break;
				if (entry.is_regular_file() && entry.path().extension() == ".nullus")
					return entry.path();
			}
		}

		return std::nullopt;
	}

	ResolvedGameProjectPaths ResolveGameProjectPaths(const std::optional<std::string>& projectPathOverride)
	{
		ResolvedGameProjectPaths result;

		if (projectPathOverride.has_value())
		{
			if (const auto resolvedProject = ResolveProjectSettingsPathFromInput(projectPathOverride.value()); resolvedProject.has_value())
			{
				result.settingsPath = resolvedProject->string();
				result.assetsPath = (resolvedProject->parent_path() / "Assets").string() + Utils::PathParser::Separator();
				result.scriptsPath = (resolvedProject->parent_path() / "Scripts").string() + Utils::PathParser::Separator();
				return result;
			}
		}

		if (const char* explicitProject = std::getenv("NLS_PROJECT_FILE"); explicitProject != nullptr)
		{
			if (const auto resolvedProject = ResolveProjectSettingsPathFromInput(explicitProject); resolvedProject.has_value())
			{
				result.settingsPath = resolvedProject->string();
				result.assetsPath = (resolvedProject->parent_path() / "Assets").string() + Utils::PathParser::Separator();
				result.scriptsPath = (resolvedProject->parent_path() / "Scripts").string() + Utils::PathParser::Separator();
				return result;
			}
		}

		// Installed players locate content through the executable's install
		// root, never through the working directory or a development project
		// above it. This keeps packaged games working from any cwd, including
		// read-only installs and paths with non-ASCII characters.
		const auto installRoots = NLS::Platform::ResolveInstallResourceRoots();
		const auto packagedSettings = installRoots.installRoot / "Data" / "User" / "Game.ini";
		std::error_code packagedError;
		if (NLS::Core::FilesystemQuery::IsRegularFile(packagedSettings).value)
		{
			result.settingsPath = packagedSettings.string();
			result.assetsPath = (packagedSettings.parent_path() / "Assets").string() + Utils::PathParser::Separator();
			result.scriptsPath = (packagedSettings.parent_path() / "Scripts").string() + Utils::PathParser::Separator();
			return result;
		}

		const auto cwd = std::filesystem::current_path();
		const auto workingDirectorySettings = cwd / "Data" / "User" / "Game.ini";
		if (NLS::Core::FilesystemQuery::Exists(workingDirectorySettings).value)
		{
			result.settingsPath = workingDirectorySettings.string();
			result.assetsPath = (cwd / "Data" / "User" / "Assets").string() + Utils::PathParser::Separator();
			result.scriptsPath = (cwd / "Data" / "User" / "Scripts").string() + Utils::PathParser::Separator();
			return result;
		}

		for (auto probe = cwd; !probe.empty(); probe = probe.parent_path())
		{
			const auto testProject = probe / "TestProject" / "TestProject.nullus";
			if (NLS::Core::FilesystemQuery::Exists(testProject).value)
			{
				result.settingsPath = testProject.string();
				result.assetsPath = (testProject.parent_path() / "Assets").string() + Utils::PathParser::Separator();
				result.scriptsPath = (testProject.parent_path() / "Scripts").string() + Utils::PathParser::Separator();
				return result;
			}

			std::error_code error;
			for (const auto& child : std::filesystem::directory_iterator(probe, error))
			{
				if (error)
					break;

				if (!child.is_directory())
					continue;

				for (const auto& candidate : std::filesystem::directory_iterator(child.path(), error))
				{
					if (error)
						break;

					if (candidate.is_regular_file() && candidate.path().extension() == ".nullus")
					{
						result.settingsPath = candidate.path().string();
						result.assetsPath = (candidate.path().parent_path() / "Assets").string() + Utils::PathParser::Separator();
						result.scriptsPath = (candidate.path().parent_path() / "Scripts").string() + Utils::PathParser::Separator();
						return result;
					}
				}
			}

			if (probe == probe.root_path())
				break;
		}

		return result;
	}

	// The display mode the project asks for, by name (PlayerSettings' d3d11FullscreenMode).
	// Names rather than numbers so a project file stays readable and reordering the enum
	// cannot silently change meaning.

	// Serialized project settings (ProjectSettings/editor-settings.json) are
	// the single source for these keys; the project INI is only a read-only
	// migration fallback for projects never opened in the Editor.
	NLS::Game::JsonProjectSettings LoadJsonProjectSettings(const std::filesystem::path& iniPath)
	{
		NLS::Game::JsonProjectSettings result;
		const auto path = iniPath.parent_path() / "ProjectSettings" / "editor-settings.json";
		std::ifstream file(path);
		if (!file.is_open())
			return result;
		const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		std::string error;
		const Json root = Json::parse(content, error);
		if (!error.empty() || !root.is_object())
			return result;
		const Json player = root["objects"]["editor.project.player"]["fields"];
		if (player.is_object())
		{
			if (player["fullscreen"].is_bool()) result.fullscreen = player["fullscreen"].bool_value();
			if (player["vsync"].is_bool()) result.vsync = player["vsync"].bool_value();
		}
		const Json graphics = root["objects"]["editor.project.graphics"]["fields"];
		if (graphics.is_object())
		{
			if (graphics["graphicsBackend"].is_string()) result.graphicsBackend = graphics["graphicsBackend"].string_value();
			if (graphics["multiSampling"].is_bool()) result.multiSampling = graphics["multiSampling"].bool_value();
			if (graphics["enableLightGrid"].is_bool()) result.enableLightGrid = graphics["enableLightGrid"].bool_value();
			if (graphics["enableLOD"].is_bool()) result.enableLOD = graphics["enableLOD"].bool_value();
			if (graphics["enableHLOD"].is_bool()) result.enableHLOD = graphics["enableHLOD"].bool_value();
			if (graphics["enableHZBOcclusion"].is_bool()) result.enableHZBOcclusion = graphics["enableHZBOcclusion"].bool_value();
		}
		return result;
	}

	Windowing::FullscreenMode ResolveDisplayMode(NLS::Filesystem::IniFile& projectSettings, const NLS::Game::JsonProjectSettings& jsonSettings)
	{
		constexpr std::pair<const char*, Windowing::FullscreenMode> kModeNames[] = {
			{ "ExclusiveFullscreen", Windowing::FullscreenMode::ExclusiveFullscreen },
			{ "FullscreenWindow", Windowing::FullscreenMode::FullscreenWindow },
			{ "MaximizedWindow", Windowing::FullscreenMode::MaximizedWindow },
			{ "Windowed", Windowing::FullscreenMode::Windowed },
		};

		if (projectSettings.IsKeyExisting("fullscreen_mode"))
		{
			const auto requested = projectSettings.Get<std::string>("fullscreen_mode");
			for (const auto& [name, mode] : kModeNames)
				if (requested == name)
					return mode;
			NLS_LOG_WARNING("Unknown fullscreen_mode '" + requested + "'; opening windowed");
			return Windowing::FullscreenMode::Windowed;
		}

		// Older project files carry only the boolean, whose meaning was always the borderless form
		// (that is what Window.cpp:99-102 did with it). Keeping it working is required: an existing
		// project must not start opening exclusive just because the field was widened.
		if (jsonSettings.fullscreen.has_value())
			return *jsonSettings.fullscreen
				? Windowing::FullscreenMode::FullscreenWindow
				: Windowing::FullscreenMode::Windowed;
		if (projectSettings.IsKeyExisting("fullscreen"))
			return projectSettings.Get<bool>("fullscreen")
				? Windowing::FullscreenMode::FullscreenWindow
				: Windowing::FullscreenMode::Windowed;

		return Windowing::FullscreenMode::Invalid;
	}
	NLS::Render::EGraphicsBackend ResolveGraphicsBackend(NLS::Filesystem::IniFile& projectSettings, const NLS::Game::JsonProjectSettings& jsonSettings)
	{
		if (jsonSettings.graphicsBackend.has_value() && !jsonSettings.graphicsBackend->empty())
		{
			return NLS::Render::ParseGraphicsBackendOrDefault(
				*jsonSettings.graphicsBackend,
				NLS::Render::GetPhase1RequiredRuntimeBackend());
		}
		if (projectSettings.IsKeyExisting("graphics_backend"))
		{
			return NLS::Render::ParseGraphicsBackendOrDefault(
				projectSettings.Get<std::string>("graphics_backend"),
				NLS::Render::GetPhase1RequiredRuntimeBackend());
		}

		return NLS::Render::GetPhase1RequiredRuntimeBackend();
	}

	std::vector<std::pair<std::string, std::string>> ParseRuntimePrewarmAssetPacks(
		const std::string& value)
	{
		std::vector<std::pair<std::string, std::string>> packs;
		std::stringstream stream(value);
		std::string item;
		while (std::getline(stream, item, ';'))
		{
			if (item.empty())
				continue;

			const auto separator = item.find(':');
			if (separator == std::string::npos)
				packs.emplace_back(item, std::string {});
			else
				packs.emplace_back(item.substr(0u, separator), item.substr(separator + 1u));
		}
		return packs;
	}
}

Game::Context::Context(
	std::optional<Render::RenderDocSettings> p_renderDocOverride,
	std::optional<Render::EGraphicsBackend> p_backendOverride,
	std::optional<std::string> p_projectPathOverride)
    : engineAssetsPath(EnsureTrailingPathSeparator(NLS::Platform::ResolveInstallResourceRoots().engineAssetsRoot)), projectAssetsPath(ResolveGameProjectPaths(p_projectPathOverride).assetsPath),
	projectScriptsPath(ResolveGameProjectPaths(p_projectPathOverride).scriptsPath),
	projectSettings(ResolveGameProjectPaths(p_projectPathOverride).settingsPath),
	sceneManager(projectAssetsPath),
	m_renderDocOverride(std::move(p_renderDocOverride)),
	m_backendOverride(p_backendOverride),
	m_projectPathOverride(p_projectPathOverride)
{
	const auto resolvedProjectPaths = ResolveGameProjectPaths(m_projectPathOverride);

	// A packaged player is detected from its install root. It mounts the
	// shipped .npak archives and must never fall back to Library/ArtifactDB or
	// a development project discovered by walking parent directories.
	const auto packagedRuntime = DetectPackagedRuntime(
		NLS::Platform::ResolveInstallResourceRoots().installRoot);
		packagedContent = packagedRuntime.has_value();
		runtimeContentRoot = packagedRuntime ? packagedRuntime->contentRoot :
			ResolveRuntimeArtifactDatabasePathForProjectSettings(resolvedProjectPaths.settingsPath).parent_path().parent_path();
	if (packagedRuntime.has_value())
	{
		std::string compatibilityError;
		if (!ValidatePackagedRuntimeCompatibility(*packagedRuntime, &compatibilityError))
			throw std::runtime_error("Game startup failed: " + compatibilityError);
		NLS_LOG_INFO(
			"Game runtime using packaged content: " +
			std::to_string(packagedRuntime->packages.size()) + " package(s) under " +
			packagedRuntime->packagesRoot.string());
	}

	MeshManager::ProvideAssetPaths(projectAssetsPath, engineAssetsPath);
	TextureManager::ProvideAssetPaths(projectAssetsPath, engineAssetsPath);
	ShaderManager::ProvideAssetPaths(projectAssetsPath, engineAssetsPath);
    MaterialManager::ProvideAssetPaths(projectAssetsPath, engineAssetsPath);

	// Scene documents store "Assets/..." references. Resolve them against the
	// project so a canvas assigned at runtime loads its document immediately
	// instead of waiting for the deferred startup pass alone.
	NLS::UI::SetUIDocumentSourcePathResolver(
		[assetsPath = projectAssetsPath](const NLS::UI::UIDocumentReference& reference)
		{
			return NLS::UI::ResolveProjectUIDocumentPath(
				assetsPath,
				reference.GetResourcePath());
		});

	if (!projectSettings.IsKeyExisting("start_scene"))
		projectSettings.Add<std::string>("start_scene", "");
	// HLOD proxy draw reduction. Off by default: it only helps scenes whose
	// importer produced `hlod-proxy:` cluster artifacts, and costs a small
	// per-frame visibility pass otherwise.
	if (!projectSettings.IsKeyExisting("renderdoc_enabled"))
		projectSettings.Add<bool>("renderdoc_enabled", false);
	if (!projectSettings.IsKeyExisting("renderdoc_capture_after_frames"))
		projectSettings.Add<int>("renderdoc_capture_after_frames", 0);

	if (!resolvedProjectPaths.settingsPath.empty())
		NLS_LOG_INFO("Game runtime using project settings: " + resolvedProjectPaths.settingsPath);
	else
		NLS_LOG_WARNING("Game runtime could not resolve a project settings file. Falling back to in-memory defaults.");

	runtimeAssetDatabase = LoadRuntimeAssetDatabaseForProjectSettings(
		resolvedProjectPaths.settingsPath,
		packagedRuntime.has_value() ? &*packagedRuntime : nullptr);
	if (runtimeAssetDatabase.has_value())
	{
		if (packagedRuntime.has_value())
		{
			NLS_LOG_INFO("Game runtime loaded packaged runtime asset manifest: " +
				packagedRuntime->manifestPath.string());
		}
		else
		{
			const auto artifactDatabasePath =
				ResolveRuntimeArtifactDatabasePathForProjectSettings(resolvedProjectPaths.settingsPath);
			NLS_LOG_INFO("Game runtime loaded ArtifactDB: " + artifactDatabasePath.string());
		}
	}
	else if (packagedRuntime.has_value())
	{
		throw std::runtime_error(
			"Game startup failed: the packaged runtime asset manifest could not be loaded.");
	}

	/* Settings */
	Windowing::DeviceSettings deviceSettings;
	deviceSettings.contextMajorVersion = 4;
	deviceSettings.contextMinorVersion = 3;
	deviceSettings.samples = 4;

	Windowing::WindowSettings windowSettings;
	windowSettings.title = "Nullus";
	windowSettings.width = 1600;
	windowSettings.height = 900;
	windowSettings.maximized = false;
	windowSettings.resizable = false;
	jsonProjectSettings = LoadJsonProjectSettings(resolvedProjectPaths.settingsPath);
	windowSettings.fullscreenMode = ResolveDisplayMode(projectSettings, jsonProjectSettings);
	windowSettings.samples = 4;
	auto graphicsBackend = ResolveGraphicsBackend(projectSettings, jsonProjectSettings);
	if (m_backendOverride.has_value())
	{
		graphicsBackend = m_backendOverride.value();
		NLS_LOG_INFO("Using command-line backend override: " + std::string(NLS::Render::ToString(graphicsBackend)));
	}
	if (const auto restriction =
		NLS::Render::GetPhase1BackendSelectionRestrictionMessage(graphicsBackend, "Game runtime");
		restriction.has_value())
	{
		throw std::runtime_error(*restriction);
	}
	windowSettings.clientAPI = Windowing::WindowClientAPI::NoAPI;

	NLS::Render::PipelineState basePSO;
	basePSO.multisample = jsonProjectSettings.multiSampling.value_or(projectSettings.GetOrDefault<bool>("multi_sampling", true));

	NLS::Render::DriverSettings driverSettings;
	driverSettings.graphicsBackend = graphicsBackend;
	std::string launchOptionsError;
	const auto launchOptions = NLS::Engine::ReadProjectLaunchOptions(
		resolvedProjectPaths.settingsPath, &launchOptionsError);
	if (!launchOptionsError.empty())
		throw std::runtime_error("Game: " + launchOptionsError);
	driverSettings.rhiThreadMode = launchOptions.rhiThreadMode;
	driverSettings.enableLightGrid = jsonProjectSettings.enableLightGrid.value_or(projectSettings.GetOrDefault<bool>("enable_light_grid", true));
	driverSettings.defaultPipelineState = basePSO;

	Render::RenderDocSettings renderDocSettings;
	renderDocSettings.enabled = projectSettings.GetOrDefault<bool>("renderdoc_enabled", false);
	const int captureAfterFrames = projectSettings.GetOrDefault<int>("renderdoc_capture_after_frames", 0);
	renderDocSettings.startupCaptureAfterFrames = captureAfterFrames > 0 ? static_cast<uint32_t>(captureAfterFrames) : 0u;
	if (renderDocSettings.startupCaptureAfterFrames > 0u)
		renderDocSettings.enabled = true;
	if (m_renderDocOverride.has_value())
		renderDocSettings = m_renderDocOverride.value();

	if (renderDocSettings.enabled || renderDocSettings.startupCaptureAfterFrames > 0)
	{
		driverSettings.renderDoc = renderDocSettings;
		NLS_LOG_INFO(
			std::string("RenderDoc: applied ") +
			(m_renderDocOverride.has_value() ? "command-line override" : "project settings") +
			" (enabled=" + std::string(renderDocSettings.enabled ? "true" : "false") +
			", captureAfterFrames=" + std::to_string(renderDocSettings.startupCaptureAfterFrames) + ")");
	}

	Render::ApplyRenderDocEnvironmentOverrides(
		driverSettings.renderDoc,
		Render::ResolveRenderDocDefaultCaptureDirectory(resolvedProjectPaths.settingsPath, "Game"),
		"Game");
	Render::PreloadRenderDocIfAvailable(driverSettings.renderDoc);

	/* Window creation */
	device = std::make_unique<NLS::Context::Device>(deviceSettings);
	window = std::make_unique<NLS::Windowing::Window>(*device, windowSettings);
    uiClipboard = NLS::UI::UIClipboardSystem::BindWindow(*window);
    window->SetIcon(engineAssetsPath + "Brand" + Utils::PathParser::Separator() + "NullusLogoMark.svg");
	inputManager = std::make_unique<NLS::Windowing::InputManager>(*window);
	if (projectSettings.GetOrDefault<bool>("input_physical_devices", false) && !inputManager->GetPlatformBackend().EnablePhysicalDevices(true))
		NLS_LOG_WARNING("Physical input unavailable: " + inputManager->GetPlatformBackend().GetPhysicalInputStatus().diagnostic);
	driverSettings.window = window.get();

		// Establish the application's shared scheduler before Driver acquires it.
	StartJobSystemFromRenderingBudget();
		/* Graphics context creation */
		driver = std::make_unique<NLS::Render::Driver>(driverSettings);

	const auto runtimeReadiness = driver->EvaluateGameMainRuntimeReadiness(graphicsBackend);
	if (runtimeReadiness.primaryWarning.has_value())
		NLS_LOG_WARNING(runtimeReadiness.primaryWarning.value());
	if (runtimeReadiness.detailWarning.has_value())
		NLS_LOG_WARNING(runtimeReadiness.detailWarning.value());

	if (runtimeReadiness.primaryWarning.has_value())
	{
		throw std::runtime_error(runtimeReadiness.primaryWarning.value());
	}

	if (driver == nullptr || driver->GetActiveGraphicsBackend() == NLS::Render::EGraphicsBackend::NONE)
	{
		const std::string message =
			"Game startup failed: could not create a usable RHI device for backend " +
			std::string(NLS::Render::ToString(graphicsBackend)) + ".";
		NLS_LOG_ERROR(message);
		throw std::runtime_error(message);
	}

	if (!driver->CreatePlatformSwapchain(
		*window,
		static_cast<uint32_t>(windowSettings.width),
		static_cast<uint32_t>(windowSettings.height),
		jsonProjectSettings.vsync.value_or(projectSettings.GetOrDefault<bool>("vsync", true))))
	{
		const std::string message = "Game startup failed: CreatePlatformSwapchain returned false.";
		NLS_LOG_ERROR(message);
		throw std::runtime_error(message);
	}
	window->FramebufferResizeEvent.AddListener([this](uint16_t width, uint16_t height)
	{
		if (driver != nullptr && width > 0u && height > 0u)
		{
			driver->ResizePlatformSwapchain(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
		}
	});


	/* Service Locator providing */
	ServiceLocator::Provide<NLS::Render::Driver>(*driver);
	ServiceLocator::Provide<MeshManager>(meshManager);
	ServiceLocator::Provide<TextureManager>(textureManager);
	ServiceLocator::Provide<ShaderManager>(shaderManager);
	ServiceLocator::Provide<MaterialManager>(materialManager);
		ServiceLocator::Provide<ResourceLifetimeRegistry>(resourceLifetimeRegistry);
	NLS::UI::SetUIDocumentResourceResolver(NLS::Engine::CreateRuntimeUIDocumentResourceResolver());
	if (runtimeAssetDatabase.has_value())
	{
        runtimeAssetDatabase->Activate();
        ServiceLocator::Provide<NLS::Engine::RuntimeAssetDatabase>(*runtimeAssetDatabase);
        if (!runtimeAssetDatabase->PlayerFiles())
        {
            assetLoadService = std::make_shared<NLS::Engine::AssetLoadService>(*runtimeAssetDatabase, runtimeContentRoot, &resourceLifetimeRegistry);
            ServiceLocator::Provide(*assetLoadService);
        }
        NLS::Engine::BindPublishedGpuAssets(
            assetLoadService,
            meshManager,
            materialManager,
            textureManager,
            shaderManager,
            packagedRuntime.has_value()
                ? NLS::Engine::PublishedArtifactMissPolicy::RequirePublishedArtifact
                : NLS::Engine::PublishedArtifactMissPolicy::AllowSourceFallback);
	}
	NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(shaderManager);
	if (assetLoadService)
	{
		RuntimeMaterialPrewarmOptions prewarmOptions;
		prewarmOptions.assetPacks = ParseRuntimePrewarmAssetPacks(
			projectSettings.GetOrDefault<std::string>("runtime_prewarm_asset_packs", ""));
		runtimePrewarmedMaterials = PrewarmRuntimeMaterialAssets(*assetLoadService, prewarmOptions);
	}

	NLS::Scripting::ScriptRuntimeSetupOptions scriptingOptions;
	scriptingOptions.projectRoot = std::filesystem::path(resolvedProjectPaths.assetsPath).parent_path();
    const auto deployedScriptApi = NLS::Platform::ResolveInstallResourceRoots().installRoot / "Scripts" / "Api";
    if (NLS::Core::FilesystemQuery::IsRegularFile(deployedScriptApi / "ScriptApi.bin").value)
        scriptingOptions.scriptApiDirectory = deployedScriptApi;
	if (packagedRuntime.has_value())
	{
		// Packaged scripts and the self-contained .NET runtime live under the
		// install root; never resolve them from the build tree.
		const auto& scripts = packagedRuntime->descriptor.scripts;
		const auto installRoot = packagedRuntime->installRoot;
        if (scripts.scriptApiDirectory.empty())
            throw std::runtime_error("Packaged Player is missing its Script API contract directory.");
			const auto& backends = packagedRuntime->descriptor.scriptBackends;
			scriptingOptions.enableCSharp = std::find(backends.begin(), backends.end(), "csharp") != backends.end();
			scriptingOptions.enableLua = std::find(backends.begin(), backends.end(), "lua") != backends.end();
		if (!scripts.dotnetRoot.empty())
			scriptingOptions.dotnetRoot = installRoot / std::filesystem::path(scripts.dotnetRoot);
		if (!scripts.managedRuntimeConfig.empty())
			scriptingOptions.managedRuntimeConfig = installRoot / std::filesystem::path(scripts.managedRuntimeConfig);
		if (!scripts.managedAssembly.empty())
			scriptingOptions.managedAssembly = installRoot / std::filesystem::path(scripts.managedAssembly);
		if (!scripts.scriptApiDirectory.empty())
			scriptingOptions.scriptApiDirectory = installRoot / std::filesystem::path(scripts.scriptApiDirectory);
	}
	const auto scriptingSetup = NLS::Scripting::InitializeScriptRuntime(scriptRuntime, scriptingOptions);
	if (!scriptingSetup.status.Succeeded())
	{
		NLS_LOG_WARNING("Game scripting runtime was not initialized: " + scriptingSetup.status.message);
	}
	else
	{
		NLS_LOG_INFO(
			"Game scripting runtime initialized (Lua=" +
			std::string(scriptingSetup.luaRegistered ? "on" : "off") +
			", C#=" + std::string(scriptingSetup.csharpRegistered ? "on" : "off") +
			", schema=" + scriptRuntime.GetApi().GetSchemaHashHex() + ").");
	}
	m_sceneLoadListener = sceneManager.SceneLoadEvent.AddListener([this]
	{
		if (auto* scene = sceneManager.GetCurrentScene())
		{
			BindScriptComponentsToRuntime(scene, scriptRuntime);
			m_sceneComponentAddedListener = scene->ComponentAddedEvent.AddListener([this](auto* component)
			{
				BindScriptComponentToRuntime(component, scriptRuntime);
			});
		}
	});
	if (auto* scene = sceneManager.GetCurrentScene())
	{
		BindScriptComponentsToRuntime(scene, scriptRuntime);
		m_sceneComponentAddedListener = scene->ComponentAddedEvent.AddListener([this](auto* component)
		{
			BindScriptComponentToRuntime(component, scriptRuntime);
		});
	}
}

Game::Context::~Context()
{
    NLS::Core::CloseHostModules();
	if (m_sceneLoadListener != NLS::InvalidListenerID)
	{
		sceneManager.SceneLoadEvent.RemoveListener(m_sceneLoadListener);
		m_sceneLoadListener = NLS::InvalidListenerID;
	}
	if (auto* scene = sceneManager.GetCurrentScene();
		scene && m_sceneComponentAddedListener != NLS::InvalidListenerID)
	{
		scene->ComponentAddedEvent.RemoveListener(m_sceneComponentAddedListener);
		m_sceneComponentAddedListener = NLS::InvalidListenerID;
	}
	// Drain the job pool before the rendering threads unregister so no
	// background continuation can outlive the thread it submits to.
	if (m_jobSystemLifetime.ownsJobSystem)
		NLS::Base::DrainAcceptedJobs([]
		{
			(void)NLS::Render::RenderingThreadSystem::PumpGameThreadTasks(64u);
		});
	ShutdownThreadedRendering();
		if (!NLS::Render::RenderingThreadSystem::HasRenderingThreadOwners())
		NLS::Base::ShutdownGlobalTaskGraph();
	ShutdownJobSystemIfOwned();
	// Release UI texture registrations while the driver/services are still
	// alive; the resolver's texture views must not outlive them.
	NLS::UI::ClearUIDocumentResourceResolver();

	runtimePrewarmedMaterials.clear();
	meshManager.UnloadResources();
	textureManager.UnloadResources();
	shaderManager.UnloadResources();
	materialManager.UnloadResources();
    ServiceLocator::Remove<NLS::Engine::AssetLoadService>();
    ServiceLocator::Remove<NLS::Engine::RuntimeAssetDatabase>();
    if (runtimeAssetDatabase)
        runtimeAssetDatabase->Deactivate();
    ServiceLocator::Remove<ResourceLifetimeRegistry>();
}

void Game::Context::ShutdownThreadedRendering()
{
	if (driver != nullptr)
	{
		NLS::Engine::SceneRenderStoreRegistry::ReleaseAll();
		driver->ShutdownThreadedRendering();
	}
}

void Game::Context::StartJobSystemFromRenderingBudget()
{
	if (m_jobSystemLifetime.ownsJobSystem)
		return;

	const auto budget = NLS::Base::ResolveExecutionPoolBudget(std::thread::hardware_concurrency());
	NLS::Base::JobSystemConfig config;
	config.workerCount = driver != nullptr ? driver->GetBudgetedJobsForegroundWorkerCount() : budget.jobsForegroundWorkerCount;
	config.backgroundWorkerCount = driver != nullptr ? driver->GetBudgetedJobsBackgroundWorkerCount() : budget.jobsBackgroundWorkerCount;
	if (config.workerCount == 0u)
	{
		NLS_LOG_WARNING(
			"Game jobs: the rendering budget reported no foreground job workers; "
			"background artifact loads will run inline.");
		return;
	}

	m_jobSystemLifetime.ownsJobSystem = NLS::Base::TryInitializeJobSystem(config);
	NLS_LOG_INFO(
		"Game jobs: foregroundWorkers=" +
		std::to_string(NLS::Base::GetJobWorkerCount()) +
		" backgroundWorkers=" +
		std::to_string(NLS::Base::GetBackgroundJobWorkerCount()) +
		" requestedForegroundWorkers=" +
		std::to_string(config.workerCount) +
		" requestedBackgroundWorkers=" +
		std::to_string(config.backgroundWorkerCount) +
		" ownsJobSystem=" +
		(m_jobSystemLifetime.ownsJobSystem ? "true" : "false"));
}

void Game::Context::ShutdownJobSystemIfOwned()
{
	m_jobSystemLifetime.Shutdown();
}

Game::Context::JobSystemLifetime::~JobSystemLifetime()
{
	Shutdown();
}

void Game::Context::JobSystemLifetime::Shutdown()
{
	if (!ownsJobSystem)
		return;

		if (!NLS::Render::RenderingThreadSystem::HasRenderingThreadOwners())
		NLS::Base::ShutdownGlobalTaskGraph();
	ownsJobSystem = false;
	NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
}
