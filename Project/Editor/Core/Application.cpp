#include <Time/Clock.h>
#include "Core/Filesystem/FileSystemQuery.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <utility>

#include <Profiling/Profiler.h>
#include <Jobs/JobSystem.h>

#include "Core/ApplicationIdleFramePolicy.h"
#include "Core/Application.h"
#include "Core/Modules/TaskGraphExtensionScheduler.h"
#include "Core/Modules/ModuleServices.h"
#include "Plugins/PluginManager.h"
#include "Scripting/ManagedScriptDebugSession.h"
#include "Core/EditorActions.h"
#include "Core/EditorSplashScreen.h"
#include "Core/ResizeRefreshPolicy.h"
#include "Core/StartupSceneReadyGate.h"
#include "Assets/AssetBrowserPresentation.h"
#include "Assets/AssetImportWorkerPool.h"
#include "Assets/EditorStartupAssetPreimport.h"
#include "Rendering/BaseSceneRenderer.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Settings/EditorSettings.h"
#include <Settings/ProjectLaunchOptions.h>
#include "Windowing/Inputs/EMouseButton.h"
#include "Windowing/Inputs/EMouseButtonState.h"
#include "Assembly.h"
#include "Core/AssemblyCore.h"
#include "AssemblyMath.h"
#include "AssemblyEngine.h"
#include "AssemblyPlatform.h"
#include "AssemblyRender.h"
namespace NLS::Editor
{
namespace
{
constexpr auto kStartupSceneRendererResourceProgressLogInterval = std::chrono::seconds(1);
constexpr auto kStartupSceneRendererResourceProgressDialogInterval = std::chrono::milliseconds(250);
constexpr float kEditorCameraPerformanceFixedDeltaSeconds = 1.0f / 60.0f;

class ScopedBoolFlag final
{
public:
    explicit ScopedBoolFlag(bool& flag)
        : m_flag(flag)
    {
        m_flag = true;
    }

    ~ScopedBoolFlag()
    {
        m_flag = false;
    }

