#pragma once
#include <filesystem>

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetDragPayload.h"
	#include "UI/EditorDragAndDrop.h"
#include "Core/EditorActions.h"
#include "Core/ResizeRefreshPolicy.h"
#include "Core/SceneCameraFocus.h"
#include "Undo/EditorUndoService.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Panels/AViewControllable.h"
#include "Rendering/DebugSceneRenderer.h"
#include "Panels/SceneViewPickingPolicy.h"
#include "Panels/SceneViewSelectionCapture.h"
#include "Core/SceneViewGizmo.h"
#include "Core/SceneViewControlRegistry.h"
#include "Panels/SceneViewOverlayLayout.h"
#include "Overlays/OverlayCanvas.h"
#include <UI/Rendering/UITextureRegistry.h>

namespace NLS::Render { class RHITextureView; }
namespace NLS::UI { struct UiTextureId; }
namespace NLS::UI { class GenericMenu; }
#include "Core/SceneViewOrientation.h"
#include "Core/SceneViewOrientationUtility.h"
#include "Core/SceneViewMeshQueries.h"
#include "Core/SceneViewTransformHandles.h"
#include "Core/SceneSelection.h"
#include "Core/SceneViewRectTool.h"
#include "Core/SceneViewToolbarState.h"
#include "Core/SceneViewCameraView.h"
#include "Core/SceneVisibilityState.h"
#include "Undo/SceneObjectUndoTarget.h"

namespace NLS::Editor
{
class SceneViewCameraPreviewRenderer;
class IconPainter;
}

namespace NLS::Editor
{
	struct SceneViewGizmoEditState;
	

	struct SceneViewCameraLensSnapshot
	{
		Render::EProjectionMode projection = Render::EProjectionMode::PERSPECTIVE;
		float fov = 45.0f;
		float size = 5.0f;
		float nearClip = 0.1f;
		float farClip = 100.0f;
		friend bool operator==(const SceneViewCameraLensSnapshot&, const SceneViewCameraLensSnapshot&) = default;
	};

    /**
     * @brief Keep a placement guide on imported models throughout a drag.
     * @param placement Current world-space drop location.
     * @param hasActivePayload Whether an asset is being dragged over the view.
     * @param activeRoot Transient preview root, if created.
     * @param assetType Source asset type of the active drag.
     * @return The guide to draw, or no guide for an inactive drag or a visible native prefab.
     */
    std::optional<DebugSceneRenderer::PrefabDragProxyDescriptor> BuildSceneViewPrefabDragProxyDescriptor(
        const std::optional<Maths::Vector3>& placement,
        bool hasActivePayload,
        const Engine::GameObject* activeRoot,
        NLS::Core::AssetType assetType = NLS::Core::AssetType::Unknown);
    // Transform-only prefab preview movement must not use the scene-revision fast path.
    bool ShouldTrustSceneViewRenderContentRevision(
        bool hasActivePrefabDragPayload,
        bool hasTransientPrefabRoot);

    bool ShouldDeferSceneViewRenderForPendingSceneLoadResources(size_t pendingTaskCount);
	bool ShouldSkipSceneViewSceneDrawablesForPendingSceneLoadResources(
		size_t pendingTaskCount,
		bool placeholderAlreadyRendered = false,
		size_t visibleObjectCount = 0u);
	bool ShouldSuppressSceneViewLightGridComputeForPendingSceneLoadResources(
		size_t pendingTaskCount,
		bool skipSceneDrawables);
	bool ShouldForceSceneViewRenderForPendingSceneLoadResources(
		size_t pendingTaskCount,
		bool validationReadbackRequested);
	bool ShouldWaitForSceneViewValidationReadbackSceneLoadResources(
		bool activeResolution,
		size_t pendingTaskCount,
		size_t visibleObjectCount);
	bool ShouldWaitForSceneViewValidationReadbackAfterSceneLoadResources(
		bool observedSceneLoadResources,
		uint32_t stableFramesAfterResourcesReady,
		uint32_t requiredStableFrames = 4u);
	std::string BuildSceneViewValidationReadbackStatus(
		uint64_t nonBlackPixels,
		uint32_t maxChannel,
		size_t pendingSceneLoadTextureLoads = 0u);
	uint64_t BuildSceneViewSceneLoadResourceCacheVersion(
		size_t pendingTaskCount,
		bool placeholderAlreadyRendered = false,
		size_t visibleObjectCount = 0u);

