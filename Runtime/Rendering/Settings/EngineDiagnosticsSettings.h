#pragma once

#include <cstdint>
#include <string>

#include "RenderDef.h"

namespace NLS::Render
{
    struct NLS_RENDER_API RenderDocSettings
    {
        bool enabled = false;
        bool autoOpenReplayUI = false;
        uint32_t startupCaptureAfterFrames = 0;
        std::string captureDirectory;
        std::string captureLabel;
    };

    struct NLS_RENDER_API EngineDiagnosticsSettings
    {
        bool logRenderDrawPath = false;
        /**
         * Emits one profiler zone per replayed RHI command.
         *
         * Off by default. Each zone copies the profiler's destination list,
         * allocates its name and source-function strings and takes the global
         * profiler lock, so a normal frame - which replays thousands of bind and
         * draw commands - would pay more for the instrumentation than for the
         * commands it measures. Turn it on only to attribute cost to individual
         * commands on an otherwise idle frame.
         */
        bool profileEveryRhiCommand = false;
        bool diagSkipSkyboxDraw = false;
        bool logMaterialBindings = false;
        bool dx12LogMessages = false;
        bool dx12LogFrameFlow = false;
        bool logEditorFps = false;
        bool editorGridSkipPlane = false;
        bool editorGridSkipAxes = false;
        bool editorDisableGridPass = false;
        bool editorDisableDebugCamerasPass = false;
        bool editorDisableDebugLightsPass = false;
        bool editorDisableDebugGameObjectPass = false;
        bool editorDisableDebugDrawPass = false;
        bool editorDisablePickingPass = false;
        bool editorLogScenePicking = false;
        bool editorLogSceneCameraInput = false;
        bool editorValidationOpenProfiler = false;
        // Opens the ECS baking panel during startup validation.
        //
        // That panel is registered closed, so a run that does not ask for it never draws it -- which
        // means a migration of it could be compiled and never once executed. This switch is what
        // makes it reachable from a validation run.
        bool editorValidationOpenECSBaking = false;
        // Opens the icon browser during startup validation, for the same reason: it is registered
        // closed, so a migration of it would otherwise be compiled and never executed.
        bool editorValidationOpenIconBrowser = false;
        uint32_t editorValidationTimelineTraceFrames = 0u;
        bool editorValidationDisableHZBOcclusion = false;
        uint32_t editorValidationOcclusionStackCount = 0u;
        std::string editorValidationFocusView;
        std::string editorValidationExclusiveView;
        std::string editorValidationSelectGameObject;
        bool editorValidationGizmoDragReplay = false;
    // Selects an asset so the Inspector is driven by a non-GameObject target. The component path and
    // the asset path reach the property panel through different callbacks, and only the asset one goes
    // through DrawPropertiesImpl -- without this that code cannot be reached from a validation run.
    std::string editorValidationSelectAsset;
        std::string editorValidationSceneCamera;
        uint32_t editorValidationCameraForwardFrames = 0u;
        // Oscillate the Scene View camera along its forward axis instead of moving
        // one way. Used by benchmarks that need LOD thresholds crossed repeatedly so
        // dithered cross-fades stay active across the measured window.
        bool editorValidationCameraOscillate = false;
        std::string editorCameraPerformanceOutput;
        uint32_t editorCameraPerformanceWarmupFrames = 30u;
        uint32_t editorCameraPerformanceFrames = 300u;
		uint32_t editorCameraPerformanceSettleFrames = 0u;
	        std::string editorValidationCreateAsset;
	        std::string editorValidationAssetBrowserFolder;
	        std::string editorValidationSceneReadbackOutput;
        std::string editorValidationSceneReadbackSummary;
        std::string editorValidationPrefabDragProxySummaryOutput;
        std::string editorThumbnailTelemetrySummaryOutput;
        // Asset Browser thumbnail feature switches. These are diagnostic
        // overrides and do not participate in visual cache identity.
        bool editorThumbnailResidentPrefabPreview = true;
        bool editorThumbnailPreviewProxyPool = false;
        bool editorThumbnailAtlas = false;
        bool editorThumbnailReadbackRing = false;
        bool editorThumbnailAdaptiveBudget = true;
        // Explicit lanes remain available through the diagnostic flag, but the
        // matched Release A/B currently shows a visible 90%-fill regression;
        // keep the legacy selector as the production default until that tail
        // is resolved.
        bool editorThumbnailExplicitLanes = false;
        std::string editorThumbnailCacheRoot;
        // Writes one Profiler screenshot (Game/Scene view render-target
        // readback) to this PNG path during startup validation, so the capture chain can
        // be exercised headlessly. Combine with
        // --editor-validation-trace-frames to also bound the run length.
        // Kept last so existing member offsets stay stable.
        std::string editorValidationScreenshotOutput;
    };
}
