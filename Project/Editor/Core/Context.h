#pragma once

#include <Windowing/Context/Device.h>
#include <Windowing/Inputs/InputManager.h>
#include <Windowing/Window.h>
#include "UI/Text/UIClipboard.h"
#include "Context/Driver.h"
#include <memory>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <utility>
#include <unordered_map>
#include "SceneSystem/SceneManager.h"
#include "Filesystem/IniFile.h"
#include "ResourceManagement/MeshManager.h"
#include "ResourceManagement/TextureManager.h"
#include "ResourceManagement/ShaderManager.h"
#include "ResourceManagement/MaterialManager.h"
#include "ResourceManagement/ResourceLifetimeRegistry.h"
#include "EditorResources.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Settings/EGraphicsBackend.h"
#include "Rendering/Settings/DriverSettings.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Settings/EditorSettings.h"
#include "Core/AssetFileWatcher.h"
#include "Core/EditorTaskProgressService.h"
#include "Core/EditorImportTaskProgress.h"
#include "Assets/ImportProgressTracker.h"
#include "Assets/EditorStartupAssetPreimport.h"
#include "Assets/PrefabEditorWorkflow.h"
#include "Assets/ResidentPrefabPreviewRegistry.h"
#include "Assets/AssetThumbnailFeatureConfig.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"
#include "Engine/Assets/AssetLoadService.h"
#include <filesystem>
#include <Eventing/Event.h>
#include <Scripting/ScriptRuntime.h>
#include <Engine/Audio/AudioDevice.h>
#include <Scripting/ScriptDebug.h>

namespace NLS::Editor { class ManagedScriptDebugSession; }
namespace NLS::Editor { class EditorDebugEndpoint; }
namespace NLS
{
namespace Editor
{
class NativeProgressDialog;

struct EditorRuntimeAssetDatabaseLoadStats
{
    size_t sourceManifestBuildCount = 0u;
    size_t runtimeDependencyBuildCount = 0u;
};

struct EditorRuntimeManifestSnapshot
{
    NLS::Engine::RuntimeAssetManifest manifest;
    std::vector<NLS::Core::ArtifactManifest> distanceFieldManifests;
};

enum class StartupResourcePrewarmMode
{
    Async,
    Legacy,
    Pipelined
};

#if defined(NLS_ENABLE_TEST_HOOKS)
std::optional<NLS::Engine::RuntimeAssetDatabase> LoadEditorRuntimeAssetDatabaseForTesting(
    const std::filesystem::path& projectRoot,
    bool cacheRuntimeDependencies,
    EditorRuntimeAssetDatabaseLoadStats* stats = nullptr);
#endif

/**
 * The Context handle the engine features setup
 */
class Context
{
    // Construct before Driver and destroy after every producer, including when
    // Context construction throws. Editor and rendering share these workers.
    struct JobSystemLifetime
    {
        JobSystemLifetime();
        ~JobSystemLifetime();
        void Shutdown();
        bool ownsJobSystem = false;
    };
    JobSystemLifetime m_jobSystemLifetime;

	public:
    /**
     * Constructor
     * @param p_projectPath
     * @param p_projectName
     * @param p_backendOverride optional backend override from command line, if not provided uses project settings
     * @param p_renderDocOverride optional one-shot RenderDoc override from command line
     */
    Context(const std::string& p_projectPath, const std::string& p_projectName,
            std::optional<Render::EGraphicsBackend> p_backendOverride = std::nullopt,
            std::optional<Render::RenderDocSettings> p_renderDocOverride = std::nullopt,
            std::optional<Render::EngineDiagnosticsSettings> p_diagnosticsOverride = std::nullopt,
            bool p_dx12DebugLayer = false);

    /**
     * Destructor
     */
    ~Context();

    void ShutdownThreadedRendering();
    void DrainJobSystem();

    /**
     * Reset project settings ini file
     */
    void ResetProjectSettings();

    /**
     * Verify that project settings are complete (No missing key).
     * Returns true if the integrity is verified
     */
    bool IsProjectSettingsIntegrityVerified();