	class SceneView : public AViewControllable
	{
	public:
		/**
		* Constructor
		* @param p_title
		* @param p_opened
		* @param p_windowSettings
		*/
		SceneView(const std::string& title, bool opened);
		~SceneView();

        /// @brief Finds the shared icon provider for Scene View overlays.
        /// @return Icon provider, or null when editor services are unavailable.
        static IconPainter* ResolveToolbarIcons();

		/**
		* Update the scene view
		*/
		virtual void Update(float p_deltaTime) override;
		void UpdateCameraAfterUi(float deltaTime, bool uiConsumedPointer);
        /**
         * @brief Reports whether a popup surface (menu, dropdown host) covered the viewport this frame.
         * @param covered True while a native popup owns the pointer above this panel.
         * @note The popup window is a separate HWND, so the panel never receives its clicks; the
         *       physical mouse position still lands inside the viewport and would otherwise start a
         *       selection gesture or a picking readback underneath the menu.
         */
        void SetPopupCoversViewport(bool covered) { m_popupCoversViewport = covered; }
		void EnsureRenderer() override;
        /**
         * @brief Warm the imported model cache while the pointer travels to the Scene View.
         * @param payload Primary asset of a confirmed drag gesture.
         */
        static void PreloadDraggedModel(const EditorAssetDragPayload& payload);

        /**
         * @brief Prepares renderer dependencies while the pointer travels outside this view.
         * @param payload Active asset, or null when the gesture ends.
         */
        void AdvanceModelDragPrewarm(const EditorAssetDragPayload* payload);

        // DragAndDrop delivery into a Scene View. The editor's global drag service calls this
        // while a payload hovers the view and once with `delivered` on release. `localPointer` is
        // panel-content space; without it the legacy window mouse position is used.
		DragVisualMode HandleExternalAssetDrag(const NLS::Editor::EditorAssetDragPayload* payload, bool delivered,
			std::optional<Maths::Vector2> localPointer = std::nullopt);
		void OnDisplayWindowMenu(UI::GenericMenu& menu) override;
		void ApplyValidationCameraForwardStep(float step);
		void SetValidationCameraMotionActive(bool active);
		void StartValidationGizmoDragReplay();
		bool IsCameraNavigationActive() const;

		EGizmoOperation GetCurrentGizmoOperation() const;		void SetCurrentGizmoOperation(EGizmoOperation p_operation);
		SceneViewGizmoPivot GetCurrentGizmoPivot() const;
		void SetCurrentGizmoPivot(SceneViewGizmoPivot p_pivot);
		void ToggleCurrentGizmoPivot();
		SceneViewGizmoSpace GetCurrentGizmoSpace() const;
		void SetCurrentGizmoSpace(SceneViewGizmoSpace p_space);
		void ToggleCurrentGizmoSpace();
        SceneViewToolbarState GetToolbarState() const;
        [[nodiscard]] const SceneViewOverlayLayout& GetOverlayLayout() const { return m_overlayLayout; }
        void SetOverlayVisible(std::string_view id, bool visible);
        void ToggleOverlayCollapsed(std::string_view id);
        void SaveOverlayLayout();
        /// @brief Filters Scene View objects by name.
        /// @param query Search text, or an empty string to clear the filter.
        void SetSceneSearchQuery(std::string query);

        /// @brief Opens the overlay catalog at the pointer.
        void OpenOverlayMenuAtCursor();

        /// @brief Lists the saved layouts available in the overlay catalog.
        /// @return Preset names.
        [[nodiscard]] std::vector<std::string> GetOverlayPresetNames() const;

        /// @brief Saves the current overlay layout as a preset.
        /// @param name Preset name.
        /// @return Whether the preset was written.
        bool SaveOverlayPreset(std::string_view name);

        /// @brief Restores an overlay preset.
        /// @param name Preset name.
        /// @return Whether the preset was applied.
        bool ApplyOverlayPreset(std::string_view name);

        /// @brief Removes a saved layout.
        /// @param name Preset name.
        /// @return Whether the preset was removed.
        bool DeleteOverlayPreset(std::string_view name);

