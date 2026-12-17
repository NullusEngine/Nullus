#include "Core/EditorLaunchArgs.h"
#include "Core/EditorValidationFlags.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>

#include "Rendering/Settings/GraphicsBackendUtils.h"

namespace NLS::Editor
{
    bool TryParseBooleanFlagValue(const std::string& value, bool& result)
    {
        if (value == "1" || value == "true" || value == "TRUE" || value == "on" || value == "ON")
        {
            result = true;
            return true;
        }
        if (value == "0" || value == "false" || value == "FALSE" || value == "off" || value == "OFF")
        {
            result = false;
            return true;
        }
        return false;
    }

    void PrintUsage(const char* executableName)
    {
        std::printf("Usage: %s [options] [project_path]\n", executableName);
        std::printf("\nOptions:\n");
        std::printf("  --backend <name>, -b <name>  Specify the graphics backend for this platform\n");
        std::printf("  --renderdoc                  Enable RenderDoc debugging\n");
        std::printf("  --no-renderdoc               Disable RenderDoc debugging\n");
        std::printf("  --capture-after-frames <N>   Automatically capture frame after N presents\n");
        std::printf("  --editor-prewarm-assets      Import project assets and exit without opening the editor\n");
        std::printf("  --editor-collect-artifacts-gc  Delete unreferenced artifact files older than 24h and exit\n");
        std::printf("  --editor-collect-artifacts-gc-dry-run  Report GC candidates without deleting\n");
        std::printf("  --editor-dx12-debug-layer    Enable DX12 validation in Debug builds (slower startup)\n");
        std::printf("  --editor-startup-resource-pipeline <async|legacy|pipelined>  Windows defaults to pipelined; other platforms to async\n");
        std::printf("  --editor-validation-focus-view <scene|game>  Focus a view during startup validation\n");
        std::printf("  --editor-validation-exclusive-view <scene|game>  Close the other view during startup validation\n");
        std::printf("  --editor-validation-open-profiler  Open Profiler during startup validation\n");
        std::printf("  --editor-validation-open-ecs-baking  Open ECS Baking during startup validation\n");
        std::printf("  --editor-validation-open-icon-browser  Open Icon Browser during startup validation\n");
        std::printf("  --editor-validation-trace-frames <N>  Export TimelineProfiler trace for N validation frames\n");
        std::printf("  --editor-validation-select-gameobject <name>  Select a GameObject during startup validation\n");
std::printf("  --editor-validation-select-asset <path>  Select an asset during startup validation\n");
        std::printf("  --editor-validation-camera-forward-frames <N>  Move Scene View camera forward for N fixed-step frames\n");
        std::printf("  --editor-camera-performance-output <path>  Write low-overhead Scene View camera benchmark JSON\n");
        std::printf("  --editor-camera-performance-normal-views  Keep normal view layout during the benchmark\n");
        std::printf("  --editor-camera-performance-stationary  Keep the Scene View camera fixed during the benchmark\n");
        std::printf("  --editor-camera-performance-oscillate  Oscillate the Scene View camera so LOD cross-fades stay active\n");
        std::printf("  --editor-camera-performance-warmup-frames <N>  Set benchmark warm-up frames (default 30)\n");
        std::printf("  --editor-camera-performance-frames <N>  Set benchmark measured frames (default 300)\n");
        std::printf("  --editor-camera-performance-settle-frames <N>  Capture N static frames after camera motion (default 0)\n");
	        std::printf("  --editor-validation-create-asset <path>  Create an asset instance during startup validation\n");
	        std::printf("  --editor-validation-asset-browser-folder <path>  Select an Asset Browser folder during startup validation\n");
	        std::printf("  --editor-validation-disable-hzb-occlusion  Disable HZB occlusion for A/B validation\n");
        std::printf("  --editor-validation-occlusion-stack <N>  Create N overlapping cubes for occlusion validation\n");
        std::printf("  --editor-validation-scene-readback-output <path>  Write Scene View render target PNG during validation\n");
        std::printf("  --editor-validation-screenshot-output <path>  Write one Profiler swapchain screenshot PNG during validation\n");
        std::printf("  --editor-validation-scene-readback-summary <path>  Write Scene View readback summary during validation\n");
        std::printf("  --editor-validation-prefab-drag-proxy-summary <path>  Write Scene View prefab drag proxy summary during validation\n");
        std::printf("  --editor-thumbnail-telemetry-summary <path>  Write thumbnail telemetry summary on editor shutdown\n");
        std::printf("  --editor-thumbnail-resident <0|1>  Enable resident prefab thumbnail source\n");
        std::printf("  --editor-thumbnail-proxy-pool <0|1>  Enable preview proxy pool\n");
        std::printf("  --editor-thumbnail-atlas <0|1>  Enable decoded thumbnail atlas\n");
        std::printf("  --editor-thumbnail-readback-ring <0|1>  Enable GPU readback ring\n");
        std::printf("  --editor-thumbnail-adaptive-budget <0|1>  Enable adaptive thumbnail budget\n");
        std::printf("  --editor-thumbnail-lanes <0|1>  Enable explicit thumbnail lanes\n");
        std::printf("  --editor-thumbnail-cache-root <path>  Override thumbnail cache root\n");
        std::printf("  --editor-validation-scene-camera <pos;rot>  Force Scene View camera, e.g. 1,2,3;10,20,30\n");
        std::printf("  --editor-validation-gizmo-drag-replay  Replay a Scene View axis drag transaction through InputSystem\n");
        std::printf("  --editor-validation-dock-drag-replay  Drag a workspace tab into a native window and back to the left edge through the editor host\n");
        std::printf("  --editor-log-render-draw-path  Log renderer draw/package diagnostics\n");
        std::printf("  --editor-log-scene-camera-input  Log Scene View input and camera movement diagnostics\n");
        std::printf("  --help, -h                  Show this help message\n");
        std::printf("\nArguments:\n");
        std::printf("  project_path   Path to .nullus project file or project directory (required)\n");
        std::printf("\nExamples:\n");
        std::printf("  %s MyProject.nullus                       # Open project with default backend\n", executableName);
        std::printf(
            "  %s -b %s MyProject.nullus                # Open with the platform backend\n",
            executableName,
            Render::ToString(Render::GetPhase1RequiredRuntimeBackend()));
        std::printf("  %s --renderdoc MyProject.nullus            # Enable RenderDoc and open project\n", executableName);
        std::printf("  %s --capture-after-frames 60 MyProject.nullus  # Auto-capture after 60 frames\n", executableName);
    }