    /**
     * Apply project settings to the ini file
     */
    void ApplyProjectSettings();
    bool RefreshRuntimeAssetDatabaseFromArtifactDB();
    // Called on the editor thread; actual database reads run in the background.
    void RequestRuntimeAssetDatabaseRefresh();
    void PumpRuntimeAssetDatabaseRefresh();
    StartupAssetPreimportCacheAnalysisTask& GetStartupAssetPreimportCacheAnalysisTask();
    std::pair<AssetFileWatcher, AssetFileWatcher> TakeStartupAssetWatchers();
    void PresentStartupProgressFrame(
        const std::string& label,
        float normalizedProgress,
        const std::string& detail = {});
    void SetWaitForStartupAssets(std::function<void()> waiter);
    void WaitForStartupAssets();
    void CompleteStartupProgress();
    /// @brief Returns whether the editor shell is already visible.
    [[nodiscard]] bool IsStartupShellReady() const { return m_startupShellReady; }
    /// @brief Defers startup prefab renderer resources to the startup frame pump.
    /// @param p_value True while a progressive startup restore runs.
    void SetStartupProgressivePrefabResources(bool p_value) { m_startupProgressivePrefabResources = p_value; }
    /// @brief Returns whether startup prefab renderer resources resolve progressively.
    [[nodiscard]] bool IsStartupProgressivePrefabResources() const
    {
        return m_startupProgressivePrefabResources;
    }
    bool IsNativeStartupProgressAvailable() const;
    /// @brief Shared window for the Asset Browser's serialized folder import queue.
    static constexpr uint64_t FolderAssetImportTaskKey = ~uint64_t{0};
    /// @brief Updates the native progress window for an editor operation.
    /// @param taskKey Stable key used when completing the operation.
    /// @param label Current operation or source path.
    /// @param normalizedProgress Fraction completed in the range [0, 1].
    /// @param cancelHandler Optional action for the currently displayed job.
    /// @param task Existing editor task to share with the window.
    /// @param importJob Whether this update can join the active folder import.
    void PresentTaskProgress(
        uint64_t taskKey,
        const std::string& label,
        float normalizedProgress,
        std::function<void()> cancelHandler = {},
        EditorTaskHandle task = {},
        bool importJob = false);
    void CompleteTaskProgress(uint64_t taskKey, const std::string& label,
        EditorTaskState terminal = EditorTaskState::Succeeded);
    void CompleteTaskProgress(const std::string& label = "Task complete");
    void ClearSceneResidentPrefabPreviewLeases();
    void ApplyEditorSettings()
    {
        m_diagnosticsSettings = EditorSettings::BuildDiagnosticsSettings();
        ApplyDiagnosticsOverride(m_diagnosticsSettings);
        Render::SetThreadDiagnosticsSettings(m_diagnosticsSettings);

        if (driver != nullptr)
        {
            Render::DriverRendererAccess::SetDiagnosticsSettings(*driver, m_diagnosticsSettings);

            const auto renderDocSettings = EditorSettings::BuildRenderDocSettings();
            Render::DriverUIAccess::SetRenderDocEnabled(*driver, renderDocSettings.enabled);
            Render::DriverUIAccess::SetRenderDocAutoOpenEnabled(*driver, renderDocSettings.autoOpenReplayUI);
        }
    }

    const Render::EngineDiagnosticsSettings& GetDiagnosticsSettings() const;
    bool IsSceneRenderingAvailable() const { return m_sceneRenderingAvailable; }
    void SetStartupResourcePrewarmMode(const StartupResourcePrewarmMode mode) { m_startupResourcePrewarmMode = mode; }
    [[nodiscard]] StartupResourcePrewarmMode GetStartupResourcePrewarmMode() const { return m_startupResourcePrewarmMode; }
    [[nodiscard]] NLS::Editor::AssetThumbnailFeatureConfig GetAssetThumbnailFeatureConfig() const;
    void MarkEditorWindowShown() { m_editorWindowShown = true; }
    [[nodiscard]] bool IsEditorWindowShown() const { return m_editorWindowShown; }

    // EditorActions is owned by Editor rather than Context. These callbacks
    // let the project-local debug endpoint request Play controls without
    // reaching into the transport thread or changing the scripting ABI.
    void SetDebugControlCallbacks(
        std::function<void()> enterPlay,
        std::function<void()> pausePlay,
        std::function<void()> resumePlay,
        std::function<void()> stepPlay,
        std::function<void()> stopPlay,
        std::function<std::string()> stateProvider);