        /// @brief Checks for layout changes since the last save or restore.
        /// @return Whether the catalog should mark the preset as modified.
        [[nodiscard]] bool IsOverlayPresetDirty() const;
		void SetDrawMode(SceneViewDrawMode mode);
		void Set2D(bool enabled);
		bool IsToolbarInteractionActive() const;
		bool HasActiveCameraView() const;
		bool CanToggleCameraView() const;
		void ToggleCameraView();
		void SetObjectVisibility(Engine::GameObject& object, bool visible, bool includeChildren = true);
		bool IsObjectHidden(const Engine::GameObject& object) const;
		void SetObjectPicking(Engine::GameObject& object, bool enabled, bool includeChildren = true);
		// True when picking is disabled on the object itself or on any ancestor.
		bool IsObjectPickingDisabled(const Engine::GameObject& object) const;
		// True only when picking is disabled on the object itself (Hierarchy hand icon state).
		bool IsObjectPickingDisabledSelf(const Engine::GameObject& object) const;
    // Revision of the editor visibility and picking state for one scene, used by the
    // Hierarchy to refresh its eye/hand icons when visibility changes from elsewhere.
    [[nodiscard]] uint64_t GetSceneVisibilityRevision(const Engine::Scene& scene) const;
		void IsolateSelection();
		void ShowAllObjects();
		void SelectAll();
		void FocusSelection();
		bool HasActiveInputGesture() const;
		void CancelInputGesture();

		/**
		* Prepare the renderer for rendering
		*/
		virtual void InitFrame() override;

        /**
         * Returns the scene used by this view
         */
        virtual Engine::Scene* GetScene();
        [[nodiscard]] const Engine::Scene* GetScene() const;

        /**
         * @brief Sets the parent dropped prefab instances are created under.
         * @param parent New parent, or nullptr to create at the scene root.
         */
        void SetCustomParentForDraggedObjects(NLS::Engine::GameObject* parent);

        /**
         * @brief Returns the parent set for dropped prefab instances, if any.
         * @return The custom parent, or nullptr.
         */
        [[nodiscard]] NLS::Engine::GameObject* GetCustomParentForDraggedObjects() const;

#if defined(NLS_ENABLE_TEST_HOOKS)
        struct PrefabDragProxySceneViewLoopValidation
        {
            bool dragLoopExercised = false;
            bool payloadAcceptedBeforeDelivery = false;
            bool followedPlacement = true;
            bool sceneRootCreatedByProxy = false;
            std::vector<Maths::Vector3> descriptorPlacements;
        };

        PrefabDragProxySceneViewLoopValidation ValidatePrefabDragProxySceneViewLoopForTesting(
			const NLS::Editor::EditorAssetDragPayload& payload,
			const std::vector<Maths::Vector3>& placements);

#endif

	protected:
		Maths::Rect ResolveViewportRect(float width, float height) const override;
		Maths::Rect ResolveContentRect(Maths::Rect viewportRect) override;
        /**
         * @brief Resolves the scene target independently of the live image bounds.
         * @param available Panel content size in pixels.
         * @return Resolution for rendering and picking.
         */
        std::pair<uint16_t, uint16_t> ResolveRenderSize(Maths::Vector2 available) const override;

        virtual Engine::BaseSceneRenderer::SceneDescriptor CreateSceneDescriptor() override;
		bool ShouldUseStaticFrameCache() const override;
		uint64_t BuildStaticFrameCacheKey(
			const Render::Camera& camera,
			const Engine::Scene& scene,
			uint16_t width,
			uint16_t height) const override;
		void TraceStaticFrameCacheKeyChanged(
			uint64_t previousKey,
			uint64_t currentKey) const override;
		void CommitStaticFrameCacheKey(uint64_t staticFrameCacheKey) override;
		bool ShouldForceStaticFrameRender() const override;
		bool ShouldDeferRenderFrame() const override;
		bool RequiresSynchronizedRetiredFramePresentation() const override;
		void AfterRenderFrame() override;
		void BeforeRenderViewport() override;
		void OnFocusChanged(bool focused) override;

        void ApplyViewSettings() override;