    ScopedBoolFlag(const ScopedBoolFlag&) = delete;
    ScopedBoolFlag& operator=(const ScopedBoolFlag&) = delete;

private:
    bool& m_flag;
};

bool IsResizeCursor(const Cursor::ECursorShape cursor)
{
    return cursor == Cursor::ECursorShape::HRESIZE || cursor == Cursor::ECursorShape::VRESIZE;
}

NLS::Editor::StartupSceneRendererResourcePendingCounts GetStartupSceneRendererResourcePendingCounts(
    const bool includeAllStates)
{
    const auto snapshot = includeAllStates
        ? NLS::Editor::GetAllRendererResourceResolutionReadinessSnapshot()
        : NLS::Editor::GetSceneLoadRendererResourceReadinessSnapshot();
    NLS::Editor::StartupSceneRendererResourcePendingCounts counts;
    counts.taskCount = snapshot.pendingTaskCount;
    counts.textureLoadCount = snapshot.pendingTextureLoadCount;
    counts.activeStateCount = snapshot.activeStateCount;
    return counts;
}
}

std::string FormatStartupSceneRendererResourceDegradedOpenDiagnostic(
    const StartupSceneRendererResourceWaitResult& result)
{
    const char* reason = result.timeoutReason == StartupSceneRendererResourceTimeoutReason::Stalled
        ? "stalled"
        : "hard-limit";
    return
        "[Startup] WaitForStartupSceneRendererResources status=degraded-open failOpen=true "
        "reason=" + std::string(reason) + " elapsedMs=" + std::to_string(result.elapsed.count()) +
        " frames=" + std::to_string(result.frameCount) +
        " pendingTasks=" + std::to_string(result.pendingCounts.taskCount) +
        " pendingTextureLoads=" + std::to_string(result.pendingCounts.textureLoadCount) +
        " activeStates=" + std::to_string(result.pendingCounts.activeStateCount);
}

Application::Application(const std::string& p_projectPath, const std::string& p_projectName,
    std::optional<Render::EGraphicsBackend> p_backendOverride,
    std::optional<Render::RenderDocSettings> p_renderDocOverride,
    std::optional<Render::EngineDiagnosticsSettings> p_diagnosticsOverride,
    const StartupResourcePipeline p_startupResourcePipeline,
    const bool p_dx12DebugLayer,
    const std::chrono::steady_clock::time_point p_launchBegin)
    : m_context(p_projectPath, p_projectName, p_backendOverride, p_renderDocOverride,
        p_diagnosticsOverride, p_dx12DebugLayer),
      m_launchBegin(p_launchBegin)
{
    const auto applicationStartupBegin = std::chrono::steady_clock::now();
    m_validationRun = p_diagnosticsOverride.has_value();
    // The startup scene loads before the editor window shows. Progressive pipelines queue
    // renderer resources for the startup frame pump; validation traces keep the synchronous
    // prewarm so their first deterministic frame observes settled resources.
    const bool progressiveStartupResources =
        p_startupResourcePipeline != StartupResourcePipeline::Legacy &&
        !p_diagnosticsOverride.has_value();
    const auto mode = p_startupResourcePipeline == StartupResourcePipeline::Legacy
        ? StartupResourcePrewarmMode::Legacy
        : p_startupResourcePipeline == StartupResourcePipeline::Pipelined
            ? StartupResourcePrewarmMode::Pipelined
            : StartupResourcePrewarmMode::Async;
    m_context.SetStartupResourcePrewarmMode(mode);
    NLS::Core::InstallTaskGraphExtensionScheduler();
    // Ordinary projects compile C# asynchronously. A startup plugin needs that
    // same build to be activated before PostEngine/import callbacks can run.
    bool needsManagedPlugins = false;
    if (NLS::Core::ServiceLocator::Contains<NLS::Plugins::PluginManager>())
        for (const auto& plugin : NLS::Core::ServiceLocator::Get<NLS::Plugins::PluginManager>().Active())
            for (const auto& module : plugin.modules)
                needsManagedPlugins |= module.scriptBackend == "CSharp" &&
                    (module.descriptor.hosts & static_cast<uint32_t>(NLS::Core::HostKind::Editor)) &&
                    module.descriptor.phase <= NLS::Core::LoadingPhase::PostEditor;
    if (needsManagedPlugins)
    {
        auto* managed = m_context.managedScriptDebugSession.get();
        if (!managed) throw std::runtime_error("C# startup plugins require an available managed build service");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
        while (managed->HasPendingBuild())
        {
            managed->Poll();
            if (!managed->HasPendingBuild()) break;
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error("Timed out preparing C# startup plugins; see the managed build diagnostics");
            m_context.PresentStartupProgressFrame("Preparing C# plugins", 0.89f);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!managed->GetLastStatus().Succeeded() || managed->GetLastBuild().assembly.empty())
            throw std::runtime_error("C# startup plugin preparation failed: " + managed->GetLastStatus().message);
    }
    NLS::Core::AdvanceHostPhase(NLS::Core::LoadingPhase::PostEngine);
    NLS_LOG_INFO(std::string("[Startup] StartupResourcePipeline mode=") +
        (mode == StartupResourcePrewarmMode::Legacy ? "legacy" :
            mode == StartupResourcePrewarmMode::Pipelined ? "pipelined" : "async"));
    m_context.PresentStartupProgressFrame("Importing project assets", 0.90f);
    NLS::Editor::StartupAssetPreimportOptions startupPreimportOptions;
    startupPreimportOptions.projectRoot = std::filesystem::path(m_context.projectPath);
    startupPreimportOptions.residentPrefabPreviewRegistry = m_context.residentPrefabPreviewRegistry;
    startupPreimportOptions.cancelFlag = &m_startupImportCancel;
    // Startup import is synchronous by default: changed assets are imported before the
    // editor/scene becomes usable. The degraded background mode remains available on opt-in.
    const auto* backgroundEnv = std::getenv("NLS_STARTUP_IMPORT_BACKGROUND");
    const bool runImportInBackground =
        backgroundEnv && std::string_view(backgroundEnv) == "1";
    bool refreshBrowserDatabase = true;
    if (runImportInBackground)
    {
        StartBackgroundStartupImport(startupPreimportOptions);
    }
    else
    {
        const auto startupPreimport = NLS::Editor::RunBlockingStartupAssetPreimport(
            startupPreimportOptions,
            [this](const NLS::Editor::ImportProgressEvent& event)
            {
                const float progress =
                    0.90f + static_cast<float>(event.normalizedProgress) * 0.05f;
                m_context.PresentStartupProgressFrame(
                    NLS::Editor::FormatStartupAssetPreimportProgressLabel(event),
                    progress);
            },
            &m_context.GetStartupAssetPreimportCacheAnalysisTask());
        HandleStartupImportFinished(startupPreimport);
        refreshBrowserDatabase = !startupPreimport.succeeded || !startupPreimport.usedCache || startupPreimport.hadRunningJobsAfterCompletion;
    }

    auto startupStepBegin = std::chrono::steady_clock::now();
    auto logStartupStep =
        [&startupStepBegin](const char* step)
        {
            const auto now = std::chrono::steady_clock::now();
            NLS_LOG_INFO(
                std::string("[Startup] Application step ") +
                step +
                " elapsedMs=" +
                std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now - startupStepBegin).count()));
            startupStepBegin = now;
        };

    const auto elapsedSinceLaunchMs = [this, &applicationStartupBegin]()
    {
        const auto basis = m_launchBegin.time_since_epoch().count() != 0
            ? m_launchBegin
            : applicationStartupBegin;
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - basis).count();
    };

    m_editor = std::make_unique<Editor>(m_context, progressiveStartupResources);
    logStartupStep("EditorConstruction");
    if (const auto* splash = EditorSplashScreen::Instance();
        splash != nullptr && splash->ShownAt().time_since_epoch().count() != 0)
    {
        const auto splashBasis = m_launchBegin.time_since_epoch().count() != 0
            ? m_launchBegin
            : applicationStartupBegin;
        NLS_LOG_INFO("[Startup] SplashVisible elapsedMs=" + std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                splash->ShownAt() - splashBasis).count()));
    }
    NLS_LOG_INFO("[Startup] SceneLoaded elapsedMs=" + std::to_string(elapsedSinceLaunchMs()));
    auto [startupEngineAssetsWatcher, startupProjectAssetsWatcher] = m_context.TakeStartupAssetWatchers();
    m_editor->AdoptStartupAssetWatchers(
        std::move(startupEngineAssetsWatcher),
        std::move(startupProjectAssetsWatcher));
    logStartupStep("AdoptStartupAssetWatchers");

    const auto tickWhileResizing = [this]()
    {
        if (!IsRunning())
            return;

        const bool nativeResizeInProgress =
            m_context.window != nullptr && m_context.window->IsNativeResizeInProgress();
        if (nativeResizeInProgress)
        {
            const auto framebufferSize = m_context.window->GetFramebufferSize();
            const auto now = std::chrono::steady_clock::now();
            if (m_hasLastNativeResizeTickSize &&
                !ShouldRefreshNativeResizeFrame(
                    m_lastNativeResizeTickSize.x != framebufferSize.x ||
                        m_lastNativeResizeTickSize.y != framebufferSize.y,
                    now - m_lastEditorFrameCompletedTime))
            {
                return;
            }

            m_lastNativeResizeTickSize = framebufferSize;
            m_hasLastNativeResizeTickSize = true;
        }
        else
        {
            m_hasLastNativeResizeTickSize = false;
        }

        if (!ShouldTickResizeImmediately(
            nativeResizeInProgress,
            m_isTicking,
            m_isPollingEvents,
            m_isResizeTicking))
        {
            QueueResizeTick();
            return;
        }

        TickResizeFrame();
    };

    const auto handleResizeEvent = [this, tickWhileResizing]() noexcept
    {
        if (m_resizeCallbackException != nullptr)
            return;
        try
        {
            tickWhileResizing();
        }
        catch (...)
        {
            // Win32 callbacks cannot unwind C++ exceptions through the OS.
            m_resizeCallbackException = std::current_exception();
            m_pendingResizeTick = false;
        }
    };

    m_context.window->RefreshEvent.AddListener([handleResizeEvent]()
    {
        handleResizeEvent();
    });
    m_context.window->ResizeEvent.AddListener([handleResizeEvent](uint16_t, uint16_t)
    {
        handleResizeEvent();
    });
    m_context.window->FramebufferResizeEvent.AddListener([handleResizeEvent](uint16_t, uint16_t)
    {
        handleResizeEvent();
    });

    const auto runStartupWatcherPreimport = [this](const std::string& label, const float baseProgress)
    {
        m_context.PresentStartupProgressFrame(label, baseProgress);
        const auto imported = m_editor->RunStartupWatcherPreimport(
            [this, baseProgress](const NLS::Editor::ImportProgressEvent& event)
            {
                const float progress =
                    baseProgress + static_cast<float>(event.normalizedProgress) * 0.01f;
                m_context.PresentStartupProgressFrame(
                    NLS::Editor::FormatStartupAssetPreimportProgressLabel(event),
                    progress);
            });
        if (!imported.succeeded)
        {
            throw std::runtime_error(
                "Startup watcher asset preimport failed; editor UI will not open until changed assets are imported.");
        }
        return imported;
    };

    if (IsStartupImportRunning())
    {
        NLS_LOG_INFO("[Startup] Startup asset import still running in background; deferring startup watcher changes to the editor loop.");
        m_editor->OpenStartupWatcherPreimportGateDeferred();
        logStartupStep("RunStartupWatcherPreimportDeferred");
    }
    else
    {
        const auto startupWatcherPreimport = runStartupWatcherPreimport("Importing startup asset changes", 0.94f);
        logStartupStep("RunStartupWatcherPreimport");
        if (startupWatcherPreimport.requiresRuntimeAssetRefresh)
        {
            refreshBrowserDatabase = true;
            m_context.RefreshRuntimeAssetDatabaseFromArtifactDB();
            if (m_context.IsSceneRenderingAvailable())
                NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(m_context.shaderManager, false);
            logStartupStep("RefreshRuntimeAssetsAfterWatcherPreimport");
        }
    }
    if (refreshBrowserDatabase)
        m_editor->RefreshProjectAssetBrowser();
    logStartupStep("RefreshProjectAssetBrowser");
    if (m_context.IsSceneRenderingAvailable())
        NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(m_context.shaderManager, false);
    logStartupStep("PreloadSceneFallbackShaderBeforeFirstFrame");
    m_editor->LogNextUpdateStages();
    m_logNextEditorFrameStages = true;
    RunEditorFrame(0.0f);
    logStartupStep("FirstEditorFrame");
    if (IsStartupImportRunning())
    {
        NLS_LOG_INFO("[Startup] Startup asset import still running in background; final watcher gate deferred to the editor loop.");
        logStartupStep("CompleteStartupWatcherPreimportGateDeferred");
    }
    else
    {
        m_context.PresentStartupProgressFrame("Importing final startup asset changes", 0.97f);
        const auto finalStartupWatcherImport = m_editor->CompleteStartupWatcherPreimportGate(
            [this](const NLS::Editor::ImportProgressEvent& event)
            {
                const float progress =
                    0.97f + static_cast<float>(event.normalizedProgress) * 0.01f;
                m_context.PresentStartupProgressFrame(
                NLS::Editor::FormatStartupAssetPreimportProgressLabel(event),
                progress);
            });
        logStartupStep("CompleteStartupWatcherPreimportGate");
        if (!finalStartupWatcherImport.succeeded)
        {
            throw std::runtime_error(
                "Final startup watcher asset preimport failed; editor UI will not open until changed assets are imported.");
        }
        if (finalStartupWatcherImport.requiresRuntimeAssetRefresh)
        {
            m_context.RefreshRuntimeAssetDatabaseFromArtifactDB();
            if (m_context.IsSceneRenderingAvailable())
                NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(m_context.shaderManager);
            logStartupStep("RefreshRuntimeAssetsAfterFinalWatcherImport");
        }
    }
    const auto finalizationStatus = FinalizeStartupSceneBeforeWindow(
        [this, &logStartupStep]()
        {
            if (!WaitForStartupSceneRendererResources())
            {
                logStartupStep("WaitForStartupSceneRendererResourcesCancelled");
                return false;
            }
            logStartupStep("WaitForStartupSceneRendererResources");
            return true;
        },
        [this, &logStartupStep]()
        {
            m_context.PresentStartupProgressFrame("Finalizing startup scene", 0.995f);
            RunEditorFrame(0.0f);
            logStartupStep("FinalStartupSceneReadyFrame");
        },
        [this]()
        {
            const bool drained =
                m_context.driver == nullptr ||
                NLS::Render::DriverRendererAccess::TryDrainThreadedRendering(
                    *m_context.driver,
                    true,
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        ResolveStartupSceneRendererResourceHardTimeout(
                            NLS::Base::GetBackgroundJobWorkerCount())));
            if (drained)
                NLS_LOG_INFO("[Startup] FinalStartupSceneReadyFrame submission drain complete");
            return drained;
        },
        [this, &logStartupStep]()
        {
            if (!WaitForStartupSceneRendererResources())
            {
                logStartupStep("StabilizeFinalStartupSceneReadyFrameCancelled");
                return false;
            }
            logStartupStep("StabilizeFinalStartupSceneReadyFrame");
            return true;
        },
        [this, &logStartupStep]()
        {
            if (m_context.driver != nullptr)
            {
                if (const auto device =
                        NLS::Render::DriverRendererAccess::GetExplicitDevice(*m_context.driver);
                    device != nullptr && device->HasPendingInitialUploads())
                {
                    const size_t failedBatches = device->WaitForInitialUploads();
                    if (failedBatches > 0u)
                    {
                        NLS_LOG_WARNING(
                            "[Startup] Initial upload batches failed during final drain: " +
                            std::to_string(failedBatches));
                    }
                }
            }
            const bool completed =
                m_context.driver == nullptr ||
                NLS::Render::DriverRendererAccess::TryWaitForSubmittedGpuWork(*m_context.driver);
            if (completed)
            {
                NLS_LOG_INFO("[Startup] FinalStartupSceneReadyFrame drain complete");
                logStartupStep("DrainFinalStartupSceneReadyFrame");
            }
            return completed;
        });
    if (finalizationStatus == StartupSceneFinalizationStatus::Cancelled)
        return;
    if (finalizationStatus == StartupSceneFinalizationStatus::SubmissionDrainFailed)
    {
        throw std::runtime_error(
            "[Startup] FinalStartupSceneReadyFrame drain failed during submission; editor window remains hidden");
    }
    if (finalizationStatus == StartupSceneFinalizationStatus::GpuWaitFailed)
    {
        throw std::runtime_error(
            "[Startup] FinalStartupSceneReadyFrame final drain failed; editor window remains hidden");
    }

    if (m_context.driver != nullptr &&
        Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver) == 0u)
    {
        NLS_LOG_INFO("[Startup] Waiting for the first successful editor presentation");
        m_context.PresentStartupProgressFrame("Starting editor rendering", 0.995f);
        const auto firstPresentationDeadline = std::chrono::steady_clock::now() +
            ResolveStartupSceneRendererResourceHardTimeout(NLS::Base::GetBackgroundJobWorkerCount());
        while (Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver) == 0u &&
            IsRunning() && std::chrono::steady_clock::now() < firstPresentationDeadline)
        {
            if (m_context.device != nullptr)
                m_context.device->PollEvents();
            RethrowResizeCallbackException();
            if (!IsRunning())
                return;

            RunEditorFrame(0.0f);
            FlushDeferredResizeTick();
            (void)Render::DriverRendererAccess::TryWaitForSubmittedGpuWork(*m_context.driver);
            if (Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver) == 0u)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        if (Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver) == 0u)
        {
            if (!IsRunning())
                return;
            throw std::runtime_error(
                "Editor startup did not produce a successful presentation; the editor window remains hidden.");
        }
        NLS_LOG_INFO("[Startup] First successful editor presentation completed");
    }

    m_context.PresentStartupProgressFrame("Opening editor", 1.0f);
    NLS_LOG_INFO("[Startup] CompleteStartupProgress begin");
    m_context.CompleteStartupProgress();
    m_editorWindowShown = true;
    m_context.MarkEditorWindowShown();
    NLS_LOG_INFO("[Startup] WindowCreated elapsedMs=" + std::to_string(elapsedSinceLaunchMs()));
    if (EditorSplashScreen::Instance() != nullptr)
        NLS_LOG_INFO("[Startup] SplashHidden elapsedMs=" + std::to_string(elapsedSinceLaunchMs()));
    NLS_LOG_INFO("[Startup] CompleteStartupProgress end");
    logStartupStep("CompleteStartupProgress");
}