	public:
    const std::string projectPath;
    const std::string projectName;
    const std::string projectFilePath;
    const std::string engineAssetsPath;
    const std::string projectAssetsPath;
    const std::string editorAssetsPath;

    // Resource handles retain a raw pointer to this registry. Keep it ahead of
    // every Context-owned handle/manager so reverse member destruction leaves
    // the registry alive until all consumers have released their leases.
    NLS::Core::ResourceLifetimeRegistry resourceLifetimeRegistry;
    // Declared before producers so progress state outlives their shutdown.
    EditorTaskProgressService taskProgress;

    std::unique_ptr<NLS::Context::Device> device;
    std::unique_ptr<NLS::Windowing::Window> window;
    std::unique_ptr<NLS::UI::UIClipboard> uiClipboard;
    std::unique_ptr<NLS::Windowing::InputManager> inputManager;
    std::unique_ptr<NLS::Render::Driver> driver;
    std::unique_ptr<EditorResources> editorResources;
    // Keep the Context runtime alive until after Scene destroys its script
    // components; the member is declared before sceneManager for that order.
    NLS::Scripting::ScriptRuntime scriptRuntime;
    std::shared_ptr<NLS::Engine::AudioDevice> audioDevice = NLS::Engine::AudioDevice::AcquireHost();
    // The build/ALC coordinator is main-thread polled and owns no process-wide
    // debugger state.  Keep it ahead of the runtime's dependent UI services.
    std::unique_ptr<NLS::Editor::ManagedScriptDebugSession> managedScriptDebugSession;
    std::unique_ptr<NLS::Editor::EditorDebugEndpoint> editorDebugEndpoint;
    // The debugger bridge is context-owned and is destroyed before the
    // runtime so its error sink is detached while the runtime is still valid.
    std::unique_ptr<NLS::Scripting::ScriptDebugService> scriptDebugService;
    std::function<void()> debugEnterPlay;
    std::function<void()> debugPausePlay;
    std::function<void()> debugResumePlay;
    std::function<void()> debugStepPlay;
    std::function<void()> debugStopPlay;
    std::function<std::string()> debugStateProvider;
    // Event-stream cursors. They keep ReadEvents useful without emitting a
    // per-frame duplicate while still reporting every state transition.
    std::string debugLastManagedState;
    std::filesystem::path debugLastManagedAssembly;
    std::string debugLastManagedMessage;
    std::string debugLastPlayState;
    size_t debugLastDiagnosticCount = 0u;
    NLS::Engine::SceneManager sceneManager;
    NLS::Editor::PrefabInstanceRegistry prefabInstanceRegistry;
    std::shared_ptr<NLS::Editor::ResidentPrefabPreviewRegistry> residentPrefabPreviewRegistry;
    std::vector<NLS::Editor::ResidentPrefabPreviewRegistry::Lease>
        sceneResidentPrefabPreviewLeases;
    NLS::Editor::ImportProgressTracker importProgressTracker;
    std::unique_ptr<EditorImportTaskProgress> importTaskProgress;
    std::optional<NLS::Editor::PrefabStageState> activePrefabStage;

    NLS::Core::MeshManager meshManager;
    NLS::Core::TextureManager textureManager;
    NLS::Core::ShaderManager shaderManager;
    NLS::Core::MaterialManager materialManager;
    std::shared_ptr<NLS::Engine::RuntimeAssetDatabase> runtimeAssetDatabase;
    std::shared_ptr<NLS::Engine::AssetLoadService> assetLoadService;

    NLS::Windowing::WindowSettings windowSettings;