    private:
        /// @brief View inputs shared by the toolbar and overlay layout.
        struct OverlayState
        {
            EGizmoOperation operation;
            SceneViewGizmoPivot pivot;
            SceneViewGizmoSpace space;
            SceneViewDrawMode drawMode;
            bool planar;
            bool grid;
            bool snap;
            bool effects;
            bool visibility;
            bool gizmos;
            float translationUnit;
            float rotationUnit;
            float scalingUnit;
            bool locked;
            bool orthographic;
            const IconPainter* icons;
            uint32_t registryGeneration;
            uint64_t textureRevision;
            uint32_t iconPixels;
            int iconTheme;

            /// @brief Compares all inputs that can affect retained overlay content.
            /// @param other Previously drawn state.
            /// @return True when both states produce the same overlay.
            bool operator==(const OverlayState& other) const = default;
        };

        /// @brief Reads the settings used by the overlay controls.
        /// @return Current overlay inputs.
        [[nodiscard]] OverlayState CaptureOverlayState() const;
        /**
         * @brief Updates scene interaction geometry before resolving the canvas.
         * @param next New surface and framebuffer.
         * @param viewport Panel-local viewport.
         * @param live Previous tree eligible for reuse.
         * @return True if the live tree was updated in place.
         */
        bool UpdateViewportLayers(UI::UIElement& next, Maths::Rect viewport, UI::UIElement* live) override;
        /**
         * @brief Updates the orientation drawing and its matching pick geometry.
         * @param root Retained scene viewport.
         * @return False if the overlay requires a full rebuild.
         */
        bool RefreshOrientationGizmo(UI::UIElement& root);
        std::optional<OverlayState> m_drawnOverlayState;
        Maths::Quaternion m_drawnOrientation{};
        float m_drawnProjection = 0.0f;
        mutable SceneViewResizePolicy m_resizePolicy;

        SceneVisibilityState& GetSceneVisibilityState(Engine::Scene& scene);
		[[nodiscard]] const SceneVisibilityState* FindSceneVisibilityState(const Engine::Scene& scene) const;
		void UpdateCameraInputContext();
		void RefreshCameraInputAfterUi();
		void UpdateActiveCameraView();

		void CancelGizmoEditSession();
		bool BeginGizmoEditSession(Engine::GameObject& object, EGizmoOperation operation);
		void CommitGizmoEditSession();
		void DrawRectTool(UI::Shape& shape, Engine::GameObject& object, const RectToolView& view, bool snapEnabled);
		void HandleGameObjectPicking();
		void DrawSceneSelectionGesture(UI::Shape& shape, Maths::Rect viewport);
		void CompleteSceneClickSelection(Engine::GameObject* object);
        bool QueueScenePointerPick(Maths::Vector2 pointer);
        void QueueSurfaceFocus(Maths::Vector2 pointer);
        void CompleteSurfaceFocusPick(Engine::GameObject* object);
        void ResolveSurfaceFocus();
        struct VertexSnapQuery { std::optional<SceneVertexHit> hit; bool pending = false; };
        VertexSnapQuery QueryVertexSnap(const SceneHandleView& view, Maths::Vector2 pointer,
            std::span<Engine::GameObject* const> selection, bool findSource);
		void CancelSceneSelectionGesture(bool restore);
		std::vector<Engine::GameObject*> QueryMarqueeObjects(const std::optional<SceneSelectionRect>& rectangle);
		void EnsureCameraFocus();
		bool IsCameraControlActive() const;
        [[nodiscard]] std::filesystem::path GetOverlayPresetDirectory() const;
        [[nodiscard]] std::filesystem::path GetOverlayMenuStatePath() const;
        [[nodiscard]] OverlayCatalogGroupState LoadOverlayMenuState() const;
        bool SaveOverlayMenuState(const OverlayCatalogGroupState& state) const;
        // Retained toolbar content builders. OverlayCanvas owns placement, drag, collapse,
        // resizing and persistence through the reflected overlay instances.
        std::unique_ptr<UI::UIElement> BuildSceneViewToolBarContent(const Maths::Rect& contentRect);
        std::unique_ptr<UI::UIElement> BuildSearchOverlayContent(const Maths::Rect& contentRect);
        void ApplySceneSearch();
        void ClearSceneSearch();
		friend class OrientationGizmoOverlay;
		friend class CameraPreviewOverlay;
        friend class SceneViewToolBarOverlay;
        friend class TransformToolsOverlay;
        friend class DrawModesOverlay;
        SceneViewDrawModeHistory m_drawModeHistory;
        friend class GridAndSnapOverlay;

