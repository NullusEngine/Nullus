#pragma once

#include "Reflection/Macros.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Rendering/LargeSceneSettings.h"
#include "Rendering/Settings/EngineDiagnosticsSettings.h"
#include "Settings/EditorSettingsRegistry.h"
#include "Core/GameViewPresentation.h"
#include "Core/SceneViewToolbarState.h"
#include "Project/Editor/Settings/EditorSettings.generated.h"

#include <Math/Color.h>
#include <Math/Vector3.h>
#include <string>

namespace NLS::Filesystem { class IniFile; }

namespace NLS::Editor
{
    ENUM(GameViewDisplayIndex)
    {
        Display1 = 0,
        Display2 = 1,
        Display3 = 2,
        Display4 = 3,
        Display5 = 4,
        Display6 = 5,
        Display7 = 6,
        Display8 = 7
    };

    STRUCT(EditorGameViewSettingsObject, Tag("SettingsProvider=editor.game-view|Editor/Game View|Game View|User"))
    {
        GENERATED_BODY()
        static EditorGameViewSettingsObject& Instance()
        {
            static EditorGameViewSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY() GameViewDisplayIndex display = GameViewDisplayIndex::Display1;
        PROPERTY() GameViewSizeMode sizeMode = GameViewSizeMode::FreeAspect;
        PROPERTY() int width = 1920;
        PROPERTY() int height = 1080;
        PROPERTY() bool fit = true;
        PROPERTY() float scale = 1.0f;
        PROPERTY() bool lowResolution = false;
        PROPERTY() bool maximizeOnPlay = false;
        PROPERTY() bool muteAudio = false;
        PROPERTY() bool editorShortcuts = false;
        PROPERTY() bool stats = false;
        PROPERTY() bool gizmos = false;
        PROPERTY() bool cameraGizmos = true;
        PROPERTY() bool lightGizmos = true;
        PROPERTY() bool colliderGizmos = true;
        PROPERTY() bool boundsGizmos = false;
        PROPERTY() bool warnNoCamera = true;
        PROPERTY() bool clearInEdit = true;
        PROPERTY() bool vsync = false;
        PROPERTY() Maths::Color playTint = Maths::Color(0.16f, 0.38f, 0.65f, 1.0f);
    };

    STRUCT(EditorConsoleSettingsObject, Tag("SettingsProvider=editor.console|Editor/Console|Console|User"))
    {
        GENERATED_BODY()
        static EditorConsoleSettingsObject& Instance()
        {
            static EditorConsoleSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY() bool clearOnPlay = true;
        PROPERTY() bool clearOnBuild = false;
        PROPERTY() bool clearOnRecompile = false;
        PROPERTY() bool collapse = false;
        PROPERTY() bool errorPause = false;
        PROPERTY() bool showTimestamp = true;
        PROPERTY() bool messages = true;
        PROPERTY() bool warnings = true;
        PROPERTY() bool errors = true;
        PROPERTY() bool csharp = true;
        PROPERTY() bool lua = true;
        PROPERTY() bool build = true;
        PROPERTY() int lineCount = 2;
        PROPERTY() float detailRatio = 0.30f;
        PROPERTY() int messageStack = 1;
        PROPERTY() int warningStack = 1;
        PROPERTY() int errorStack = 1;
    };

    STRUCT(EditorDebugDrawSettingsObject, Tag("SettingsProvider=editor.debug-draw|Editor/Debugging|Debug Draw|User"))
    {
        GENERATED_BODY()
        static EditorDebugDrawSettingsObject& Instance()
        {
            static EditorDebugDrawSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY()
        bool debugDrawEnabled = true;
        PROPERTY()
        bool debugDrawGrid = true;
        PROPERTY()
        bool debugDrawBounds = false;
        PROPERTY()
        bool debugDrawCamera = true;
        PROPERTY()
        bool debugDrawLighting = true;
        PROPERTY()
        float lightBillboardScale = 0.5f;
        PROPERTY()
        bool debugDrawCameraIcons = true;
        PROPERTY()
        bool debugDrawLightIcons = true;
        PROPERTY()
        bool icons3D = true;
        PROPERTY()
        bool fadeGizmos = false;
        PROPERTY(DisplayName("Gizmo Fade Size"), Range(2.0f, 10.0f))
        float gizmoFadeSize = 4.0f;
    };
}

namespace NLS::Editor
{
    STRUCT(EditorSceneViewSettingsObject, Tag("SettingsProvider=editor.scene-view|Editor/Scene View|Scene View|User"))
    {
        GENERATED_BODY()
        static EditorSceneViewSettingsObject& Instance()
        {
            static EditorSceneViewSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY(DisplayName("Draw Mode"), Tooltip("Shading, buffers, render paths, alpha, overdraw, mipmaps and material validation. Distance fields are session-only."))
        SceneViewDrawMode drawMode = SceneViewDrawMode::Shaded;
        PROPERTY(DisplayName("Show Grid"))
        bool showGrid = true;
        PROPERTY(DisplayName("Always Snap"))
        bool snapEnabled = false;
        PROPERTY(DisplayName("Scene Lighting"))
        bool sceneLighting = true;
        PROPERTY(DisplayName("Effects"))
        bool effectsEnabled = true;
        PROPERTY(DisplayName("Always Refresh"))
        bool alwaysRefresh = true;
        PROPERTY(DisplayName("Post Processing"))
        bool postProcessing = true;
        PROPERTY(DisplayName("Scene Visibility"))
        bool sceneVisibility = true;
        PROPERTY(DisplayName("Show Skybox"))
        bool showSkybox = true;
        PROPERTY(DisplayName("Show Particles"))
        bool showParticles = true;
        PROPERTY(DisplayName("Show Gizmos"))
        bool showGizmos = true;
        PROPERTY(DisplayName("Camera Gizmos"))
        bool showCameras = true;
        PROPERTY(DisplayName("Light Gizmos"))
        bool showLights = true;
        PROPERTY(DisplayName("Camera Icons"))
        bool showCameraIcons = true;
        PROPERTY(DisplayName("Light Icons"))
        bool showLightIcons = true;
        PROPERTY(DisplayName("3D Icons"))
        bool icons3D = true;
        PROPERTY(DisplayName("Fade Gizmos"))
        bool fadeGizmos = false;
        PROPERTY(DisplayName("Gizmo Fade Size"), Range(2.0f, 10.0f))
        float gizmoFadeSize = 4.0f;
        PROPERTY(DisplayName("Selection Wire"))
        bool showSelectionWire = false;
        PROPERTY(DisplayName("Bounds Gizmos"))
        bool showBounds = false;
        PROPERTY(DisplayName("Selection Outline"))
        bool showSelectionOutline = true;
        PROPERTY(DisplayName("Light Icon Size"), Range(0.01f, 5.0f))
        float lightBillboardScale = 0.5f;
        PROPERTY(DisplayName("Dynamic Clipping"))
        bool cameraDynamicClipping = true;
        PROPERTY(DisplayName("Occlusion Culling"))
        bool cameraOcclusionCulling = false;
        PROPERTY(DisplayName("Camera Easing"))
        bool cameraEasing = true;
        PROPERTY(DisplayName("Camera Acceleration"))
        bool cameraAcceleration = true;
        PROPERTY(DisplayName("Minimum Camera Speed"), Range(0.01f, 1.98f))
        float cameraMinSpeed = 0.01f;
        PROPERTY(DisplayName("Maximum Camera Speed"), Range(0.02f, 2.0f))
        float cameraMaxSpeed = 2.0f;
        PROPERTY(DisplayName("Camera Easing Duration"), Range(0.1f, 2.0f))
        float cameraEasingDuration = 0.4f;
        PROPERTY(DisplayName("Camera Acceleration Speed"), Range(0.1f, 4.0f))
        float cameraAccelerationSpeed = 0.8f;
        PROPERTY(DisplayName("Camera Speed Modifier"), Range(1.1f, 25.0f))
        float cameraSpeedModifier = 5.0f;
        PROPERTY(DisplayName("Camera Field of View"), Range(1.0f, 179.0f))
        float cameraFov = 60.0f;
        PROPERTY(DisplayName("Camera Near Plane"), Range(0.001f, 1000.0f))
        float cameraNear = 0.03f;
        PROPERTY(DisplayName("Camera Far Plane"), Range(0.01f, 1000000.0f))
        float cameraFar = 10000.0f;
    };
}

namespace NLS::Editor
{
    STRUCT(EditorGeneralSettingsObject, Tag("SettingsProvider=editor.general|Editor/_General|General|User"))
    {
        GENERATED_BODY()
        static EditorGeneralSettingsObject& Instance()
        {
            static EditorGeneralSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        // Mirrors the editor theme kind; the Preferences panel writes through EditorStyle, and
        // the theme file is authoritative at startup, so this field is re-synced from it on
        // panel open.
        PROPERTY(DisplayName("Dark Theme"))
        bool darkTheme = true;
    };

    inline EditorDebugDrawSettingsObject BuildSceneViewDebugDrawSettings(const EditorSceneViewSettingsObject& view)
    {
        EditorDebugDrawSettingsObject result;
        // Grid and transform handles are independent of the Gizmos master switch.
        result.debugDrawEnabled = true;
        result.debugDrawGrid = view.showGrid;
        result.debugDrawBounds = view.showGizmos && view.showBounds;
        result.debugDrawCamera = view.showGizmos && view.showCameras;
        result.debugDrawLighting = view.showGizmos && view.showLights;
        result.debugDrawCameraIcons = view.showGizmos && view.showCameraIcons;
        result.debugDrawLightIcons = view.showGizmos && view.showLightIcons;
        result.icons3D = view.icons3D;
        result.fadeGizmos = view.fadeGizmos;
        result.gizmoFadeSize = view.gizmoFadeSize;
        result.lightBillboardScale = view.lightBillboardScale;
        return result;
    }

    STRUCT(EditorSceneToolSettingsObject, Tag("SettingsProvider=editor.scene-tools|Editor/Scene View|Scene Tools|User"))
    {
        GENERATED_BODY()
        static EditorSceneToolSettingsObject& Instance()
        {
            static EditorSceneToolSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY()
        float translationSnapUnit = 1.0f;
        PROPERTY(DisplayName("Link Move Axes"))
        bool linkMoveAxes = true;
        PROPERTY(DisplayName("Move Y"))
        float moveStepY = 1.0f;
        PROPERTY(DisplayName("Move Z"))
        float moveStepZ = 1.0f;
        PROPERTY(DisplayName("Grid Size"))
        Maths::Vector3 gridSpacing{1, 1, 1};
        PROPERTY(DisplayName("Link Grid Axes"))
        bool linkGridAxes = true;
        PROPERTY(DisplayName("Grid Plane"), Range(0, 2))
        int gridNormal = 1;
        PROPERTY(DisplayName("Grid Opacity"), Range(0.0f, 1.0f))
        float gridOpacity = 0.5f;
        PROPERTY(DisplayName("Grid Origin"))
        Maths::Vector3 gridOrigin{};
        PROPERTY(DisplayName("Absolute Grid Snapping"))
        bool gridSnapping = false;

        /// @brief Resolves linked move increments without changing saved per-axis values.
        /// @return Positive X, Y and Z translation increments.
        [[nodiscard]] Maths::Vector3 MoveSteps() const
        {
            return {translationSnapUnit, linkMoveAxes ? translationSnapUnit : moveStepY, linkMoveAxes ? translationSnapUnit : moveStepZ};
        }

        /// @brief Resolves the grid pitch for rendering and absolute snapping.
        /// @return Linked or independent grid step sizes in world units.
        [[nodiscard]] Maths::Vector3 GridSteps() const
        {
            return linkGridAxes ? Maths::Vector3{gridSpacing.x, gridSpacing.x, gridSpacing.x} : gridSpacing;
        }
        PROPERTY()
        float rotationSnapUnit = 15.0f;
        PROPERTY()
        float scalingSnapUnit = 1.0f;
    };
}

namespace NLS::Editor
{
    STRUCT(EditorRenderingSettingsObject, Tag("SettingsProvider=editor.rendering|Editor/Rendering|Rendering|User"))
    {
        GENERATED_BODY()
        static EditorRenderingSettingsObject& Instance()
        {
            static EditorRenderingSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY(
            DisplayName("Scene View Static Cache"),
            Tooltip("Skips Scene View rendering while camera, scene, and editor state are unchanged. Keep disabled when measuring real render performance."))
        bool enableSceneViewStaticFrameCache = false;
        PROPERTY(Tag("RequiresRestart"))
        bool enableLightGrid = true;
        PROPERTY(DisplayName("Rendering Layer 0"))
        std::string renderingLayer0 = "Default";
        PROPERTY(DisplayName("Rendering Layer 1"))
        std::string renderingLayer1 = "Rendering Layer 1";
        PROPERTY(DisplayName("Rendering Layer 2"))
        std::string renderingLayer2 = "Rendering Layer 2";
        PROPERTY(DisplayName("Rendering Layer 3"))
        std::string renderingLayer3 = "Rendering Layer 3";
        PROPERTY(DisplayName("Rendering Layer 4"))
        std::string renderingLayer4 = "Rendering Layer 4";
        PROPERTY(DisplayName("Rendering Layer 5"))
        std::string renderingLayer5 = "Rendering Layer 5";
        PROPERTY(DisplayName("Rendering Layer 6"))
        std::string renderingLayer6 = "Rendering Layer 6";
        PROPERTY(DisplayName("Rendering Layer 7"))
        std::string renderingLayer7 = "Rendering Layer 7";
        PROPERTY(DisplayName("Rendering Layer 8"))
        std::string renderingLayer8 = "Rendering Layer 8";
        PROPERTY(DisplayName("Rendering Layer 9"))
        std::string renderingLayer9 = "Rendering Layer 9";
        PROPERTY(DisplayName("Rendering Layer 10"))
        std::string renderingLayer10 = "Rendering Layer 10";
        PROPERTY(DisplayName("Rendering Layer 11"))
        std::string renderingLayer11 = "Rendering Layer 11";
        PROPERTY(DisplayName("Rendering Layer 12"))
        std::string renderingLayer12 = "Rendering Layer 12";
        PROPERTY(DisplayName("Rendering Layer 13"))
        std::string renderingLayer13 = "Rendering Layer 13";
        PROPERTY(DisplayName("Rendering Layer 14"))
        std::string renderingLayer14 = "Rendering Layer 14";
        PROPERTY(DisplayName("Rendering Layer 15"))
        std::string renderingLayer15 = "Rendering Layer 15";
        PROPERTY(DisplayName("Rendering Layer 16"))
        std::string renderingLayer16 = "Rendering Layer 16";
        PROPERTY(DisplayName("Rendering Layer 17"))
        std::string renderingLayer17 = "Rendering Layer 17";
        PROPERTY(DisplayName("Rendering Layer 18"))
        std::string renderingLayer18 = "Rendering Layer 18";
        PROPERTY(DisplayName("Rendering Layer 19"))
        std::string renderingLayer19 = "Rendering Layer 19";
        PROPERTY(DisplayName("Rendering Layer 20"))
        std::string renderingLayer20 = "Rendering Layer 20";
        PROPERTY(DisplayName("Rendering Layer 21"))
        std::string renderingLayer21 = "Rendering Layer 21";
        PROPERTY(DisplayName("Rendering Layer 22"))
        std::string renderingLayer22 = "Rendering Layer 22";
        PROPERTY(DisplayName("Rendering Layer 23"))
        std::string renderingLayer23 = "Rendering Layer 23";
        PROPERTY(DisplayName("Rendering Layer 24"))
        std::string renderingLayer24 = "Rendering Layer 24";
        PROPERTY(DisplayName("Rendering Layer 25"))
        std::string renderingLayer25 = "Rendering Layer 25";
        PROPERTY(DisplayName("Rendering Layer 26"))
        std::string renderingLayer26 = "Rendering Layer 26";
        PROPERTY(DisplayName("Rendering Layer 27"))
        std::string renderingLayer27 = "Rendering Layer 27";
        PROPERTY(DisplayName("Rendering Layer 28"))
        std::string renderingLayer28 = "Rendering Layer 28";
        PROPERTY(DisplayName("Rendering Layer 29"))
        std::string renderingLayer29 = "Rendering Layer 29";
        PROPERTY(DisplayName("Rendering Layer 30"))
        std::string renderingLayer30 = "Rendering Layer 30";
        PROPERTY(DisplayName("Rendering Layer 31"))
        std::string renderingLayer31 = "Rendering Layer 31";
    };
}

namespace NLS::Editor
{
    STRUCT(EditorRuntimeSettingsObject, Tag("SettingsProvider=editor.runtime|Editor/Runtime|Runtime|User"))
    {
        GENERATED_BODY()
        static EditorRuntimeSettingsObject& Instance()
        {
            static EditorRuntimeSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        // Launch-only options (threaded rendering, swapchain vsync, RenderDoc
        // startup capture) intentionally live in the project file, because the
        // launcher startup panel owns everything that needs a restart.
        PROPERTY()
        bool enablePowerSavingIdlePacing = false;
        PROPERTY()
        bool renderDocEnabled = false;
        PROPERTY()
        bool renderDocAutoOpenReplayUI = false;
    };
}

namespace NLS::Editor
{
    STRUCT(EditorViewSettingsObject, Tag("SettingsProvider=editor.view|Editor/Views|Views|User"))
    {
        GENERATED_BODY()
        static EditorViewSettingsObject& Instance()
        {
            static EditorViewSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY(
            DisplayName("Scene View Camera Speed"),
            Range(0.01f, 2.0f),
            Tooltip("Fly speed multiplier used by the Scene View camera."))
        float sceneViewCameraSpeed = 1.005f;
        PROPERTY(
            DisplayName("Asset View Camera Speed"),
            Range(1.0f, 50.0f),
            Tooltip("Fly speed of the Asset View camera."))
        float assetViewCameraSpeed = 15.0f;
        PROPERTY(DisplayName("Scene View Background"), Tag("ColorUsage"))
        Maths::Color sceneViewBackground = Maths::Color(0.098f, 0.098f, 0.098f, 1.0f);
        PROPERTY(DisplayName("Scene View Grid"), Tag("ColorUsage"))
        Maths::Color sceneViewGrid = Maths::Color(0.176f, 0.176f, 0.176f, 1.0f);
        PROPERTY(DisplayName("Asset View Background"), Tag("ColorUsage"))
        Maths::Color assetViewBackground = Maths::Color(0.098f, 0.098f, 0.098f, 1.0f);
        PROPERTY(DisplayName("Asset View Grid"), Tag("ColorUsage"))
        Maths::Color assetViewGrid = Maths::Color(0.176f, 0.176f, 0.176f, 1.0f);
    };
}

namespace NLS::Editor
{
    STRUCT(EditorUIDesignerSettingsObject, Tag("SettingsProvider=editor.ui-designer|Editor/UI Designer|UI Designer|User"))
    {
        GENERATED_BODY()
        static EditorUIDesignerSettingsObject& Instance()
        {
            static EditorUIDesignerSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY(DisplayName("Snap to Grid"))
        bool snapToGrid = true;
        PROPERTY(DisplayName("Grid Size"), Range(1.0f, 128.0f))
        float gridSize = 8.0f;
        PROPERTY(DisplayName("Snap to Guides"))
        bool snapToGuides = true;
        PROPERTY(DisplayName("Show Grid"))
        bool showGrid = true;
        PROPERTY(DisplayName("Show Rulers"))
        bool showRulers = true;
        PROPERTY(DisplayName("Wireframe"))
        bool wireframe = false;
        PROPERTY(DisplayName("Show Hidden Elements"))
        bool showHiddenElements = false;
    };
}

namespace NLS::Editor
{
    STRUCT(EditorLargeSceneSettingsObject, Tag("SettingsProvider=editor.large-scene|Editor/Rendering|Large Scene|User"))
    {
        GENERATED_BODY()
        static EditorLargeSceneSettingsObject& Instance()
        {
            static EditorLargeSceneSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY()
        bool enableSpatialIndex = true;
        PROPERTY()
        bool enableParallelVisibility = true;
        PROPERTY(DisplayName("Enable LOD"))
        bool enableLOD = true;
        PROPERTY(
            DisplayName("Enable HLOD"),
            Tooltip("Replaces distant groups of static opaque objects with importer-generated `hlod-proxy:` meshes. Requires proxies to exist (Generate HLOD Proxies on the model import). Near views and editor-selected children stay fully drawn."))
        bool enableHLOD = false;
        PROPERTY(
            DisplayName("LOD Bias"),
            Range(0.25f, 4.0f),
            Tooltip("Above 1 keeps higher detail for longer (meshes switch to coarser levels farther away). Below 1 switches earlier. 1 is neutral."))
        float lodBias = 1.0f;
        PROPERTY(
            DisplayName("LOD Hysteresis"),
            Range(0.0f, 0.5f),
            Tooltip("Screen-relative dead band around each LOD threshold. Keeps the current level while the camera hovers near a boundary, preventing rapid flipping. 0 disables it."))
        float lodHysteresis = 0.0f;
        PROPERTY()
        bool enableHZBOcclusion = false;
        PROPERTY()
        int maxVisibilityJobs = 0;
        PROPERTY()
        int parallelVisibilityPrimitiveThreshold = 1024;
        PROPERTY()
        int parallelVisibilityPrimitivesPerTask = 128;
        PROPERTY()
        double staticRebuildDirtyRatio = 0.20;
        PROPERTY()
        int staticRebuildBudgetUs = 0;
        PROPERTY()
        int streamingCpuBudgetUs = 1000;
        PROPERTY()
        int streamingGpuUploadBudgetBytes = 16 * 1024 * 1024;
        PROPERTY()
        int streamingIoBudgetBytes = 32 * 1024 * 1024;
        PROPERTY()
        int streamingCpuMemoryBudgetBytes = 1024 * 1024 * 1024;
        PROPERTY()
        int streamingGpuMemoryBudgetBytes = 1024 * 1024 * 1024;
        PROPERTY()
        int maxOcclusionHistoryAge = 2;
    };
}

namespace NLS::Editor
{
    // Project-scope settings (project settings), one
    // serialized settings object per page. Pages are discovered from the
    // SettingsProvider Tag and rendered whole-page by the Inspector.
    STRUCT(EditorPlayerSettingsObject, Tag("SettingsProvider=editor.project.player|ProjectSettings/Player|Player|Project"))
    {
        GENERATED_BODY()
        static EditorPlayerSettingsObject& Instance()
        {
            static EditorPlayerSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY(DisplayName("Gravity"), Tag("RequiresRestart"))
        float gravity = -9.81f;
        PROPERTY(DisplayName("X Resolution"), Tag("RequiresRestart"))
        int xResolution = 1280;
        PROPERTY(DisplayName("Y Resolution"), Tag("RequiresRestart"))
        int yResolution = 720;
        PROPERTY(DisplayName("Fullscreen"), Tag("RequiresRestart"))
        bool fullscreen = false;
        PROPERTY(DisplayName("VSync"), Tag("RequiresRestart"))
        bool vsync = true;
        PROPERTY(DisplayName("Dev Build"), Tag("RequiresRestart"))
        bool devBuild = true;
    };

    STRUCT(EditorGraphicsSettingsObject, Tag("SettingsProvider=editor.project.graphics|ProjectSettings/Graphics|Graphics|Project"))
    {
        GENERATED_BODY()
        static EditorGraphicsSettingsObject& Instance()
        {
            static EditorGraphicsSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY(DisplayName("Graphics Backend"), Tag("RequiresRestart"))
        std::string graphicsBackend;
        PROPERTY(DisplayName("Threaded Rendering"), Tag("RequiresRestart"))
        bool threadedRendering = true;
        PROPERTY(DisplayName("Multi-Sampling"), Tag("RequiresRestart"))
        bool multiSampling = true;
        PROPERTY(DisplayName("Samples"), Tag("RequiresRestart"))
        int samples = 4;
        // Runtime (Game) toggles. The Editor has its own per-user Large Scene
        // preferences; these project values are what a standalone Game reads.
        PROPERTY(DisplayName("Enable Light Grid"), Tag("RequiresRestart"))
        bool enableLightGrid = true;
        PROPERTY(DisplayName("Enable LOD"), Tag("RequiresRestart"))
        bool enableLOD = true;
        PROPERTY(DisplayName("Enable HLOD"), Tag("RequiresRestart"))
        bool enableHLOD = false;
        PROPERTY(DisplayName("Enable HZB Occlusion"), Tag("RequiresRestart"))
        bool enableHZBOcclusion = false;
    };

    STRUCT(EditorDebuggingSettingsObject, Tag("SettingsProvider=editor.project.debugging|ProjectSettings/Debugging|Debugging|Project"))
    {
        GENERATED_BODY()
        static EditorDebuggingSettingsObject& Instance()
        {
            static EditorDebuggingSettingsObject instance;
            return instance;
        }
        FUNCTION()
        static meta::Variant SingletonVariant()
        {
            return meta::Variant(Instance(), meta::variant_policy::NoCopy {});
        }
        PROPERTY(DisplayName("C# Debugging"), Tag("RequiresRestart"))
        bool csharpDebugging = false;
        PROPERTY(DisplayName("LuaPanda Debugging"), Tag("RequiresRestart"))
        bool luaPandaDebugging = false;
        PROPERTY(DisplayName("LuaPanda Port"), Tag("RequiresRestart"))
        int luaPandaPort = 8818;
        PROPERTY(DisplayName("Stop on Entry"), Tag("RequiresRestart"))
        bool stopOnEntry = false;
        PROPERTY(DisplayName("VSCode Path"), Tag("RequiresRestart"))
        std::string vscodePath;
    };
}

namespace NLS::Editor
{
	/**
	* Accessible from anywhere editor settings
	*/
	class EditorSettings
	{
	public:
		/**
		* No construction possible
		*/
		EditorSettings() = delete;

        static EditorDebugDrawSettingsObject& GetDebugDrawSettingsObject();
        static EditorSceneToolSettingsObject& GetSceneToolSettingsObject();
        static EditorSceneViewSettingsObject& GetSceneViewSettingsObject();
        static EditorGameViewSettingsObject& GetGameViewSettingsObject();
        static EditorConsoleSettingsObject& GetConsoleSettingsObject();
        static EditorRenderingSettingsObject& GetRenderingSettingsObject();
        static EditorViewSettingsObject& GetViewSettingsObject();
        static EditorUIDesignerSettingsObject& GetUIDesignerSettingsObject();
        static EditorRuntimeSettingsObject& GetRuntimeSettingsObject();
        static EditorLargeSceneSettingsObject& GetLargeSceneSettingsObject();
        static EditorGeneralSettingsObject& GetGeneralSettingsObject();
        static EditorPlayerSettingsObject& GetPlayerSettingsObject();
        static EditorGraphicsSettingsObject& GetGraphicsSettingsObject();
        static EditorDebuggingSettingsObject& GetDebuggingSettingsObject();
        // One-time migration input: read legacy project-file keys into the
        // settings objects. The serialized objects are the single source of
        // truth afterwards; RemoveProjectSettingsKeysFromIni strips the
        // migrated keys from the project file.
        static void SyncProjectSettingsFromIni(Filesystem::IniFile& ini);
        static bool RemoveProjectSettingsKeysFromIni(Filesystem::IniFile& ini);
        static Render::RenderDocSettings BuildRenderDocSettings();
        static Render::EngineDiagnosticsSettings BuildDiagnosticsSettings();
        static Engine::LargeSceneSettings BuildLargeSceneSettings();
        static void RegisterSettingObjects(EditorSettingsRegistry& p_registry);
	};
}