    NLS::Filesystem::IniFile projectSettings;

private:
    void PublishRuntimeAssetDatabase(NLS::Engine::RuntimeAssetDatabase database);
    void AdoptPendingRuntimeAssetDatabase();
    void ApplyDiagnosticsOverride(Render::EngineDiagnosticsSettings& settings) const
    {
        if (!m_diagnosticsOverride.has_value())
            return;

        if (!m_diagnosticsOverride->editorValidationSceneCamera.empty())
            settings.editorValidationSceneCamera = m_diagnosticsOverride->editorValidationSceneCamera;
        if (!m_diagnosticsOverride->editorValidationFocusView.empty())
            settings.editorValidationFocusView = m_diagnosticsOverride->editorValidationFocusView;
        if (!m_diagnosticsOverride->editorValidationExclusiveView.empty())
            settings.editorValidationExclusiveView = m_diagnosticsOverride->editorValidationExclusiveView;
        if (m_diagnosticsOverride->editorValidationOpenProfiler)
            settings.editorValidationOpenProfiler = true;
        if (m_diagnosticsOverride->editorValidationOpenECSBaking)
            settings.editorValidationOpenECSBaking = true;
        if (m_diagnosticsOverride->editorValidationOpenIconBrowser)
            settings.editorValidationOpenIconBrowser = true;
        if (m_diagnosticsOverride->editorValidationTimelineTraceFrames != 0u)
            settings.editorValidationTimelineTraceFrames = m_diagnosticsOverride->editorValidationTimelineTraceFrames;
        if (m_diagnosticsOverride->editorValidationDisableHZBOcclusion)
            settings.editorValidationDisableHZBOcclusion = true;
        if (m_diagnosticsOverride->editorValidationOcclusionStackCount != 0u)
            settings.editorValidationOcclusionStackCount = m_diagnosticsOverride->editorValidationOcclusionStackCount;
        if (!m_diagnosticsOverride->editorValidationSelectGameObject.empty())
            settings.editorValidationSelectGameObject = m_diagnosticsOverride->editorValidationSelectGameObject;
        if (m_diagnosticsOverride->editorValidationGizmoDragReplay)
            settings.editorValidationGizmoDragReplay = true;
        if (!m_diagnosticsOverride->editorValidationSelectAsset.empty())
            settings.editorValidationSelectAsset = m_diagnosticsOverride->editorValidationSelectAsset;
        if (m_diagnosticsOverride->editorValidationCameraForwardFrames != 0u)
            settings.editorValidationCameraForwardFrames = m_diagnosticsOverride->editorValidationCameraForwardFrames;
        if (m_diagnosticsOverride->editorValidationCameraOscillate)
            settings.editorValidationCameraOscillate = true;
        if (!m_diagnosticsOverride->editorCameraPerformanceOutput.empty())
        {
            settings.editorCameraPerformanceOutput = m_diagnosticsOverride->editorCameraPerformanceOutput;
            settings.editorCameraPerformanceWarmupFrames = m_diagnosticsOverride->editorCameraPerformanceWarmupFrames;
            settings.editorCameraPerformanceFrames = m_diagnosticsOverride->editorCameraPerformanceFrames;
            settings.editorCameraPerformanceSettleFrames = m_diagnosticsOverride->editorCameraPerformanceSettleFrames;
        }
        if (!m_diagnosticsOverride->editorValidationCreateAsset.empty())
            settings.editorValidationCreateAsset = m_diagnosticsOverride->editorValidationCreateAsset;
        if (!m_diagnosticsOverride->editorValidationAssetBrowserFolder.empty())
            settings.editorValidationAssetBrowserFolder = m_diagnosticsOverride->editorValidationAssetBrowserFolder;
        if (!m_diagnosticsOverride->editorValidationSceneReadbackOutput.empty())
            settings.editorValidationSceneReadbackOutput = m_diagnosticsOverride->editorValidationSceneReadbackOutput;
        if (!m_diagnosticsOverride->editorValidationScreenshotOutput.empty())
            settings.editorValidationScreenshotOutput = m_diagnosticsOverride->editorValidationScreenshotOutput;
        if (!m_diagnosticsOverride->editorValidationSceneReadbackSummary.empty())
            settings.editorValidationSceneReadbackSummary = m_diagnosticsOverride->editorValidationSceneReadbackSummary;
        if (!m_diagnosticsOverride->editorValidationPrefabDragProxySummaryOutput.empty())
            settings.editorValidationPrefabDragProxySummaryOutput = m_diagnosticsOverride->editorValidationPrefabDragProxySummaryOutput;
        if (!m_diagnosticsOverride->editorThumbnailTelemetrySummaryOutput.empty())
            settings.editorThumbnailTelemetrySummaryOutput = m_diagnosticsOverride->editorThumbnailTelemetrySummaryOutput;
        settings.editorThumbnailResidentPrefabPreview = m_diagnosticsOverride->editorThumbnailResidentPrefabPreview;
        settings.editorThumbnailPreviewProxyPool = m_diagnosticsOverride->editorThumbnailPreviewProxyPool;
        settings.editorThumbnailAtlas = m_diagnosticsOverride->editorThumbnailAtlas;
        settings.editorThumbnailReadbackRing = m_diagnosticsOverride->editorThumbnailReadbackRing;
        settings.editorThumbnailAdaptiveBudget = m_diagnosticsOverride->editorThumbnailAdaptiveBudget;
        settings.editorThumbnailExplicitLanes = m_diagnosticsOverride->editorThumbnailExplicitLanes;
        if (!m_diagnosticsOverride->editorThumbnailCacheRoot.empty())
            settings.editorThumbnailCacheRoot = m_diagnosticsOverride->editorThumbnailCacheRoot;
        if (m_diagnosticsOverride->logRenderDrawPath)
            settings.logRenderDrawPath = true;
        if (m_diagnosticsOverride->dx12LogFrameFlow)
            settings.dx12LogFrameFlow = true;
        if (m_diagnosticsOverride->editorLogSceneCameraInput)
            settings.editorLogSceneCameraInput = true;
    }