        /// @brief Moves the scene grid to the active pivot or selection center.
        void MoveGridToHandle();
        /// @brief Snaps selected root objects as a single undoable operation.
        /// @param axes World axes to align, with X, Y and Z occupying bits 0, 1 and 2.
        void AlignSelectionToGrid(uint8_t axes);
        friend class SearchOverlay;
		// Accessors the Orientation overlay needs; the camera lives in the AView base,
		// so a friend declaration on SceneView alone cannot reach it.
		[[nodiscard]] Maths::Quaternion GetOrientationRotation() const { return m_camera.GetRotation(); }
		[[nodiscard]] bool IsOrientationOrthographic() const { return m_cameraController.IsSceneOrthographicTarget(); }
		[[nodiscard]] float GetOrientationOrthographicAmount() const { return m_cameraController.GetSceneOrthographicAmount(); }
		void SetOrientationRotationLocked(bool locked);
		void AlignSceneViewToOblique(bool keepOrthographic);
		void AppendCameraViewOverlay(UI::UIElement& root, Maths::Rect viewport);
		Engine::GameObject* GetCameraPreviewTarget() const;
		std::unique_ptr<UI::UIElement> BuildCameraPreviewContent(Maths::Rect imageRect);
		void ActivateSceneOrientation(SceneViewOrientationPart part, bool alternate, bool doubleClick = false);
		bool IsPointerOverSceneOverlay(Maths::Vector2 pointer) const;
		bool BuildSceneDistanceFields(bool forceRebuild = false, uint32_t mipMask = 7);

		void AppendDistanceFieldStatus(UI::UIElement& root, Maths::Rect viewport);
		std::vector<std::string> m_distanceFieldBuildAssets;
		std::string m_distanceFieldBuildMessage;
        void SaveSceneToolbarSettings();
        void SaveSceneOverlayLayout();
		bool ShouldRequestPickingFrame() const;
		void TryWriteValidationReadback();
		DragVisualMode HandleViewportAssetDragDrop(const EditorAssetDragPayload* payload, bool delivered,
			std::optional<Maths::Vector2> localPointer = std::nullopt);
		void UpdateActivePrefabDragInstance(const NLS::Editor::EditorAssetDragPayload& payload);
		void TryRefreshActivePrefabDragHotCacheKey();
		void ClearActivePrefabDragState();
		void CancelActivePrefabDragInstance();
		bool CommitActivePrefabDragInstance();
		EditorActions::SceneMutationToken CaptureActivePrefabDragSceneToken() const;
		bool IsActivePrefabDragSceneTokenCurrent(
			const EditorActions::SceneMutationToken& token);
		std::optional<Maths::Vector3> ResolveActivePrefabDragPlacement(const Maths::Vector2& mousePosition) const;
		[[nodiscard]] Maths::Vector2 ActiveAssetDragPointer() const;

	private:
		Engine::SceneManager& m_sceneManager;

		EGizmoOperation m_currentOperation = EGizmoOperation::TRANSLATE;
		SceneViewGizmoPivot m_currentPivot = SceneViewGizmoPivot::Pivot;
		SceneViewGizmoSpace m_currentSpace = SceneViewGizmoSpace::Global;
		std::optional<SceneViewGizmoSpace> m_savedRectSpace;
		std::unique_ptr<SceneViewCameraPreviewRenderer> m_cameraPreviewRenderer;
		UI::UiTextureId m_cameraPreviewTextureId{};
		Maths::Vector2 m_cameraPreviewContentSize{250.0f, 180.0f};
		std::optional<RectToolDrag> m_rectDrag;
		std::optional<SceneHandleDrag> m_transformDrag;
		void AdvanceValidationGizmoDragReplay();
		void AppendSceneGizmo(UI::Shape& shape, Maths::Rect viewport);