Application::~Application()
{
    if (m_startupImportThread.joinable())
    {
        m_startupImportCancel.store(true, std::memory_order_relaxed);
        m_startupImportThread.join();
    }
    NLS::Editor::ShutdownAssetImportWorkerPool();
    // Panel/preview destructors still need the render and RHI lanes to retire work.
    m_editor.reset();
    NLS::Core::CloseHostModules();
    // Context drains accepted jobs while the named lanes are still registered,
    // then closes rendering, the global graph, and the application Jobs owner.
}

bool Application::DidShowEditorWindow() const
{
    return m_editorWindowShown &&
        m_context.window != nullptr &&
        m_context.window->IsVisible();
}

bool Application::DidRunSuccessfully() const
{
    return m_runSucceeded;
}

void Application::StartBackgroundStartupImport(
    const NLS::Editor::StartupAssetPreimportOptions& options)
{
    m_startupImportHandled = false;
    m_startupImportProgress.store(0.0, std::memory_order_relaxed);
    {
        std::lock_guard lock(m_startupImportLabelMutex);
        m_startupImportLabel = "Importing project assets";
    }
    m_context.SetWaitForStartupAssets([this]() { WaitForStartupImport(); });
    m_startupImportRunning.store(true, std::memory_order_release);
    m_startupImportThread = std::thread([this, options]()
    {
        auto result = NLS::Editor::RunBlockingStartupAssetPreimport(
            options,
            [this](const NLS::Editor::ImportProgressEvent& event)
            {
                m_startupImportProgress.store(event.normalizedProgress, std::memory_order_relaxed);
                std::lock_guard lock(m_startupImportLabelMutex);
                m_startupImportLabel =
                    NLS::Editor::FormatStartupAssetPreimportProgressLabel(event);
            },
            &m_context.GetStartupAssetPreimportCacheAnalysisTask());
        {
            std::lock_guard lock(m_startupImportResultMutex);
            m_startupImportResult = std::move(result);
        }
        m_startupImportRunning.store(false, std::memory_order_release);
    });
    NLS_LOG_INFO("[Startup] Startup asset import running in background; editor will open while it completes.");
}

