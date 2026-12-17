#include "Windowing/Window.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include <filesystem>
#include "Utils/PathParser.h"
#include "Core/Utils/String.h"
#include "Core/Application.h"
#include "Core/EditorSplashScreen.h"
#include "Plugins/ApplicationPlugins.h"
#include "Plugins/SourcePluginRegistry.h"
#include "Platform/Process/Process.h"
#include "Core/EditorLaunchArgs.h"
#include "Core/EditorLogDirectory.h"
#include "Assets/ArtifactGarbageCollector.h"
#include "Assets/AssetImportWorkerPool.h"
#include "Assets/EditorStartupAssetPreimport.h"
#include "Debug/Logger.h"
#ifdef _WIN32
#include "Windowing/Backends/Win32/Win32Window.h"
#endif
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Rendering/Context/RenderingThreadSystem.h"
#include <chrono>
#include <cstdio>
#include <exception>
#include <optional>
#include <string_view>
using namespace NLS;
using namespace NLS::Plugins;
using namespace NLS::Editor;

int main(int argc, char** argv);
static bool TryRun(const std::string& projectPath, const std::string& projectName,
                  std::optional<Render::EGraphicsBackend> backendOverride,
                  const std::optional<Render::RenderDocSettings>& renderDocOverride,
                  const std::optional<Render::EngineDiagnosticsSettings>& diagnosticsOverride,
                  StartupResourcePipeline startupResourcePipeline,
                  bool dx12DebugLayer,
                  std::chrono::steady_clock::time_point launchBegin);

namespace
{
	struct LoggerShutdownGuard
	{
		~LoggerShutdownGuard() { NLS::Debug::Logger::Shutdown(); }
	};
	std::filesystem::path ResolveLaunchPathArgument(
		const std::filesystem::path& launchWorkingDirectory,
		const std::string& argument)
	{
		std::filesystem::path path(argument);
		if (path.is_relative())
			path = launchWorkingDirectory / path;

		std::error_code error;
		const auto canonicalPath = std::filesystem::weakly_canonical(path, error);
		return error ? path : canonicalPath;
	}
}