		Engine::GameObject* m_highlightedGameObject = nullptr;
		uint64_t m_destroyedListener = 0;
		bool m_validationCameraMotionActive = false;
		bool m_validationGizmoReplayRequested = false;
		bool m_validationGizmoReplayGeometryReady = false;
		enum class ValidationGizmoReplayStep : uint8_t { Idle, WaitForHandle, MoveToStart, Press, AwaitDrag, MoveToEnd, Release, AwaitCommit, AwaitUndo, AwaitRedo, Complete, Failed };
		ValidationGizmoReplayStep m_validationGizmoReplayStep = ValidationGizmoReplayStep::Idle;
		uint8_t m_validationGizmoReplayWaitFrames = 0u;
		Engine::GameObject* m_validationGizmoReplayTarget = nullptr;
		Maths::Vector2 m_validationGizmoReplayStartScreen{};
		Maths::Vector2 m_validationGizmoReplayEndScreen{};
		Maths::Vector3 m_validationGizmoReplayInitialPosition{};
		Maths::Vector3 m_validationGizmoReplayMovedPosition{};
		size_t m_validationGizmoReplayInitialUndoCursor = 0u;
		bool m_is2D = false;
		bool m_rotationLocked = false;
        bool m_toolbarSettingsDirty = false;
        // Scene View search filters the viewport by object name. The query survives hiding the
        // overlay; the per-scene hidden set is separate from manual visibility.
        std::string m_sceneSearchQuery;
        Engine::Scene* m_sceneSearchScene = nullptr;
        // Applied overlay preset and the state it was saved with; the catalog marks the
        // dropdown dirty when the live layout diverges.
        std::string m_currentOverlayPreset;
        std::optional<SceneViewOverlayLayout> m_overlayPresetBaseline;
        int32_t m_previewCameraId = 0;
        int32_t m_renderedPreviewCameraId = 0;
        uint32_t m_previewFrameCounter = 0;
        SceneViewOverlayLayout m_overlayLayout;
        OverlayCanvas m_overlayCanvas{m_overlayLayout};
        std::filesystem::path m_overlayLayoutPath;
		std::unordered_map<uint64_t, SceneVisibilityState> m_sceneVisibilityByScene;
		// The static frame cache key can be built off the UI thread, so it reads this plain
		// snapshot instead of the scene-keyed map that the UI thread mutates.
		uint64_t m_sceneVisibilityRevision = 0u;
		Render::SceneDebugParameters m_drawModeParameters;
		std::optional<SceneViewCameraSnapshot> m_saved3DCamera;
        SceneViewCameraView m_cameraView;
		float m_cameraViewOverscanScale = 1.0f;
		float m_cameraViewOverscanOpacity = 0.5f;
		std::optional<SceneViewCameraLensSnapshot> m_cameraViewLensUndoBefore;
		std::optional<SceneObjectUndoTarget> m_cameraViewLensUndoTarget;
		SceneViewGizmoInteraction m_gizmoInteraction;
		SceneViewControlRegistry m_controlRegistry;
		std::optional<UndoEditSession> m_gizmoEditSession;
		std::optional<SceneObjectUndoTarget> m_gizmoEditTarget;
		std::shared_ptr<SceneViewGizmoEditState> m_gizmoEditState;
		SceneCameraFocusState m_cameraFocus;
        std::optional<SceneViewCameraSnapshot> m_cameraBeforeUiInput;
        float m_cameraFovBeforeUiInput = 0.0f;
        bool m_uiPointerConsumedForFrame = false;
        // A native popup (menu, dropdown host) sits above this panel; its clicks never reach the
        // panel, so a physical press inside the viewport must not start picking or a gesture.
        bool m_popupCoversViewport = false;
        std::optional<uint64_t> m_lastCameraInputFrame;
        SceneViewMeshCache m_meshQueryCache;
        bool m_vertexSnapLatched = false;
        uint64_t m_vertexSnapToggleFrame = 0;
        uint64_t m_lastSwipeSequence = 0;
        Maths::Vector3 m_vertexDragOffset{};
        std::optional<Maths::Vector2> m_vertexSnapReleasePointer;
        struct SurfaceFocusRequest
        {
            UndoScopeId scope;
            SceneViewPlacementRay ray;
            Maths::Vector3 cameraPosition;
            Maths::Quaternion cameraRotation;
            Render::EProjectionMode projection;
            float sceneViewSize, farClip;
            std::optional<SceneObjectUndoTarget> target;
        };
        std::optional<SurfaceFocusRequest> m_surfaceFocus;
		Maths::Vector2 m_lastPickingMousePos{ -10000.0f, -10000.0f };
		std::optional<Maths::Vector2> m_pendingClickPickRenderPos;
		std::optional<NLS::Editor::HitProxyPickingSignature> m_pendingClickPickingSignature;
		std::chrono::steady_clock::time_point m_lastPickingSampleTime{};
        uint64_t m_pendingClickMinReadablePickingFrameSerial = 0u;
        bool m_hasPickingSample = false;
        struct SelectionGesture
        {
            SceneSelectionDrag drag;
            NLS::Editor::InspectorTargetSet before;
            UndoScopeId scope;
            uint64_t expectedRevision = 0;
            bool waitingForPick = false, action = false, shift = false;
        };
        std::optional<SelectionGesture> m_selectionGesture;
        SceneViewSelectionCapture m_selectionCapture;
        bool m_requestPickingFrame = true;
        bool m_requestPickingFrameForClick = false;
        PrefabDragPrewarm m_modelDragPrewarm;
        std::optional<NLS::Editor::EditorAssetDragPayload> m_activeDraggedPrefabPayload;
        std::string m_activeDraggedPrefabPayloadKey;
        std::string m_activeDraggedPrefabAssetPath;
        std::string m_activeDraggedPrefabSubAssetKey;
        NLS::Core::AssetId m_activeDraggedPrefabAssetId{};
        NLS::Core::AssetType m_activeDraggedPrefabAssetType = NLS::Core::AssetType::Unknown;
        std::optional<NLS::Editor::UnifiedPrefabLoadKey> m_activeDraggedPrefabHotCacheKey;
        std::optional<Maths::Vector3> m_activeDraggedPrefabRootLocalOffset;
        std::optional<Maths::Vector3> m_activeDraggedPrefabRootWorldPosition;
        NLS::Engine::GameObject* m_customParentForDraggedObjects = nullptr;
        Engine::GameObject* m_activeDraggedPrefabRoot = nullptr;
		std::optional<EditorActions::SceneMutationToken> m_activeDraggedPrefabRootSceneToken;
        std::optional<Maths::Vector3> m_activeDraggedPrefabPlacement;
        std::optional<Maths::Vector2> m_externalAssetDragLocalPointer;
        bool m_hasRenderedSceneLoadResourcePlaceholder = false;
#if defined(NLS_ENABLE_TEST_HOOKS)
		std::optional<Maths::Vector3> m_activePrefabDragPlacementOverrideForTesting;
		bool m_disableActivePrefabDragPreloadForTesting = false;
#endif
		bool m_cameraMovedForPresentation = true;
		Render::DistanceFieldDebugSettings m_distanceFieldDebug;
		uint64_t m_distanceFieldDebugRevision = 0;