void Application::PollStartupImportCompletion()
{
    if (!m_startupImportThread.joinable() || m_startupImportHandled)
        return;
    if (m_startupImportRunning.load(std::memory_order_acquire))
        return;

    m_startupImportThread.join();
    std::optional<NLS::Editor::StartupAssetPreimportResult> result;
    {
        std::lock_guard lock(m_startupImportResultMutex);
        result = std::move(m_startupImportResult);
        m_startupImportResult.reset();
    }
    m_startupImportHandled = true;
    m_context.SetWaitForStartupAssets(nullptr);
    if (result)
        HandleStartupImportFinished(*result);
}

void Application::WaitForStartupImport()
{
    if (!m_startupImportThread.joinable() || m_startupImportHandled)
        return;
    while (m_startupImportRunning.load(std::memory_order_acquire))
    {
        std::string label;
        {
            std::lock_guard lock(m_startupImportLabelMutex);
            label = m_startupImportLabel;
        }
        m_context.PresentStartupProgressFrame(
            label.empty() ? "Waiting for asset import to finish" : label,
            0.90f + static_cast<float>(m_startupImportProgress.load(std::memory_order_relaxed)) * 0.05f);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    PollStartupImportCompletion();
}

void Application::HandleStartupImportFinished(
    const NLS::Editor::StartupAssetPreimportResult& startupPreimport)
{
    if (m_startupImportCancel.load(std::memory_order_relaxed))
    {
        NLS_LOG_INFO("[Startup] Startup asset import cancelled during shutdown.");
        return;
    }
    const bool startupPreimportReady =
        startupPreimport.succeeded && !startupPreimport.hadRunningJobsAfterCompletion;
    if (!startupPreimportReady)
    {
        // Per-asset import failures no longer block the editor: failed assets stay
        // visible through diagnostics and can be retried later, while the rest of
        // the project remains inspectable.
        size_t errorDiagnosticCount = 0u;
        for (const auto& diagnostic : startupPreimport.diagnostics)
        {
            if (diagnostic.severity == NLS::Core::AssetDiagnosticSeverity::Error)
                ++errorDiagnosticCount;
        }
        NLS_LOG_ERROR(
            "Startup asset preimport failed: " +
            std::to_string(startupPreimport.importedAssetCount) +
            " imported / " +
            std::to_string(startupPreimport.plannedAssetCount) +
            " planned, " +
            std::to_string(errorDiagnosticCount) +
            " error diagnostic(s). Continuing so the project can be inspected in the editor.");
        for (const auto& diagnostic : startupPreimport.diagnostics)
        {
            if (diagnostic.severity != NLS::Core::AssetDiagnosticSeverity::Error)
                continue;
            NLS_LOG_ERROR(
                "Startup asset preimport diagnostic code=" +
                diagnostic.code +
                " path=" +
                diagnostic.path.generic_string() +
                " message=" +
                diagnostic.message);
        }
        if (startupPreimport.hadRunningJobsAfterCompletion)
            NLS_LOG_WARNING("Startup asset preimport returned with running jobs still active; continuing.");
    }
    else
    {
        NLS_LOG_INFO(
            "Startup asset preimport completed: " +
            std::to_string(startupPreimport.importedAssetCount) +
            " imported / " +
            std::to_string(startupPreimport.plannedAssetCount) +
            " planned, " +
            std::to_string(startupPreimport.importedShaderDependencyCount) +
            " built-in shader dependencies imported.");
    }
    // Built-in passes are imported before the project plan. Publish them before scene materials bind shaders.
    if (startupPreimport.importedAssetCount > 0u || startupPreimport.importedShaderDependencyCount > 0u)
    {
        m_context.RefreshRuntimeAssetDatabaseFromArtifactDB();
        if (m_context.IsSceneRenderingAvailable())
            NLS::Engine::BaseSceneRenderer::PreloadSceneFallbackShader(m_context.shaderManager, false);
    }
    if (m_editor != nullptr)
        m_editor->RefreshProjectAssetBrowser();
}

bool Application::WaitForStartupSceneRendererResources()
{
    if (IsStartupImportRunning())
    {
        // Assets are still importing in the background; open degraded and let
        // scene resources stream in as their imports complete.
        NLS::Editor::MarkSceneLoadRendererResourceResolutionDegradedOpen();
        NLS_LOG_WARNING("[Startup] WaitForStartupSceneRendererResources degraded-open: startup asset import still running (failOpen=true).");
        return true;
    }

    const auto initialPendingCounts = GetStartupSceneRendererResourcePendingCounts(m_validationRun);
    if (!HasPendingStartupSceneRendererResources(initialPendingCounts))
    {
        NLS_LOG_INFO(
            "[Startup] WaitForStartupSceneRendererResources skipped "
            "pendingTasks=0 pendingTextureLoads=0 activeStates=0");
        return true;
    }

    NLS_LOG_INFO(
        "[Startup] WaitForStartupSceneRendererResources begin pendingTasks=" +
        std::to_string(initialPendingCounts.taskCount) +
        " pendingTextureLoads=" +
        std::to_string(initialPendingCounts.textureLoadCount) +
        " activeStates=" +
        std::to_string(initialPendingCounts.activeStateCount));

    const auto result = WaitForStartupSceneRendererResourcesUntilReady(
        []() { return std::chrono::steady_clock::now(); },
        [this]() { return IsRunning(); },
        [this]() { return GetStartupSceneRendererResourcePendingCounts(m_validationRun); },
        [this]()
        {
            if (m_context.device != nullptr)
                m_context.device->PollEvents();
            RethrowResizeCallbackException();
            if (!IsRunning())
                return;
            if (!m_editor || !m_editor->TryPumpStartupDelayedActions())
                RunEditorFrame(0.0f);
            FlushDeferredResizeTick();
        },
        [this]()
        {
            m_context.PresentStartupProgressFrame("Preparing startup scene resources", 0.985f);
        },
        [](const std::chrono::milliseconds elapsed,
            const uint32_t frameCount,
            const NLS::Editor::StartupSceneRendererResourcePendingCounts& pendingCounts)
        {
            NLS_LOG_INFO(
                "[Startup] WaitForStartupSceneRendererResources progress elapsedMs=" +
                std::to_string(elapsed.count()) +
                " frames=" +
                std::to_string(frameCount) +
                " pendingTasks=" +
                std::to_string(pendingCounts.taskCount) +
                " pendingTextureLoads=" +
                std::to_string(pendingCounts.textureLoadCount) +
                " activeStates=" +
                std::to_string(pendingCounts.activeStateCount));
        },
        []()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        },
        std::chrono::duration_cast<std::chrono::milliseconds>(
            ResolveStartupSceneRendererResourceHardTimeout(
                NLS::Base::GetBackgroundJobWorkerCount())),
        std::chrono::duration_cast<std::chrono::milliseconds>(
            kStartupSceneRendererResourceStallTimeout),
        std::chrono::duration_cast<std::chrono::milliseconds>(kStartupSceneRendererResourceProgressLogInterval),
        kStartupSceneRendererResourceProgressDialogInterval);

    if (result.status == StartupSceneRendererResourceWaitStatus::Ready)
    {
        NLS_LOG_INFO(
            "[Startup] WaitForStartupSceneRendererResources end elapsedMs=" +
            std::to_string(result.elapsed.count()) +
            " frames=" +
            std::to_string(result.frameCount) +
            " pendingTasks=0 pendingTextureLoads=0 activeStates=0");
        if (initialPendingCounts.taskCount != 0u || initialPendingCounts.activeStateCount != 0u)
            NLS::Editor::DumpRendererResourceResolutionRegistry("ready-after-initial-pending");
        return true;
    }

    if (result.status == StartupSceneRendererResourceWaitStatus::Timeout)
    {
        // Keep scene resource resolution alive for progressive completion, but
        // do not let a fail-open startup gate block independent editor work.
        NLS::Editor::MarkSceneLoadRendererResourceResolutionDegradedOpen();
        NLS_LOG_WARNING(FormatStartupSceneRendererResourceDegradedOpenDiagnostic(result));
        return true;
    }

    NLS_LOG_INFO(
        "[Startup] WaitForStartupSceneRendererResources cancelled because the editor window is closing frames=" +
        std::to_string(result.frameCount));
    return false;
}

