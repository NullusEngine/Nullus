#pragma once
#include "Core/Context.h"
#include "Core/EditorActions.h"
#include "UI/EditorUiOverlayPresenter.h"
#include "UI/EditorCanvasInput.h"
#include "UI/EditorCursorState.h"
#include "UI/EditorWindowRoot.h"
#include "Core/AssetFileWatcher.h"
#include "Core/PanelsManager.h"
#include "Core/PresentedFrameRate.h"
#include "Assets/EditorStartupAssetPreimport.h"
#include "Shortcuts/EditorShortcutService.h"
#include "Undo/EditorUndoService.h"
#include "ECS/SceneBakingService.h"
#include <Profiling/PerformanceStageStats.h>
#include <Rendering/Data/FrameInfo.h>
#include <chrono>
#include <filesystem>
#include <map>
namespace NLS
{
namespace Editor
{
class EditorAutomationModule;
class EditorExtensionAdapter;
class EditorFloatingWindows;
class NativeDockAreaHost;
class EditorPopupWindows;
/**
 * Handle the editor logic
 */
class Editor
{
public:
    /**
     * @brief Constructs the editor and its panels.
     * @param p_context Editor context owning the engine and project state.
     * @param p_progressiveStartupResources Resolves startup prefab renderer resources from the
     * startup frame pump instead of prewarming them synchronously during the restore.
     */
    Editor(Context& p_context, bool p_progressiveStartupResources = true);

    /**
     * @brief Loads and restores the startup scene.
     * @note Called from the constructor so the scene is ready before the editor window shows.
     */
    void LoadStartupScene();

    /// @brief Advances delayed startup work when no rendering submission is needed.
    /// @return False when a frame must record or retire a pending texture upload.
    bool TryPumpStartupDelayedActions();

    /**
     * Destructor of the editor
     */
    ~Editor();
    bool PrepareForClose();

    /**
     * Handle panels creation and canvas binding
     */
    void SetupUI();

    // Creates the native-window host for torn-out panels and installs the dock callbacks that route
    // a released tab into its own window.
    void SetupFloatingWindows();

    /**
     * Prepare the frame (Inputs update, screen clearing)
     */
    void PreUpdate();
    void BeginProfilerFrame();

    /**
     * Editor main loop.
     * Render the scene, update panels...
     * @param p_deltaTime
     */
    void Update(float p_deltaTime);
    void LogNextUpdateStages();

    /**
     * Handle editor global shortcuts
     */
    void HandleGlobalShortcuts();
    EditorInputRoute GetInputRoute();
    void RegisterShortcutContexts();
    void RegisterEditorCommands();
    void RegisterPanelCommands();
    void ApplyStartupValidationDirectives();
    void RestoreStartupScene();
    void RefreshProjectAssetBrowser();
    void PrepareProjectAssetWatchersForStartup();
    void AdoptStartupAssetWatchers(
        AssetFileWatcher engineAssetsWatcher,
        AssetFileWatcher projectAssetsWatcher);
    NLS::Editor::StartupWatcherPreimportResult RunStartupWatcherPreimport(
        const NLS::Editor::StartupAssetPreimportProgressSink& progressSink = {});
    NLS::Editor::StartupWatcherPreimportResult CompleteStartupWatcherPreimportGate(
        const NLS::Editor::StartupAssetPreimportProgressSink& progressSink = {});
    void OpenStartupWatcherPreimportGateDeferred();
    void RememberLastOpenedScene(const std::string& p_scenePath);
    void RefreshProfilerRecordingState();
    bool IsProfilerRecordingEnabled();
    void DeferStartupSceneViewRenderForNextFrame();
    void UpdateValidationSceneCameraMotion();
    void UpdateValidationTimelineTraceExport();
    void UpdateThumbnailTelemetrySummaryExport();
    // Drives the --editor-validation-dock-drag-replay run: presses a tab, moves into a pane, holds so
    // the drag preview is observable, then releases outside the workspace to detach the tab.
    void AdvanceValidationDockDragReplay();
    [[nodiscard]] bool IsCameraPerformanceWarmupReady() const;
    void BeginCameraPerformanceMeasurement();
    uint32_t GetValidationCameraForwardCompletedFrames() const;
    bool WasLastSceneViewThreadedFramePublished() const;
    bool WasCameraPerformanceViewThreadedFramePublished() const;
    std::pair<uint16_t, uint16_t> GetSceneViewSafeSize() const;
    std::pair<uint16_t, uint16_t> GetCameraPerformanceViewSafeSize() const;
    [[nodiscard]] Render::FrameInfo GetSceneViewCumulativeFrameInfo() const;
    [[nodiscard]] Render::FrameInfo GetCameraPerformanceViewCumulativeFrameInfo() const;

    /**
     * Update the current editor mode
     * @param p_deltaTime
     */
    void UpdateCurrentEditorMode(float p_deltaTime);

    /**
     * Apply the play mode logic
     * @param p_deltaTime
     */
    void UpdatePlayMode(float p_deltaTime);

    /**
     * Apply the edit mode logic
     * @param p_deltaTime
     */
    void UpdateEditMode(float p_deltaTime);

    /**
     * Update editor panels
     * @param p_deltaTime
     */
    void UpdateEditorPanels(float p_deltaTime);

    /**
     * Update every view (Scene View, Game View, Asset View) before UI drawing.
     * Rendering happens during panel draw once the current ImGui layout is known.
     * @param p_deltaTime
     */
    void UpdateViews(float p_deltaTime);