int main(int argc, char** argv)
{
	// Declare the process DPI aware before any window exists.
	//
	// Without this Windows virtualises the window size to logical units while the framebuffer stays
	// physical. ImGui is told the virtualised width, lays the dockspace out to it, and the renderer
	// then presents the framebuffer-sized region: everything past the physical width is laid out but
	// never shown. On a 1.5 scaled display that cut off the right-hand dock.
	//
	// The chain itself (per-monitor v2 -> v1 -> system-aware -> SetProcessDPIAware) lives in
	// NLS::Platform::DeclareDpiAwareness so the Editor, Game and Launcher cannot drift apart.
	// This used to be ~40 lines of GetProcAddress duplicated here.
    for (int index = 1; index < argc; ++index)
    {
        const std::string_view argument(argv[index]);
        constexpr std::string_view workerPrefix = "--asset-import-worker=";
        if (argument.starts_with(workerPrefix))
            return NLS::Editor::RunAssetImportWorkerLoop(std::string(argument.substr(workerPrefix.size())));
        if (argument == "--asset-import-worker")
            return NLS::Editor::RunAssetImportWorkerLoop({});
    }
#ifdef _WIN32
	const NLS::Platform::DpiAwareness dpiAwareness =
		NLS::Platform::DeclareDpiAwareness(
			NLS::Platform::DpiAwareness::PerMonitorAware);
#endif
	LoggerShutdownGuard loggerShutdown;
		const Render::ScopedGameThread gameThread;
	const auto launchBegin = std::chrono::steady_clock::now();
	const auto launchWorkingDirectory = std::filesystem::current_path();
	// argv[0] can be a bare file name. Resolve it first: current_path("") throws and aborts startup.
	std::string workingDirectoryError;
	{
		const auto executable = std::filesystem::absolute(argv[0]);
		const auto executableDirectory = executable.parent_path();
		if (!executableDirectory.empty())
		{
			std::error_code error;
			std::filesystem::current_path(executableDirectory, error);
			if (error)
				workingDirectoryError = error.message();
		}
	}

	bool ready = false;
	std::string projectPath;
	std::string projectName;

	const auto launchArgs = ParseEditorArgs(argc, argv);
	if (launchArgs.hasError)
		return EXIT_FAILURE;
	if (launchArgs.showHelp)
	{
		PrintUsage(argv[0]);
		return EXIT_SUCCESS;
	}

	if (launchArgs.projectPathArgument.has_value())
	{
		std::filesystem::path projPath = ResolveLaunchPathArgument(launchWorkingDirectory, launchArgs.projectPathArgument.value());
		std::string projFile;

		if (NLS::Core::FilesystemQuery::IsDirectory(projPath).value)
		{
			// Directory provided - look for .nullus file inside
			for (const auto& entry : std::filesystem::directory_iterator(projPath))
			{
				if (entry.is_regular_file() && entry.path().extension() == ".nullus")
				{
					projFile = entry.path().string();
					break;
				}
			}
			if (projFile.empty())
				projFile = projPath.string();
		}
		else if (projPath.extension() == ".nullus")
		{
			projFile = projPath.string();
		}

		if (!projFile.empty())
		{
			ready = true;
			projectPath = std::filesystem::path(projFile).parent_path().string();
			projectName = Utils::PathParser::GetElementName(projFile);
			if (projectName.ends_with(".nullus"))
				projectName.erase(projectName.size() - 7);
		}
	}

	if (!ready)
	{
		std::fprintf(stderr, "No project specified. Launch Editor through Launcher.exe or provide a project path as argument.\n");
		return EXIT_FAILURE;
	}

	// The file handler starts out with a path relative to the working directory, so the first
	// startup records must be redirected to the project before any of them is written.
	std::string logDirectoryError;
	if (!InitializeProjectLogDirectory(projectPath, &logDirectoryError))
		NLS_LOG_WARNING(logDirectoryError);
	if (!workingDirectoryError.empty())
		NLS_LOG_WARNING("Unable to set the editor working directory: " + workingDirectoryError);
#ifdef _WIN32
	// Report the EFFECTIVE value, not whether the request "succeeded": a manifest or an earlier
	// declaration can win, and a silently downgraded level still leaves ImGui laying the dockspace
	// out to a width the renderer never presents.
	NLS_LOG_INFO(std::string("DPI awareness declaration: ") + DescribeDpiAwareness(dpiAwareness));
#endif

	if (launchArgs.collectArtifactsGcOnly)
	{
		const auto libraryPath = std::filesystem::path(projectPath) / "Library";
		auto minimumAge = std::chrono::hours {24};
		if (const auto* minimumAgeEnv = std::getenv("NLS_ARTIFACT_GC_MIN_AGE_HOURS");
			minimumAgeEnv && *minimumAgeEnv)
		{
			try
			{
				minimumAge = std::chrono::hours {std::stoll(minimumAgeEnv)};
			}
			catch (...)
			{
			}
		}
		const auto report = NLS::Core::CollectOrphanedArtifacts(
			libraryPath / "Artifacts",
			libraryPath / "ArtifactDB",
			minimumAge,
			launchArgs.artifactsGcDryRun);
		if (!report.error.empty())
		{
			std::fprintf(stderr, "Artifact GC failed: %s\n", report.error.c_str());
			return EXIT_FAILURE;
		}
		std::printf(
			"Artifact GC (%s): scanned=%zu referenced=%zu %s=%zu skippedYoung=%zu freedBytes=%llu\n",
			launchArgs.artifactsGcDryRun ? "dry-run" : "collect",
			report.scannedFiles,
			report.referencedFiles,
			launchArgs.artifactsGcDryRun ? "wouldDelete" : "deleted",
			report.deletedFiles,
			report.skippedYoungFiles,
			static_cast<unsigned long long>(report.freedBytes));
		return EXIT_SUCCESS;
	}

	if (launchArgs.prewarmAssetsOnly)
	{
		NLS::Editor::StartupAssetPreimportOptions preimportOptions;
		preimportOptions.projectRoot = projectPath;
		preimportOptions.forceReimport = true;
		const auto preimport = NLS::Editor::RunBlockingStartupAssetPreimport(
			preimportOptions,
			[](const NLS::Editor::ImportProgressEvent& event)
			{
				const auto label = NLS::Editor::FormatStartupAssetPreimportProgressLabel(event);
				std::printf("%s\n", label.c_str());
			});
		if (preimport.succeeded && !preimport.hadRunningJobsAfterCompletion)
		{
			std::printf(
				"Asset prewarm completed: %zu imported / %zu planned.\n",
				preimport.importedAssetCount,
				preimport.plannedAssetCount);
			return EXIT_SUCCESS;
		}

		std::fprintf(
			stderr,
			"Asset prewarm failed: %zu imported / %zu planned.\n",
			preimport.importedAssetCount,
			preimport.plannedAssetCount);
		for (const auto& diagnostic : preimport.diagnostics)
		{
			std::fprintf(
				stderr,
				"  %s: %s (%s)\n",
				diagnostic.code.c_str(),
				diagnostic.message.c_str(),
				diagnostic.path.generic_string().c_str());
		}
		return EXIT_FAILURE;
	}

	const bool ran = TryRun(
		projectPath,
		projectName,
		launchArgs.backendOverride,
		launchArgs.hasRenderDocOverride
			? std::optional<Render::RenderDocSettings>(launchArgs.renderDocSettings)
			: std::nullopt,
		launchArgs.hasDiagnosticsOverride
			? std::optional<Render::EngineDiagnosticsSettings>(launchArgs.diagnosticsSettings)
			: std::nullopt,
		launchArgs.startupResourcePipeline,
		launchArgs.dx12DebugLayer,
		launchBegin);
	return ran ? EXIT_SUCCESS : EXIT_FAILURE;
}