void Application::Run()
{
    const auto& diagnostics = m_context.GetDiagnosticsSettings();
    if (!diagnostics.editorCameraPerformanceOutput.empty())
    {
        const uint32_t warmupFrames = diagnostics.editorCameraPerformanceWarmupFrames;
        const uint32_t measuredFrames = diagnostics.editorCameraPerformanceFrames;
        const uint32_t settleFrames = diagnostics.editorCameraPerformanceSettleFrames;
        uint32_t completedWarmupFrames = 0u;
        uint64_t presentationCountBefore = 0u, presentationCountAfter = 0u;
        std::chrono::steady_clock::time_point presentationStart{}, presentationEnd{};
        uint64_t settlePresentationBefore = 0u, settlePresentationAfter = 0u, settlePublishedFrames = 0u;
        std::chrono::steady_clock::time_point settlePresentationStart{}, settlePresentationEnd{};
		bool keepOpenAfterBenchmark = false;
		std::filesystem::path benchmarkStartSignal;
#if defined(NLS_ENABLE_TEST_HOOKS)
		if (const auto* signal = std::getenv("NLS_EDITOR_CAMERA_BENCHMARK_START_SIGNAL"))
			benchmarkStartSignal = signal;
		if (const auto* keepOpen = std::getenv("NLS_EDITOR_CAMERA_BENCHMARK_KEEP_OPEN"))
			keepOpenAfterBenchmark = std::string_view(keepOpen) == "1";
#endif

        while (IsRunning())
        {
            if (!m_cameraPerformanceTelemetryBeforeCaptured)
            {
				std::error_code signalError;
				if (!benchmarkStartSignal.empty() && !NLS::Core::FilesystemQuery::Exists(benchmarkStartSignal).value)
				{
					TickFrame(kEditorCameraPerformanceFixedDeltaSeconds, true);
					continue;
				}
                if (!m_editor->IsCameraPerformanceWarmupReady())
                {
                    TickFrame(kEditorCameraPerformanceFixedDeltaSeconds, true);
                    continue;
                }

                m_editor->BeginCameraPerformanceMeasurement();
                Render::DriverRendererAccess::ResetThreadedReservedSlotWaitMeasurementWindowMaxNs(
                    *m_context.driver);
                m_cameraPerformanceTelemetryBefore = CaptureCameraPerformanceTelemetry();
                m_cameraPerformanceTelemetryBeforeCaptured = true;
                ResetEditorCameraPerformanceStageTotals();
                SetEditorCameraPerformanceStageTimingEnabled(true);
            }
            const auto frameStart = std::chrono::steady_clock::now();
            if (completedWarmupFrames >= warmupFrames && m_cameraPerformanceFrameMs.empty())
            {
                presentationStart = frameStart;
                presentationCountBefore = Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver);
            }
            if (completedWarmupFrames >= warmupFrames && m_cameraPerformanceFrameMs.size() == measuredFrames &&
                settleFrames > 0u && m_cameraPerformanceSettleFrameMs.empty())
            {
                settlePresentationStart = frameStart;
                settlePresentationBefore = Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver);
            }
            TickFrame(kEditorCameraPerformanceFixedDeltaSeconds, true);
            const auto frameEnd = std::chrono::steady_clock::now();

            const double frameMs = std::chrono::duration<double, std::milli>(frameEnd - frameStart).count();
            if (completedWarmupFrames < warmupFrames)
            {
                ++completedWarmupFrames;
                continue;
            }

            if (m_cameraPerformanceFrameMs.size() < measuredFrames)
            {
                m_cameraPerformanceFrameMs.push_back(frameMs);
                if (m_editor->WasCameraPerformanceViewThreadedFramePublished())
                    ++m_cameraPerformancePublishedCameraStepCount;
                if (m_cameraPerformanceFrameMs.size() == measuredFrames)
                {
                    presentationEnd = frameEnd;
                    presentationCountAfter = Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver);
                }
                continue;
            }

            if (m_cameraPerformanceSettleFrameMs.size() < settleFrames)
            {
                m_cameraPerformanceSettleFrameMs.push_back(frameMs);
                if (m_editor->WasCameraPerformanceViewThreadedFramePublished()) ++settlePublishedFrames;
                settlePresentationEnd = frameEnd;
                settlePresentationAfter = Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver);
            }

            if (m_cameraPerformanceSettleFrameMs.size() == settleFrames)
            {
                m_runSucceeded = FinalizeCameraPerformanceBenchmark();
                const double presentationSeconds = std::chrono::duration<double>(presentationEnd - presentationStart).count();
                if (m_runSucceeded && presentationSeconds > 0.0)
                {
                    const auto presentedFrames = presentationCountAfter - presentationCountBefore;
                    std::ofstream presentationFile(std::filesystem::path(diagnostics.editorCameraPerformanceOutput + ".presentation.json"));
                    presentationFile << "{\"presentedFrames\":" << presentedFrames
                        << ",\"elapsedSeconds\":" << presentationSeconds
                        << ",\"presentedFps\":" << static_cast<double>(presentedFrames) / presentationSeconds;
                    const double settleSeconds = std::chrono::duration<double>(settlePresentationEnd - settlePresentationStart).count();
                    if (settleFrames > 0u && settleSeconds > 0.0)
                    {
                        const auto settledPresentations = settlePresentationAfter - settlePresentationBefore;
                        presentationFile << ",\"settlePresentedFrames\":" << settledPresentations
                            << ",\"settleElapsedSeconds\":" << settleSeconds
                            << ",\"settlePresentedFps\":" << static_cast<double>(settledPresentations) / settleSeconds
                            << ",\"settlePublishedFrames\":" << settlePublishedFrames;
                    }
                    presentationFile << "}";
                    presentationFile.close();
                    if (!presentationFile) m_runSucceeded = false;
                }
                if (m_context.window != nullptr && (!keepOpenAfterBenchmark || !m_runSucceeded))
                    m_context.window->SetShouldClose(true);
                break;
            }
        }

        if (m_cameraPerformanceFrameMs.size() != measuredFrames ||
            m_cameraPerformanceSettleFrameMs.size() != settleFrames)
        {
            m_runSucceeded = false;
            NLS_LOG_ERROR(
                "Editor camera performance benchmark ended before all samples were collected: measuredCollected=" +
                std::to_string(m_cameraPerformanceFrameMs.size()) +
                " measuredRequested=" +
                std::to_string(measuredFrames) +
                " settleCollected=" +
                std::to_string(m_cameraPerformanceSettleFrameMs.size()) +
                " settleRequested=" +
                std::to_string(settleFrames));
        }
        if (!keepOpenAfterBenchmark || !m_runSucceeded)
            return;
    }

    Time::Clock clock;

    while (IsRunning())
    {
        TickFrame(clock.GetDeltaTime(), true);
        FlushDeferredResizeTick();
        PaceIdleFrameIfNeeded();

        {
            NLS_PROFILE_NAMED_SCOPE("Application::ClockUpdate");
            clock.Update();
        }
    }
}