    /**
     * Publish the retained editor canvas to the swapchain overlay
     * @param p_deltaTime
     */
    void RenderEditorUI(float p_deltaTime);

    float GetCurrentFrameRate() const;
    float GetCurrentDeltaTime() const;
    void OpenConsole();
    void SyncConsoleSettings();
    SceneBakingService& GetSceneBakingService() { return m_bakingService; }

    /**
     * Actually render the scene (Buffer swapping)
     * and clear input events
     */
    void PostUpdate();

private:
    /// @brief Applies the resolved cursor after all workspace input has been routed.
    void SyncCursor();
    bool m_closePrepared=false;
	uint64_t m_elapsedFrames = 0;
	uint64_t m_sceneSourcePathChangedListener = 0;
	uint64_t m_sceneLoadListener = 0;
	uint64_t m_editorModeChangedListener = 0;
        uint64_t m_consolePlayListener = 0;
        uint64_t m_consoleBuildListener = 0;
    uint64_t m_windowFilesDroppedListener = 0;
        uint64_t m_profilerPlayListener = 0;
        // Long-lived asset-pipeline stage capture feeding the Profiler panel's
        // FileIO counters (installed in SetupUI, removed at shutdown).
        std::unique_ptr<NLS::Base::PerformanceStageStats> m_profilerStageStats;
        std::unique_ptr<NLS::Base::PerformanceStageStatsCapture> m_profilerStageCapture;
        std::map<std::string, double> m_lastStageTotalsUs;
    PresentedFrameRate m_presentedFrameRate;
    float m_currentDeltaTime = 0.0f;
    float m_currentFrameRate = 0.0f;
    uint64_t m_thumbnailTelemetryFrameSerial = 0u;
    std::filesystem::path m_validationTracePath;
    bool m_validationTraceExportStarted = false;
    bool m_validationTraceExportFinished = false;
    uint32_t m_validationProfilerFrameSerial = 0u;
    bool m_validationScreenshotDone = false;
    // Interactive Profiler screenshot request awaiting a completed view
    // render target; retried once per frame (see BeginProfilerFrame).
    bool m_screenshotCapturePending = false;
    uint32_t m_screenshotCaptureAttempts = 0u;
    std::filesystem::path m_pendingInteractiveScreenshotPath;
    int m_dockDragReplayStep = 0;
    uint32_t m_dockDragReplayHold = 0u;
    bool m_dockDragReplayDone = false;
    std::string m_dockDragReplayPanel;
    bool m_validationCameraMotionPendingForFrame = false;
    uint32_t m_validationCameraForwardCompletedFrames = 0u;
    // Oscillation benchmark state: accumulated offset and current sweep direction.
    bool m_validationCameraOscillationStarted = false;
    float m_validationCameraOscillationOffset = 0.0f;
    float m_validationCameraOscillationDirection = 1.0f;
    bool m_cameraPerformanceMeasurementStarted = false;
    std::chrono::steady_clock::time_point m_lastThumbnailTelemetrySummaryWriteTime {};
    bool m_thumbnailTelemetrySummaryWriteAttemptLogged = false;
    bool m_logNextUpdateStages = false;
    bool m_tracyWasConnected = false;
    float m_fixedAccumulator = 0.0f;
    double m_scriptTime = 0.0;
    double m_scriptUnscaledTime = 0.0;
    uint64_t m_scriptFrameIndex = 0;
    uint64_t m_scriptFixedFrameIndex = 0;
    std::chrono::steady_clock::time_point m_nextLayoutAutosave =
        std::chrono::steady_clock::now() + std::chrono::minutes(1);
    EditorWindowRoot m_editorViewHost;
    Context& m_context;
    // Panels may cancel document edits during destruction.
    EditorUndoService m_undoService;
    SceneBakingService m_bakingService;
    PanelsManager	m_panelsManager;
	EditorActions	m_editorActions;
	EditorShortcutService m_shortcutService;
    std::unique_ptr<NLS::Editor::EditorExtensionAdapter> m_pluginExtensions;
    bool m_inputUpdatePending = false;
	// Presents the retained game UI of the edited scene inside the Game View.
	EditorUiOverlayPresenter m_uiOverlayPresenter;
	// Torn-out panels hosted in their own native windows, each with its own swapchain.
	std::unique_ptr<NLS::Editor::EditorFloatingWindows> m_floatingWindows;
	// One native child window + swapchain per workspace DockArea (Windows only).
	std::unique_ptr<NLS::Editor::NativeDockAreaHost> m_nativeDockAreas;
	// Owned top-level popup windows that can cover the DockArea child HWNDs.
	std::unique_ptr<NLS::Editor::EditorPopupWindows> m_popupWindows;
	EditorCanvasInput m_canvasInput;
	// One active asset payload shared by the asset browser, the dock and the scene view.
	EditorDragAndDrop m_editorDragAndDrop;
    EditorCursorState m_cursorState;
    // Last pointer position in main-window host coordinates, fed by both the main window and the
    // floating windows so a drag that starts in either uses the right origin.
    Maths::Vector2 m_globalPointerPosition{};
	bool m_historyFrozenForPlayMode = false;
    std::unique_ptr<NLS::Editor::EditorAutomationModule> m_aiAutomation;
    bool m_progressiveStartupResources = true;
    bool m_startupSceneLoaded = false;
};
} // namespace Editor
} // namespace NLS