    std::optional<Render::EGraphicsBackend> m_backendOverride;
    std::shared_ptr<const std::atomic<uint64_t>> m_artifactCommitRevision;
    std::future<std::optional<EditorRuntimeManifestSnapshot>> m_runtimeAssetRefreshTask;
    std::shared_ptr<NLS::Engine::RuntimeAssetDatabase> m_pendingRuntimeAssetDatabase;
    uint64_t m_manualRuntimeAssetRefreshRevision = 0u;
    std::pair<uint64_t, uint64_t> m_seenRuntimeAssetRevision {};
    std::pair<uint64_t, uint64_t> m_appliedRuntimeAssetRevision {};
    std::pair<uint64_t, uint64_t> m_inFlightRuntimeAssetRevision {};
    std::chrono::steady_clock::time_point m_runtimeAssetRefreshDue {};
    std::optional<Render::RenderDocSettings> m_renderDocOverride;
    std::optional<Render::EngineDiagnosticsSettings> m_diagnosticsOverride;
    Render::EngineDiagnosticsSettings m_diagnosticsSettings;
    std::unique_ptr<NativeProgressDialog> m_nativeProgressDialog;
    // Set while a background startup asset import is running; Play paths
    // invoke it to block until imported assets are ready.
    std::function<void()> waitForStartupAssets;
    StartupAssetPreimportCacheAnalysisTask m_startupAssetPreimportCacheAnalysisTask;
    AssetFileWatcher m_startupEngineAssetsWatcher;
    AssetFileWatcher m_startupProjectAssetsWatcher;
    mutable std::mutex m_progressDialogMutex;
    float m_lastStartupProgress = 0.0f;
    uint64_t m_activeTaskProgressKey = 0u;
    float m_lastTaskProgress = 0.0f;
    bool m_taskProgressVisible = false;
    EditorTaskHandle m_nativeTaskProgress;
    std::unordered_map<uint64_t, EditorTaskHandle> m_taskProgressByKey;
    bool m_sceneRenderingAvailable = false;
    bool m_editorWindowShown = false;
    bool m_startupShellReady = false;
    bool m_startupProgressivePrefabResources = false;
    StartupResourcePrewarmMode m_startupResourcePrewarmMode = StartupResourcePrewarmMode::Async;
    NLS::ListenerID m_sceneLoadListener = NLS::InvalidListenerID;
    NLS::ListenerID m_sceneAddedListener = NLS::InvalidListenerID;
    NLS::ListenerID m_sceneRemovingListener = NLS::InvalidListenerID;
    std::unordered_map<NLS::Engine::Scene*, NLS::ListenerID> m_sceneComponentAddedListeners;
};
} // namespace Editor
} // namespace NLS