EditorCameraPerformanceTelemetry
Application::CaptureCameraPerformanceTelemetry() const
{
    EditorCameraPerformanceTelemetry result;
    if (m_context.driver == nullptr)
        return result;

    const auto telemetry = Render::DriverRendererAccess::GetThreadedFrameTelemetry(*m_context.driver);
    result.blockedPublishCount = telemetry.blockedPublishCount;
    result.publishedFrameCount = telemetry.publishedFrameCount;
    result.reservedSlotWaitCount = telemetry.reservedSlotWaitCount;
    result.reservedSlotWaitTimeoutCount = telemetry.reservedSlotWaitTimeoutCount;
    result.reservedSlotWaitTotalNs = telemetry.reservedSlotWaitTotalNs;
    result.reservedSlotWaitMaxNs =
        Render::DriverRendererAccess::GetThreadedReservedSlotWaitMeasurementWindowMaxNs(
            *m_context.driver);
    result.latestPublishedFrameId = telemetry.latestPublishedFrameId;
    result.latestRetiredFrameId = telemetry.latestRetiredFrameId;
    result.descriptorAllocationFailureCount = telemetry.descriptorAllocationFailures;
    result.deviceLostCount = telemetry.deviceLostDetected ? 1u : 0u;
    result.unsafeGpuQuarantineCount = telemetry.unsafeGpuWorkQuarantined ? 1u : 0u;

    if (m_editor != nullptr)
    {
        const auto& frameInfo = m_editor->GetCameraPerformanceViewCumulativeFrameInfo();
        result.preparedStaticBaseCacheHitCount = frameInfo.preparedRecordedDrawStaticBaseCacheHitCount;
        result.preparedStaticBaseCacheMissCount = frameInfo.preparedRecordedDrawStaticBaseCacheMissCount;
        result.staticDrawFastPathHitCount = frameInfo.preparedRecordedDrawStaticBaseFastPathHitCount;
        result.staticDrawFastPathMissCount = frameInfo.preparedRecordedDrawStaticBaseFastPathMissCount;
        result.objectDataRevisionHitCount = frameInfo.objectDataRevisionReuseHitCount;
        result.objectDataRevisionFallbackCount = frameInfo.objectDataRevisionReuseFallbackCount;
        result.objectDataRevisionDescriptorFallbackCount =
            frameInfo.objectDataRevisionDescriptorFallbackCount;
        result.objectDataRevisionMetadataUnavailableCount =
            frameInfo.objectDataRevisionMetadataUnavailableCount;
        result.objectDataRevisionMetadataUninitializedCount =
            frameInfo.objectDataRevisionMetadataUninitializedCount;
        result.objectDataRevisionMetadataMismatchCount =
            frameInfo.objectDataRevisionMetadataMismatchCount;
        result.objectDataRevisionMetadataInvalidCount =
            frameInfo.objectDataRevisionMetadataInvalidCount;
        result.objectDataRevisionStableIdentityMismatchCount =
            frameInfo.objectDataRevisionStableIdentityMismatchCount;
        result.objectDataRevisionTransformMismatchCount =
            frameInfo.objectDataRevisionTransformMismatchCount;
        result.objectDataRevisionObjectIndexMismatchCount =
            frameInfo.objectDataRevisionObjectIndexMismatchCount;
        result.objectDataRevisionObjectCountMismatchCount =
            frameInfo.objectDataRevisionObjectCountMismatchCount;
        result.objectDataFastPathHitCount = frameInfo.objectDataFastPathHitCount;
        result.objectDataFastPathFallbackCount = frameInfo.objectDataFastPathFallbackCount;
        result.drawCommandCopyCount = frameInfo.drawCommandCopyCount;
        result.drawCommandMoveCount = frameInfo.drawCommandMoveCount;
        result.renderSnapshotBufferCreationCount = frameInfo.renderSnapshotBufferCreationCount;
        result.opaqueSortTokenHitCount = frameInfo.opaqueSortTokenHitCount;
        result.opaqueSortTokenRebuildCount = frameInfo.opaqueSortTokenRebuildCount;
        result.objectDataOverflowCount = frameInfo.objectDataOverflowDroppedObjectCount;
        result.largeScene = frameInfo.largeScene;
    }
    return result;
}