static bool TryRun(const std::string& projectPath, const std::string& projectName,
                   std::optional<Render::EGraphicsBackend> backendOverride,
                   const std::optional<Render::RenderDocSettings>& renderDocOverride,
                   const std::optional<Render::EngineDiagnosticsSettings>& diagnosticsOverride,
                   const StartupResourcePipeline startupResourcePipeline,
                   const bool dx12DebugLayer,
                   const std::chrono::steady_clock::time_point launchBegin)
{
	auto errorEvent =
		[](NLS::EDeviceError, std::string errMsg)
		{
			errMsg = "Nullus editor runtime startup failed.\r\n" + errMsg;
			NLS_LOG_ERROR(errMsg);
		};

    std::unique_ptr<ApplicationPlugins> plugins;
    std::unique_ptr<Application> app;
    const char* splashDisabledValue = std::getenv("NLS_EDITOR_DISABLE_SPLASH");
    const bool splashDisabledEnv = splashDisabledValue != nullptr &&
        std::string_view(splashDisabledValue) == "1";
    std::unique_ptr<EditorSplashScreen> splash;
    if (!diagnosticsOverride.has_value() && !splashDisabledEnv)
    {
        splash = std::make_unique<EditorSplashScreen>(true);
        NLS_LOG_INFO(
            "[Startup] SplashVisible elapsedMs=" +
            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - launchBegin).count()));
    }

	try
	{
        plugins = std::make_unique<ApplicationPlugins>(
            NLS::Core::HostKind::Editor, projectPath, NLS::Platform::ResolveInstallResourceRoots().installRoot / "Plugins", false,
            NLS::Plugins::RegisterCompiledSourcePlugins);
        auto currentProject=projectPath, currentName=projectName;
        for (;;)
        {
        if (splash != nullptr && !splash->IsVisible())
            splash->Show();
		auto listenerId = NLS::Context::Device::ErrorEvent += errorEvent;
		app = std::make_unique<Application>(
			currentProject,
			currentName,
			backendOverride,
			renderDocOverride,
			diagnosticsOverride,
			startupResourcePipeline,
			dx12DebugLayer,
			launchBegin);
		if (app->DidShowEditorWindow())
		{
			NLS_LOG_INFO(
				"[Startup] EditorWindowShown elapsedMs=" +
				std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::steady_clock::now() - launchBegin).count()));
		}
		NLS::Context::Device::ErrorEvent -= listenerId;
		app->Run();
        const bool succeeded=app->DidRunSuccessfully();
        const auto next=plugins->Manager().PendingProjectRoot();
        if (next.empty()) return succeeded;
        bool restart=plugins->Manager().ProjectSwitchNeedsRestart();
        if (Core::ServiceLocator::Contains<Engine::AssetLoadService>())
        {
            std::string reason;
            if (!Core::ServiceLocator::Get<Engine::AssetLoadService>().TryCloseForReload(reason))
            {
                NLS_LOG_INFO("[Plugin] Project switch requires a fresh asset session: " + reason);
                restart = true;
            }
        }
        // Destroy every old project object while retaining the process host.
        // Its close hook drains plugin scopes before the old Context dies.
        app.reset();
        if (!restart && plugins->CompleteProjectSwitch())
        {
            currentProject=next.string(); currentName=next.filename().string();
            for (const auto& file : std::filesystem::directory_iterator(next))
                if (file.is_regular_file() && file.path().extension()==".nullus") { currentName=file.path().stem().string(); break; }
            NLS_LOG_INFO("[Plugin] Project session reinitialized in the current process: "+currentProject);
            continue;
        }
        if (!restart) NLS_LOG_INFO("Project could not be drained for reuse: "+plugins->Manager().LastError());
        const auto launched=NLS::Platform::Launch(NLS::Platform::GetCurrentExecutablePath(),{next.string()});
        if (!launched.success) NLS_LOG_ERROR("Cannot restart into target project: "+launched.errorMessage);
        return launched.success;
        }
	}
	catch (const std::exception& e)
	{
		NLS_LOG_ERROR("Editor runtime failed: " + std::string(e.what()));
		std::fprintf(stderr, "[TryRun] std::exception: %s\n", e.what());
		return false;
	}
	catch (...)
	{
		std::fprintf(stderr, "[TryRun] unknown exception\n");
		return false;
	}

	return false;
}