    ParsedEditorLaunchArgs ParseEditorArgs(int argc, char** argv)
    {
        ParsedEditorLaunchArgs parsed;
        bool editorCameraPerformanceOutputSpecified = false;
        bool editorCameraPerformanceNormalViews = false;
        bool editorCameraPerformanceStationary = false;
        for (int i = 1; i < argc; ++i)
        {
            const std::string arg = argv[i];
            if ((arg == "--backend" || arg == "-b") && i + 1 < argc)
            {
                const std::string backendName = argv[++i];
                parsed.backendOverride = Render::TryParseGraphicsBackend(backendName);
                if (!parsed.backendOverride.has_value())
                {
                    std::fprintf(stderr, "[main] Unknown graphics backend: %s\n", backendName.c_str());
                    std::fprintf(
                        stderr,
                        "[main] Supported backend during phase 1: %s\n",
                        Render::ToString(Render::GetPhase1RequiredRuntimeBackend()));
                    parsed.hasError = true;
                    return parsed;
                }

                if (const auto restriction =
                    Render::GetPhase1BackendSelectionRestrictionMessage(parsed.backendOverride.value(), "Editor CLI");
                    restriction.has_value())
                {
                    std::fprintf(stderr, "[main] %s\n", restriction->c_str());
                    parsed.hasError = true;
                    return parsed;
                }
            }
            else if (arg == "--renderdoc")
            {
                parsed.renderDocSettings.enabled = true;
                parsed.hasRenderDocOverride = true;
            }
            else if (arg == "--no-renderdoc")
            {
                parsed.renderDocSettings.enabled = false;
                parsed.hasRenderDocOverride = true;
            }
            else if (arg == "--capture-after-frames" && i + 1 < argc)
            {
                try
                {
                    const uint32_t frames = static_cast<uint32_t>(std::stoul(argv[++i]));
                    parsed.renderDocSettings.startupCaptureAfterFrames = frames;
                    parsed.renderDocSettings.enabled = true;
                    parsed.hasRenderDocOverride = true;
                }
                catch (...)
                {
                    std::fprintf(stderr, "[main] Invalid value for --capture-after-frames: %s\n", argv[i]);
                    parsed.hasError = true;
                    return parsed;
                }
            }
            else if (arg == "--editor-prewarm-assets")
            {
                parsed.prewarmAssetsOnly = true;
            }
            else if (arg == "--editor-collect-artifacts-gc")
            {
                parsed.collectArtifactsGcOnly = true;
            }
            else if (arg == "--editor-collect-artifacts-gc-dry-run")
            {
                parsed.collectArtifactsGcOnly = true;
                parsed.artifactsGcDryRun = true;
            }
            else if (arg == "--editor-dx12-debug-layer")
            {
                parsed.dx12DebugLayer = true;
            }
            else if (arg == "--editor-startup-resource-pipeline" && i + 1 < argc)
            {
                const std::string value = argv[++i];
                if (value == "async")
                    parsed.startupResourcePipeline = StartupResourcePipeline::Async;
                else if (value == "legacy")
                    parsed.startupResourcePipeline = StartupResourcePipeline::Legacy;
                else if (value == "pipelined")
                    parsed.startupResourcePipeline = StartupResourcePipeline::Pipelined;
                else
                {
                    std::fprintf(
                        stderr,
                        "[main] Invalid value for --editor-startup-resource-pipeline: %s\n",
                        value.c_str());
                    parsed.hasError = true;
                    return parsed;
                }
            }
            else if (arg == "--editor-validation-scene-camera" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationSceneCamera = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-focus-view" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationFocusView = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-exclusive-view" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationExclusiveView = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-open-profiler")
            {
                parsed.diagnosticsSettings.editorValidationOpenProfiler = true;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-open-icon-browser")
            {
                parsed.diagnosticsSettings.editorValidationOpenIconBrowser = true;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-open-ecs-baking")
            {
                parsed.diagnosticsSettings.editorValidationOpenECSBaking = true;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-trace-frames" && i + 1 < argc)
            {
                try
                {
                    parsed.diagnosticsSettings.editorValidationTimelineTraceFrames =
                        static_cast<uint32_t>(std::stoul(argv[++i]));
                    parsed.diagnosticsSettings.editorValidationOpenProfiler = true;
                    parsed.hasDiagnosticsOverride = true;
                }
                catch (...)
                {
                    std::fprintf(stderr, "[main] Invalid value for --editor-validation-trace-frames: %s\n", argv[i]);
                    parsed.hasError = true;
                    return parsed;
                }
            }
            else if (arg == "--editor-validation-select-gameobject" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationSelectGameObject = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-gizmo-drag-replay")
            {
                parsed.diagnosticsSettings.editorValidationGizmoDragReplay = true;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-dock-drag-replay")
            {
                ValidationDockDragReplay() = true;
            }
            else if (arg == "--editor-validation-select-asset" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationSelectAsset = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
	        else if (arg == "--editor-validation-camera-forward-frames" && i + 1 < argc)
	        {
	            try
	            {
	                parsed.diagnosticsSettings.editorValidationCameraForwardFrames =
	                    static_cast<uint32_t>(std::stoul(argv[++i]));
	                parsed.hasDiagnosticsOverride = true;
	            }
	            catch (...)
	            {
	                std::fprintf(
	                    stderr,
	                    "[main] Invalid value for --editor-validation-camera-forward-frames: %s\n",
	                    argv[i]);
	                parsed.hasError = true;
	                return parsed;
	            }
	        }
            else if (arg == "--editor-camera-performance-normal-views")
            {
                editorCameraPerformanceNormalViews = true;
            }
            else if (arg == "--editor-camera-performance-stationary")
            {
                editorCameraPerformanceStationary = true;
            }
            else if (arg == "--editor-camera-performance-oscillate")
            {
                // Keeps the camera moving back and forth across LOD thresholds so
                // dithered cross-fades stay active for the whole measured window.
                parsed.diagnosticsSettings.editorValidationCameraOscillate = true;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-camera-performance-output" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorCameraPerformanceOutput = argv[++i];
                parsed.hasDiagnosticsOverride = true;
                editorCameraPerformanceOutputSpecified = true;
            }
            else if (arg == "--editor-camera-performance-warmup-frames" && i + 1 < argc)
            {
                try
                {
                    parsed.diagnosticsSettings.editorCameraPerformanceWarmupFrames =
                        static_cast<uint32_t>(std::stoul(argv[++i]));
                    parsed.hasDiagnosticsOverride = true;
                }
                catch (...)
                {
                    std::fprintf(stderr, "[main] Invalid value for --editor-camera-performance-warmup-frames: %s\n", argv[i]);
                    parsed.hasError = true;
                    return parsed;
                }
            }
            else if (arg == "--editor-camera-performance-frames" && i + 1 < argc)
            {
                try
                {
                    parsed.diagnosticsSettings.editorCameraPerformanceFrames =
                        static_cast<uint32_t>(std::stoul(argv[++i]));
                    parsed.hasDiagnosticsOverride = true;
                }
                catch (...)
                {
                    std::fprintf(stderr, "[main] Invalid value for --editor-camera-performance-frames: %s\n", argv[i]);
                    parsed.hasError = true;
                    return parsed;
                }
            }

            else if (arg == "--editor-camera-performance-settle-frames" && i + 1 < argc)
            {
                try
                {
                    const auto value = std::stoul(argv[++i]);
                    if (value > std::numeric_limits<uint32_t>::max())
                        throw std::out_of_range("uint32_t overflow");
                    parsed.diagnosticsSettings.editorCameraPerformanceSettleFrames =
                        static_cast<uint32_t>(value);
                    parsed.hasDiagnosticsOverride = true;
                }
                catch (...)
                {
                    std::fprintf(stderr, "[main] Invalid value for --editor-camera-performance-settle-frames: %s\n", argv[i]);
                    parsed.hasError = true;
                    return parsed;
                }
            }
	            else if (arg == "--editor-validation-create-asset" && i + 1 < argc)
	            {
	                parsed.diagnosticsSettings.editorValidationCreateAsset = argv[++i];
	                parsed.hasDiagnosticsOverride = true;
	            }
	            else if (arg == "--editor-validation-asset-browser-folder" && i + 1 < argc)
	            {
	                parsed.diagnosticsSettings.editorValidationAssetBrowserFolder = argv[++i];
	                parsed.hasDiagnosticsOverride = true;
	            }
	            else if (arg == "--editor-validation-disable-hzb-occlusion")
            {
                parsed.diagnosticsSettings.editorValidationDisableHZBOcclusion = true;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-occlusion-stack" && i + 1 < argc)
            {
                try
                {
                    parsed.diagnosticsSettings.editorValidationOcclusionStackCount =
                        static_cast<uint32_t>(std::stoul(argv[++i]));
                    parsed.hasDiagnosticsOverride = true;
                }
                catch (...)
                {
                    std::fprintf(stderr, "[main] Invalid value for --editor-validation-occlusion-stack: %s\n", argv[i]);
                    parsed.hasError = true;
                    return parsed;
                }
            }
            else if (arg == "--editor-validation-scene-readback-output" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationSceneReadbackOutput = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-screenshot-output" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationScreenshotOutput = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-scene-readback-summary" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationSceneReadbackSummary = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-validation-prefab-drag-proxy-summary" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorValidationPrefabDragProxySummaryOutput = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-thumbnail-telemetry-summary" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorThumbnailTelemetrySummaryOutput = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (
                (arg == "--editor-thumbnail-resident" ||
                 arg == "--editor-thumbnail-proxy-pool" ||
                 arg == "--editor-thumbnail-atlas" ||
                 arg == "--editor-thumbnail-readback-ring" ||
                 arg == "--editor-thumbnail-adaptive-budget" ||
                 arg == "--editor-thumbnail-lanes") &&
                i + 1 < argc)
            {
                bool value = false;
                if (!TryParseBooleanFlagValue(argv[++i], value))
                {
                    std::fprintf(stderr, "[main] Invalid boolean value for %s: %s\n", arg.c_str(), argv[i]);
                    parsed.hasError = true;
                    return parsed;
                }
                if (arg == "--editor-thumbnail-resident")
                    parsed.diagnosticsSettings.editorThumbnailResidentPrefabPreview = value;
                else if (arg == "--editor-thumbnail-proxy-pool")
                    parsed.diagnosticsSettings.editorThumbnailPreviewProxyPool = value;
                else if (arg == "--editor-thumbnail-atlas")
                    parsed.diagnosticsSettings.editorThumbnailAtlas = value;
                else if (arg == "--editor-thumbnail-readback-ring")
                    parsed.diagnosticsSettings.editorThumbnailReadbackRing = value;
                else if (arg == "--editor-thumbnail-adaptive-budget")
                    parsed.diagnosticsSettings.editorThumbnailAdaptiveBudget = value;
                else
                    parsed.diagnosticsSettings.editorThumbnailExplicitLanes = value;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-thumbnail-cache-root" && i + 1 < argc)
            {
                parsed.diagnosticsSettings.editorThumbnailCacheRoot = argv[++i];
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-log-scene-camera-input")
            {
                parsed.diagnosticsSettings.editorLogSceneCameraInput = true;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--editor-log-render-draw-path")
            {
                parsed.diagnosticsSettings.logRenderDrawPath = true;
                parsed.diagnosticsSettings.dx12LogFrameFlow = true;
                parsed.hasDiagnosticsOverride = true;
            }
            else if (arg == "--help" || arg == "-h")
            {
                parsed.showHelp = true;
                return parsed;
            }
            else if (arg.rfind("-", 0) != 0)
            {
                parsed.projectPathArgument = arg;
            }
            else
            {
                std::fprintf(stderr, "[main] Unknown option: %s\n", arg.c_str());
                parsed.hasError = true;
                return parsed;
            }
        }
        if (editorCameraPerformanceOutputSpecified)
        {
            const auto warmupFrames = parsed.diagnosticsSettings.editorCameraPerformanceWarmupFrames;
            const auto measuredFrames = parsed.diagnosticsSettings.editorCameraPerformanceFrames;
            if (parsed.diagnosticsSettings.editorCameraPerformanceOutput.empty())
            {
                std::fprintf(stderr, "[main] --editor-camera-performance-output requires a non-empty path.\n");
                parsed.hasError = true;
                return parsed;
            }
            if (warmupFrames == 0u || measuredFrames == 0u)
            {
                std::fprintf(stderr, "[main] Editor camera performance frame counts must be greater than zero.\n");
                parsed.hasError = true;
                return parsed;
            }
            if (warmupFrames > std::numeric_limits<uint32_t>::max() - measuredFrames)
            {
                std::fprintf(stderr, "[main] Editor camera performance frame count sum overflows uint32.\n");
                parsed.hasError = true;
                return parsed;
            }
            if (parsed.diagnosticsSettings.editorValidationOpenProfiler ||
                parsed.diagnosticsSettings.editorValidationTimelineTraceFrames != 0u)
            {
                std::fprintf(stderr, "[main] Editor camera performance mode cannot run with Profiler or Timeline trace.\n");
                parsed.hasError = true;
                return parsed;
            }

            if (parsed.diagnosticsSettings.editorValidationFocusView.empty())
                parsed.diagnosticsSettings.editorValidationFocusView = "scene";
            if (parsed.diagnosticsSettings.editorValidationExclusiveView.empty() && !editorCameraPerformanceNormalViews)
            {
                parsed.diagnosticsSettings.editorValidationExclusiveView =
                    parsed.diagnosticsSettings.editorValidationFocusView;
            }

            // Scene View camera motion gives the historical benchmark a moving
            // view. Game View uses the scene camera and measures a steady frame
            // window instead; the Application gate still owns warmup and sample
            // boundaries in both modes.
            const std::string normalizedFocus = [&parsed]()
            {
                std::string value = parsed.diagnosticsSettings.editorValidationFocusView;
                std::transform(
                    value.begin(),
                    value.end(),
                    value.begin(),
                    [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                return value;
            }();
            if (parsed.diagnosticsSettings.editorValidationCameraOscillate)
            {
                // The oscillating mode owns the camera; a fixed number of forward
                // frames would leave it still during the measurement window.
                parsed.diagnosticsSettings.editorValidationCameraForwardFrames = 0u;
            }
            else if (editorCameraPerformanceStationary)
            {
                parsed.diagnosticsSettings.editorValidationCameraForwardFrames = 0u;
            }
            else if (normalizedFocus == "scene" || normalizedFocus == "sceneview" ||
                normalizedFocus == "scene-view")
            {
                parsed.diagnosticsSettings.editorValidationCameraForwardFrames =
                    warmupFrames + measuredFrames;
            }
        }
        return parsed;
    }
}