bool Application::FinalizeCameraPerformanceBenchmark()
{
	NLS_PROFILE_NAMED_SCOPE("EditorCameraBenchmark::Finalize");
    const auto& diagnostics = m_context.GetDiagnosticsSettings();
    SetEditorCameraPerformanceStageTimingEnabled(false);
    if (m_context.driver != nullptr)
    {
        const auto latency =
            Render::DriverRendererAccess::GetFrameLatencyDebugStats(*m_context.driver);
        NLS_LOG_INFO(
            "Editor camera benchmark frame latency: openFrames=" +
            std::to_string(latency.openFrameCount) +
            " opened=" + std::to_string(latency.openedFrameCount) +
            " retired=" + std::to_string(latency.retiredFrameCount) +
            " stalled=" + std::to_string(latency.stalledFrameCount) +
            " stallTimeouts=" + std::to_string(latency.stallTimeoutCount) +
            " totalStallMs=" +
            std::to_string(static_cast<double>(latency.totalStallTimeNanoseconds) / 1.0e6));
    }
    {
        const auto stageTotals = GetEditorCameraPerformanceStageTotals();
        for (size_t stageIndex = 0; stageIndex < EditorCameraPerformanceStageTotals::kStageCount; ++stageIndex)
        {
            const auto samples = stageTotals.sampleCount[stageIndex];
            const double meanMs = samples > 0u
                ? static_cast<double>(stageTotals.totalNs[stageIndex]) / static_cast<double>(samples) / 1.0e6
                : 0.0;
            NLS_LOG_INFO(
                "Editor camera benchmark stage " +
                std::string(ToString(static_cast<EditorCameraPerformanceStage>(stageIndex))) +
                " meanMs=" + std::to_string(meanMs) +
                " maxMs=" + std::to_string(static_cast<double>(stageTotals.maxNs[stageIndex]) / 1.0e6) +
                " samples=" + std::to_string(samples));
        }
    }
    const auto telemetryAfter = CaptureCameraPerformanceTelemetry();
    const auto [viewportWidth, viewportHeight] = m_editor->GetCameraPerformanceViewSafeSize();

    EditorCameraPerformanceMetadata metadata;
#if defined(_DEBUG)
    metadata.configuration = "Debug";
#else
    metadata.configuration = "Release";
#endif
    metadata.backend = m_context.driver != nullptr
        ? std::string(Render::ToString(m_context.driver->GetActiveGraphicsBackend()))
        : "none";
    // The editor presents through the swapchain created from the project launch
    // options, so benchmark metadata must report that value.
    metadata.vsync = Engine::ReadProjectLaunchOptions(m_context.projectFilePath).verticalSynchronization;
    metadata.warmupFrameCount = diagnostics.editorCameraPerformanceWarmupFrames;
    metadata.requestedFrameCount = diagnostics.editorCameraPerformanceFrames;
    metadata.requestedSettleFrameCount = diagnostics.editorCameraPerformanceSettleFrames;
    metadata.projectPath = m_context.projectFilePath;
    metadata.scenePath = m_context.sceneManager.GetCurrentSceneSourcePath();
    metadata.focusView = diagnostics.editorValidationFocusView.empty()
        ? "scene"
        : diagnostics.editorValidationFocusView;
    metadata.selectedGameObject = diagnostics.editorValidationSelectGameObject;
    metadata.viewportWidth = viewportWidth;
    metadata.viewportHeight = viewportHeight;
    metadata.viewMode = diagnostics.editorValidationExclusiveView.empty() ? "normal" : "isolated";
    metadata.editorState = m_context.debugStateProvider ? m_context.debugStateProvider() : "unknown";
    metadata.initialSceneCamera = diagnostics.editorValidationSceneCamera;
    metadata.cameraForwardStep = metadata.focusView == "game" || diagnostics.editorValidationCameraForwardFrames == 0u
        ? 0.0
        : GetEditorCameraPerformanceForwardStep();

    const auto summary = BuildEditorCameraPerformanceSummary(
        std::move(metadata),
        m_cameraPerformanceFrameMs,
        m_cameraPerformanceTelemetryBefore,
        telemetryAfter,
        m_cameraPerformancePublishedCameraStepCount,
        m_cameraPerformanceSettleFrameMs);
    std::string error;
    if (!WriteEditorCameraPerformanceSummaryJson(
        diagnostics.editorCameraPerformanceOutput,
        summary,
        &error))
    {
        NLS_LOG_ERROR("Editor camera performance benchmark write failed: " + error);
        return false;
    }

    NLS_LOG_INFO(
        "Editor camera performance benchmark finished: " +
        diagnostics.editorCameraPerformanceOutput +
        " measuredFrames=" +
        std::to_string(summary.measuredFrameMs.size()) +
        " settleFrames=" +
        std::to_string(summary.settleFrameMs.size()));
    return true;
}

void Application::TickFrame(float p_deltaTime, bool p_pollEvents)
{
    RethrowResizeCallbackException();
    if (m_isTicking)
        return;

    const ScopedBoolFlag tickingScope(m_isTicking);
    if (m_editor != nullptr)
        m_editor->BeginProfilerFrame();
    if (!IsRunning())
        return;

    PollStartupImportCompletion();

    NLS_PROFILE_NAMED_SCOPE("Application::TickFrame");

    if (p_pollEvents)
    {
        const ScopedBoolFlag pollingScope(m_isPollingEvents);
        {
            NLS_PROFILE_NAMED_SCOPE("Application::EditorPreUpdate");
            const EditorCameraPerformanceStageScope stageScope(EditorCameraPerformanceStage::PreUpdate);
            m_editor->PreUpdate();
        }
    }
    RethrowResizeCallbackException();
    if (!IsRunning())
        return;

    m_lastFrameHadTransientInput = false;
    if (m_context.inputManager != nullptr)
    {
        const auto mousePosition = m_context.inputManager->GetMousePosition();
        const bool mouseMoved =
            m_hasLastIdlePacingMousePosition &&
            (mousePosition.x != m_lastIdlePacingMousePosition.x ||
                mousePosition.y != m_lastIdlePacingMousePosition.y);
        m_lastFrameHadTransientInput =
            m_context.inputManager->HasTransientInputEvents() ||
            mouseMoved;
        m_lastIdlePacingMousePosition = mousePosition;
        m_hasLastIdlePacingMousePosition = true;
    }

    // Resize messages delivered by PreUpdate belong to this frame. Requests raised while
    // rendering stay pending for FlushDeferredResizeTick.
    const bool platformResize = std::exchange(m_pendingResizeTick, false);
    if (platformResize)
    {
        NLS_PROFILE_NAMED_SCOPE("Application::SyncPlatformSwapchainToFramebufferSize");
        SyncPlatformSwapchainToFramebufferSize();
    }

    {
        NLS_PROFILE_NAMED_SCOPE("Application::RunEditorFrame");
        RunEditorFrame(p_deltaTime);
    }
    if (!IsRunning())
        return;

    const bool resizeCursorActive =
        m_context.window != nullptr && IsResizeCursor(m_context.window->GetCursorShape());
    const bool primaryMouseDown =
        m_context.inputManager != nullptr &&
        m_context.inputManager->GetMouseButtonState(Windowing::EMouseButton::MOUSE_BUTTON_LEFT) ==
            Windowing::EMouseButtonState::MOUSE_DOWN;

    const bool nativeResize = m_context.window != nullptr && m_context.window->IsNativeResizeInProgress();
    // The main loop can poll input before the follow-up paint. Keep it out of idle pacing
    // instead of submitting a second editor frame with the previous pointer position.
    if (ShouldRunResizeFollowUpFrame(platformResize, resizeCursorActive, primaryMouseDown, nativeResize))
        m_lastFrameHadTransientInput = true;
}

void Application::TickResizeFrame()
{
    if (m_isResizeTicking)
        return;

    const ScopedBoolFlag resizeTickingScope(m_isResizeTicking);
    if (m_editor != nullptr)
        m_editor->BeginProfilerFrame();
    if (!IsRunning())
        return;

    {
        NLS_PROFILE_NAMED_SCOPE("Application::SyncPlatformSwapchainToFramebufferSize");
        SyncPlatformSwapchainToFramebufferSize();
    }
    {
        NLS_PROFILE_NAMED_SCOPE("Application::ResizeFrame");
        RunEditorFrame(0.0f);
    }
    if (!IsRunning())
        return;

    if (ShouldRunResizeFollowUpFrame(true, false, false, m_context.window->IsNativeResizeInProgress()))
    {
        NLS_PROFILE_NAMED_SCOPE("Application::ResizeFollowUpFrame");
        RunEditorFrame(0.0f);
    }
}

void Application::QueueResizeTick()
{
    m_pendingResizeTick = true;
}

void Application::FlushDeferredResizeTick()
{
    RethrowResizeCallbackException();
    while (m_pendingResizeTick && IsRunning())
    {
        m_pendingResizeTick = false;
        TickResizeFrame();
    }
}

void Application::RethrowResizeCallbackException()
{
    if (m_resizeCallbackException == nullptr)
        return;
    m_runSucceeded = false;
    const auto failure = std::exchange(m_resizeCallbackException, nullptr);
    std::rethrow_exception(failure);
}