		bool m_validationReadbackWritten = false;
		bool m_validationGizmoFrameBuilt = false;
		size_t m_validationGizmoSelectedObjectCount = 0u;
		size_t m_validationGizmoHandleCount = 0u;
		size_t m_validationGizmoShapePrimitiveCount = 0u;
		size_t m_validationOrientationPrimitiveCount = 0u;		
		Maths::Rect m_validationGizmoBounds{};
		uint32_t m_validationReadbackWarmupFrames = 0u;
		uint32_t m_validationReadbackReadyFrames = 0u;
		uint32_t m_validationReadbackSceneLoadReadyFrames = 0u;
		bool m_validationReadbackObservedSceneLoadResources = false;
		mutable uint64_t m_lastComputedStaticCacheBaseKey = 0u;
		mutable uint64_t m_lastComputedStaticCacheHighlightKey = 0u;
		mutable uint64_t m_lastComputedStaticCacheGizmoKey = 0u;
		mutable uint64_t m_lastComputedStaticCacheFocusKey = 0u;
		mutable uint64_t m_lastComputedStaticCacheSelectionKey = 0u;
		mutable uint64_t m_lastComputedStaticCacheSceneLoadResourcesKey = 0u;
		mutable size_t m_lastLoggedDeferredSceneLoadResourceTasks = std::numeric_limits<size_t>::max();
		uint64_t m_committedStaticCacheBaseKey = 0u;
		uint64_t m_committedStaticCacheHighlightKey = 0u;
		uint64_t m_committedStaticCacheGizmoKey = 0u;
		uint64_t m_committedStaticCacheFocusKey = 0u;
		uint64_t m_committedStaticCacheSelectionKey = 0u;
		uint64_t m_committedStaticCacheSceneLoadResourcesKey = 0u;
	};
}