void Application::PaceIdleFrameIfNeeded()
{
    if (m_context.inputManager == nullptr)
        return;

    const bool primaryMouseDown =
        m_context.inputManager->GetMouseButtonState(Windowing::EMouseButton::MOUSE_BUTTON_LEFT) ==
        Windowing::EMouseButtonState::MOUSE_DOWN;
    const bool secondaryMouseDown =
        m_context.inputManager->GetMouseButtonState(Windowing::EMouseButton::MOUSE_BUTTON_RIGHT) ==
        Windowing::EMouseButtonState::MOUSE_DOWN;
    const bool middleMouseDown =
        m_context.inputManager->GetMouseButtonState(Windowing::EMouseButton::MOUSE_BUTTON_MIDDLE) ==
        Windowing::EMouseButtonState::MOUSE_DOWN;
    const bool hasMouseButtonDown = primaryMouseDown || secondaryMouseDown || middleMouseDown;
    const bool profilerRecording =
        NLS::Base::Profiler::IsEnabled() ||
        (m_editor != nullptr && m_editor->IsProfilerRecordingEnabled());

    if (!ShouldPaceIdleEditorFrame(
        NLS::Editor::EditorSettings::GetRuntimeSettingsObject().enablePowerSavingIdlePacing,
        m_lastFrameHadTransientInput,
        hasMouseButtonDown,
        m_pendingResizeTick,
        m_isResizeTicking,
        profilerRecording))
    {
        return;
    }

    NLS_PROFILE_NAMED_SCOPE("Application::IdleFramePacing");

    // Event-driven waiting (parity plan stage 6), with the timer pacing kept as the fallback.
    //
    // Before this, an idle editor woke every 2ms regardless of whether anything had happened, and
    // input arriving just after a sleep began was not seen until that sleep ended. Asking the
    // platform to block until an event OR the same 2ms deadline means the wake is caused by the
    // input. The deadline is deliberately unchanged: this changes WHEN an idle frame wakes, not how
    // long the loop may go without servicing itself, so a lost wake-up still cannot hang the editor.
    //
    // The message loop blocks on GetMessage only while the app is NOT active and polls while it is.
    // The same split is kept here: with a focused window the wait is a short poll, so an active
    // editor behaves exactly as before; the blocking form is what lets an
    // unfocused or idle editor stop burning CPU.
    //
    // The result is not used to choose a fallback, because false means both "an event arrived" and
    // "this platform cannot block" -- Device::WaitForEvents returns whether it actually waited.
    // Either way this continues to the same point as the old sleep did, so no platform changes
    // behaviour beyond when it wakes.
    if (m_context.device != nullptr)
    {
        m_context.device->WaitForEvents(GetIdleEditorFramePacingMilliseconds());
    }
    else
    {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(GetIdleEditorFramePacingMilliseconds()));
    }
}

bool Application::IsRunning() const
{
    // Native save dialogs pump window messages. Paint/resize callbacks may
    // re-enter this method while the outer close decision is still pending.
    // Leave its pending project and close flag intact until that decision ends.
    if (m_isPreparingClose) return true;
    const auto* lifecycle=NLS::Core::ServiceLocator::Contains<NLS::Core::HostLifecycle>()
        ? &NLS::Core::ServiceLocator::Get<NLS::Core::HostLifecycle>() : nullptr;
    const bool switching=lifecycle && lifecycle->projectSwitchPending && lifecycle->projectSwitchPending();
    if (switching) m_context.window->SetShouldClose(true);
    if(m_context.window->ShouldClose() && m_editorWindowShown && m_editor)
    {
        ScopedBoolFlag preparingClose(m_isPreparingClose);
        if (!m_editor->PrepareForClose())
        {
            m_context.window->SetShouldClose(false);
            if (switching && lifecycle->cancelProjectSwitch) lifecycle->cancelProjectSwitch();
        }
    }
    return !m_context.window->ShouldClose();
}

void Application::RunEditorFrame(const float deltaTime)
{
    if (m_editor == nullptr)
        return;

    const bool logFrameStages = m_logNextEditorFrameStages;
    m_logNextEditorFrameStages = false;
    auto frameStageBegin = std::chrono::steady_clock::now();
    auto logFrameStage =
        [&frameStageBegin, logFrameStages](const char* stage)
        {
            if (!logFrameStages)
                return;

            const auto now = std::chrono::steady_clock::now();
            NLS_LOG_INFO(
                std::string("[Startup] FirstEditorFrame stage ") +
                stage +
                " elapsedMs=" +
                std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now - frameStageBegin).count()));
            frameStageBegin = now;
        };

    {
        NLS_PROFILE_NAMED_SCOPE("Application::EditorUpdate");
        m_editor->Update(deltaTime);
    }
    logFrameStage("EditorUpdate");
    {
        NLS_PROFILE_NAMED_SCOPE("Application::EditorPostUpdate");
        m_editor->PostUpdate();
    }
    logFrameStage("EditorPostUpdate");
    m_lastEditorFrameCompletedTime = std::chrono::steady_clock::now();
}

void Application::SyncPlatformSwapchainToFramebufferSize()
{
    if (m_context.window == nullptr || m_context.driver == nullptr)
        return;

    // Forward an exclusive-fullscreen request before the size sync.
    //
    // The window cannot switch the display mode itself -- that belongs to the swapchain, and the
    // platform layer must not reach into the renderer -- so it records the intent and the layer
    // here is the one that can act on it. Order matters: entering or leaving exclusive fullscreen
    // changes the client area, so the size read below has to be the one measured afterwards.
    //
    // This has to run before the unchanged-size early-out, because the common case -- fullscreen
    // at the current resolution -- leaves the framebuffer size identical and would otherwise
    // return before forwarding anything.
    if (m_context.window->WasExclusiveFullscreenRequested())
    {
        // The intent, not GetDisplayMode(): an exclusive request is arranged as a borderless
        // window first (Window.cpp:537 sets effective = FullscreenWindow, :657 stores it), and
        // the render layer is what makes it exclusive afterwards. Asking GetDisplayMode()
        // therefore always answers "not exclusive" and the driver was never told to switch.
        const bool requested = m_context.window->WasExclusiveFullscreenRequested();
        const uint32_t refreshRateHz = m_context.window->GetExclusiveFullscreenRefreshRate();
        // Report the outcome back either way. A refusal clears the request so the borderless form
        // stays and the same doomed request is not forwarded every frame.
        m_context.window->NotifyExclusiveFullscreenResult(
            requested && m_context.driver->SetPlatformSwapchainExclusiveFullscreen(requested, refreshRateHz));
    }

    // Do not rely on resize listener invocation order. Sync the swapchain to the
    // latest framebuffer size before rendering any frame that depends on it.
    const auto framebufferSize = m_context.window->GetFramebufferSize();
    if (framebufferSize.x <= 0.0f || framebufferSize.y <= 0.0f)
        return;
    if (m_lastRequestedSwapchainSize.has_value() &&
        m_lastRequestedSwapchainSize->x == framebufferSize.x &&
        m_lastRequestedSwapchainSize->y == framebufferSize.y)
        return;

    m_context.driver->ResizePlatformSwapchain(
        static_cast<uint32_t>(framebufferSize.x),
        static_cast<uint32_t>(framebufferSize.y));
    m_lastRequestedSwapchainSize = framebufferSize;
}
} // namespace NLS
