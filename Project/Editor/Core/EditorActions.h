#pragma once

#include <ServiceLocator.h>
#include <Filesystem/IniFile.h>
#include <Utils/PathParser.h>
#include <functional>
#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Engine/PrimitiveType.h"
#include "Context.h"
#include "Core/PlayModeController.h"
#include <Scripting/RuntimePlaySession.h>
#include "PanelsManager.h"
#include "Core/EditorBackgroundTaskTracker.h"
#include "Core/EditorProgressTargets.h"
#include "Core/RendererResourcePrewarmRequest.h"
#include "Core/RendererResourceStreamingBudget.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Undo/EditorUndoService.h"
#include "Inspector/InspectorTypes.h"

#define EDITOR_EXEC(action)                 NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().action
#define EDITOR_BIND(method, ...)            std::bind(&NLS::Editor::EditorActions::method, &NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>(), ##__VA_ARGS__)
#define EDITOR_EVENT(target)                NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().target
#define EDITOR_CONTEXT(instance)            NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().GetContext().instance
#define EDITOR_PANEL(type, id)              NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().GetPanelsManager().GetPanelAs<type>(id)

namespace NLS::Core
{
    class TextureManager;
}

namespace NLS::Render
{
    class Material;
}

namespace NLS::Editor
{
    // Forward-declared because this header only names it -- in a parameter and a return type. It used to arrive
    // through Context.h, which every translation unit that included this header pulled in; now that Context.h no
    // longer includes the UI manager, that indirect arrival is gone and the declaration has to be stated.
    class Context;

    enum class RendererResourceResolutionQueueTaskKind
    {
        Mesh,
        Material
    };

    struct RendererResourceResolutionQueuePlanEntry
    {
        RendererResourceResolutionQueueTaskKind kind =
            RendererResourceResolutionQueueTaskKind::Mesh;
        size_t sourceIndex = 0u;
    };

    std::vector<RendererResourceResolutionQueuePlanEntry>
    PlanRendererResourceResolutionQueue(
        const std::vector<std::string>& meshSourceKeys,
        const std::vector<std::string>& materialSourceKeys);

    struct PrefabInstanceAssetResolutionOptions
    {
        bool hideRootUntilRendererResourcesReady = false;
        bool keepRootRenderingSuppressedOnFailure = false;
        bool allowProgressiveRevealBeforeAllResourcesReady = false;
        bool shareSceneLoadFrameBudget = false;
        bool shareMeshArtifactLoads = false;
        bool prioritizeMeshArtifactLoadsUntilSaturated = false;
        std::shared_ptr<const std::vector<NLS::Editor::ImportedPrefabRendererDependencyTemplate>>
            rendererDependencyTemplates;
        std::string progressTargetPlatform = kRendererResourceResolutionTargetPlatform;
        PrefabRendererResourceStreamingBudget streamingBudget =
            GetSceneLoadPrefabRendererResourceStreamingBudget();
    };

    PrefabInstanceAssetResolutionOptions BuildSceneLoadPrefabResourceResolutionOptions(
        bool prioritizeMeshArtifactLoadsUntilSaturated = false);
    /**
     * @brief Reveals a suppressed renderer only when its mesh is already bound.
     * @param object Live prefab object to inspect without resolving its asset references.
     * @return True when this call made the renderer visible.
     */
    bool TryRevealResolvedMeshRenderer(Engine::GameObject& object);

    bool ShouldRevealRendererResourceResolutionObjectBeforeAllReady(
        bool rootRenderingSuppressedUntilRendererResourcesReady,
        bool allowProgressiveRevealBeforeAllResourcesReady);

    struct SceneLoadRendererResourceReadinessSnapshot
    {
        size_t activeStateCount = 0u;
        size_t blockingStateCount = 0u;
        size_t pendingTaskCount = 0u;
        size_t pendingTextureLoadCount = 0u;

        bool HasPendingResources() const
        {
            return pendingTaskCount != 0u || pendingTextureLoadCount != 0u;
        }

        bool HasBlockingResources() const
        {
            return blockingStateCount != 0u;
        }
    };

    // Main-thread snapshot. Registry membership and terminal-state filtering
    // are evaluated once while holding the renderer-resolution registry lock.
    SceneLoadRendererResourceReadinessSnapshot GetSceneLoadRendererResourceReadinessSnapshot();
    // Same registry, but also includes states that are not scene-load-budget owners
    // (preview/interactive resolution). Used where the caller must wait for all
    // renderer work spawned by the startup scene.
    SceneLoadRendererResourceReadinessSnapshot GetAllRendererResourceResolutionReadinessSnapshot();
    // Logs one line per registered resolution state. Diagnostic aid for startup readiness mismatches.
    void DumpRendererResourceResolutionRegistry(const char* reason);
    size_t GetPendingSceneLoadRendererResourceResolutionTaskCount();
    size_t GetPendingSceneLoadRendererResourceResolutionTextureLoadCount();
    size_t GetVisibleSceneLoadRendererResourceResolutionObjectCount();
    bool HasActiveSceneLoadRendererResourceResolution();
    bool HasBlockingSceneLoadRendererResourceResolution();
    void MarkSceneLoadRendererResourceResolutionDegradedOpen();
    void CancelSceneLoadRendererResourceResolution();
    bool BindCachedRendererResourceMaterialTexture(
        NLS::Render::Material& material,
        const std::string& uniformName,
        const std::string& texturePath,
        NLS::Core::TextureManager& textureManager);
				/**
			* A set of editor actions
		*/
	class EditorActions
	{
	public:
		/**
		* Constructor
		* @param p_context
		* @param p_panelsManager
		*/
		EditorActions(Context& p_context, PanelsManager& p_panelsManager);
		~EditorActions();
            // Stop asynchronous producers while their panels and Context remain alive.
            void StopBackgroundTasks();

		#pragma region TOOLS
		/**
		* Returns the context
		*/
		Context& GetContext();

		/**
		* Returns the panels manager
		*/
		PanelsManager& GetPanelsManager();
		#pragma endregion

		#pragma region SETTINGS
		/**
		* Reset the editor layout
		*/
		void ResetLayout();
		void ApplyLayoutPreset(const std::string& p_presetId);
        void SaveCustomLayout();
        void LoadCustomLayout(const std::string& name);
        void DeleteCustomLayout(const std::string& name);

		#pragma endregion

		#pragma region GAME
		/**
		* Defines some states for the editor
		*/
		enum class EEditorMode { EDIT, PLAY, PAUSE, FRAME_BY_FRAME };

		/**
		* Returns the current editor state/mode
		*/
		EEditorMode GetCurrentEditorMode() const;

		/**
		* Defines the editor state/mode
		* @param p_newEditorMode
		*/
		void SetEditorMode(EEditorMode p_newEditorMode);

		/**
		* Start playing the current scene and update the editor mode
		*/
		void StartPlaying();
        void TogglePlaying() { m_playController.RequestTogglePlay(); }
        void PumpPlayRequests() { m_playController.ProcessRequests(); }
        PlayModeController& GetPlayModeController() { return m_playController; }
        NLS::Scripting::RuntimePlaySession& GetRuntimePlaySession() { return m_runtimePlaySession; }

		/**
		* Pause the current playing scene and update the editor mode
		*/
		void PauseGame();

		/**
		* Stop platying the current scene and update the editor mode
		*/
		void StopPlaying();

		/**
		* Play the current frame and pause the editor
		*/
		void NextFrame();
		#pragma endregion

		#pragma region GameObject_CREATION_DESTRUCTION
		/**
		* Create an GameObject with the given component type
		* @param p_focusOnCreation
		* @param p_parent
		*/
		template<typename T> Engine::GameObject* CreateMonoComponentGameObject(bool p_focusOnCreation = true, Engine::GameObject* p_parent = nullptr);

		/**
		* Create an empty GameObject
		* @param p_focusOnCreation
		* @param p_parent
        * @param p_name
		*/
        Engine::GameObject* CreateEmptyGameObject(bool p_focusOnCreation = true, Engine::GameObject* p_parent = nullptr, const std::string& p_name = "");

		/**
		* Create an GameObject with a model renderer and a material renderer. The model renderer with use the model identified
		* by the given path
		* @param p_path
		* @param p_focusOnCreation
		* @param p_parent
        * @param p_name
		*/
        Engine::GameObject* CreatePrimitive(Engine::PrimitiveType p_type, bool p_focusOnCreation = true, Engine::GameObject* p_parent = nullptr);
        Engine::GameObject* CreateGameObjectWithModel(const std::string& p_path, bool p_focusOnCreation = true, Engine::GameObject* p_parent = nullptr, const std::string& p_name = "");
        Engine::GameObject* CreateGameObjectFromAsset(
            const std::string& path,
            bool focusOnCreation = true,
            Engine::GameObject* p_parent = nullptr,
            std::optional<Maths::Vector3> placementOverride = std::nullopt);
        Engine::GameObject* CreateGameObjectFromAsset(
            const NLS::Editor::EditorAssetDragPayload& payload,
            bool focusOnCreation = true,
            Engine::GameObject* p_parent = nullptr,
            std::optional<Maths::Vector3> placementOverride = std::nullopt);
        Engine::GameObject* CreateGameObjectFromAssetNonBlocking(
            const NLS::Editor::EditorAssetDragPayload& payload,
            bool focusOnCreation = true,
            Engine::GameObject* p_parent = nullptr,
            std::optional<Maths::Vector3> placementOverride = std::nullopt);
        Engine::GameObject* CreateGameObjectFromAssetBlocking(
            const std::string& path,
            bool focusOnCreation = true,
            Engine::GameObject* p_parent = nullptr,
            std::optional<Maths::Vector3> placementOverride = std::nullopt);
        Engine::GameObject* CreateGameObjectFromAssetBlocking(
            const NLS::Editor::EditorAssetDragPayload& payload,
            bool focusOnCreation = true,
            Engine::GameObject* p_parent = nullptr,
            std::optional<Maths::Vector3> placementOverride = std::nullopt);
        Engine::GameObject* CreateGameObjectFromImportedPrefabArtifact(
            const NLS::Editor::EditorAssetDragPayload& payload,
            NLS::Engine::PrefabArtifact& prefab,
            bool focusOnCreation = true,
            Engine::GameObject* p_parent = nullptr,
            std::optional<Maths::Vector3> placementOverride = std::nullopt,
            PrefabInstancePreviewResourceHandoff previewResourceHandoff = {});
        Engine::GameObject* CreateGameObjectFromImportedPrefabArtifact(
            const NLS::Editor::EditorAssetDragPayload& payload,
            const NLS::Engine::PrefabArtifact& prefab,
            bool focusOnCreation = true,
            Engine::GameObject* p_parent = nullptr,
            std::optional<Maths::Vector3> placementOverride = std::nullopt,
            PrefabInstancePreviewResourceHandoff previewResourceHandoff = {});
        Engine::GameObject* CreateGameObjectFromImportedPrefabArtifact(
            const NLS::Editor::EditorAssetDragPayload& payload,
            std::shared_ptr<const NLS::Engine::PrefabArtifact> prefab,
            bool focusOnCreation = true,
            Engine::GameObject* p_parent = nullptr,
            std::optional<Maths::Vector3> placementOverride = std::nullopt,
            PrefabInstancePreviewResourceHandoff previewResourceHandoff = {});

			/**
			* Destroy an GameObject from his scene
		* @param p_focusOnCreation
		* @param p_parent
		*/
        bool DestroyGameObject(Engine::GameObject& p_GameObject);

		/**
		* Duplicate an GameObject
		* @param p_toDuplicate
		* @param p_forcedParent
		* @param bool
		*/
        void DuplicateGameObject(Engine::GameObject& p_toDuplicate, Engine::GameObject* p_forcedParent = nullptr, bool p_focus = true);
		#pragma endregion

		#pragma region GameObject_MANIPULATION
		/**
		* Select an GameObject and show him in inspector
		* @param p_target
		*/
        void SelectGameObject(Engine::GameObject& p_target);
        void SelectGameObjects(const std::vector<Engine::GameObject*>& targets, Engine::GameObject* active = nullptr);
        [[nodiscard]] std::vector<Engine::GameObject*> GetSelectedGameObjects() const;
        [[nodiscard]] Engine::GameObject* GetActiveGameObject() const;
        [[nodiscard]] bool IsGameObjectSelected(const Engine::GameObject& object) const;
        void RemoveGameObjectFromSelection(const Engine::GameObject& object);

		/**
		* Unselect any selected GameObject and clearing the inspector
		*/
		void UnselectGameObject();

		/**
		* Returns true if any GameObject is selected
		*/
		bool IsAnyGameObjectSelected() const;

		/**
		* Returns the GameObject only for a single selection; use GetActiveGameObject
		* or GetSelectedGameObjects for multi-selection.
		*/
        Engine::GameObject* GetSelectedGameObject() const;

		/**
		* Moves the camera to the target GameObject
		*/
        void MoveToTarget(Engine::GameObject& p_target);
		#pragma endregion

		#pragma region RESOURCE_MANAGEMENT
		/**
		* Compile every loaded shaders
		*/
		void CompileShaders();

		/**
		* Save every materials to their respective files
		*/
		void SaveMaterials();
		
		/**
		* Import an asset
		* @param p_initialDestinationDirectory
		*/
		bool ImportAsset(const std::string& p_initialDestinationDirectory);

		/**
		* Import an asset at location
		* @param p_destination
		*/
		bool ImportAssetAtLocation(const std::string& p_destination);

		/**
		* Returns the real path of a resource (complete absolute path)
		* @param p_path
		*/
		std::string GetRealPath(const std::string& p_path);

		/**
		* Returns the resource path of a file
		* @param p_path
		* @param p_isFromEngine
		*/
		std::string GetResourcePath(const std::string& p_path, bool p_isFromEngine = false);

		/**
		* Propagate the folder rename everywhere (Resource manager, scenes, materials...)
		* @param p_previousName
		* @param p_newName
		*/
		void PropagateFolderRename(std::string p_previousName, const std::string p_newName);

		/**
		* Propagate the folder destruction everywhere (Resource manager, scenes, materials...)
		* @param p_folderPath
		*/
		void PropagateFolderDestruction(std::string p_folderPath);

		/**
		* Propagate the script rename in scenes and inspector
		* @param p_previousName
		* @param p_newName
		*/
		void PropagateScriptRename(std::string p_previousName, std::string p_newName);

		/**
		* Propagate the file rename everywhere it is used
		* @param p_previousName
		* @param p_newName
		*/
		void PropagateFileRename(std::string p_previousName, std::string p_newName);

		/**
		* Propagate the file rename through concerned files
		* @param p_previousName
		* @param p_newName
		* @param p_fileType
		*/
		void PropagateFileRenameThroughSavedFilesOfType(const std::string& p_previousName, const std::string& p_newName, Utils::PathParser::EFileType p_fileType);
		#pragma endregion

		#pragma region SCENE
		/**
		* Load an empty scene. Any unsaved changes to the current scene will be discarded
		*/
		void LoadEmptyScene();

		/**
		* Save the current scene to the given path
		* @param p_path
		*/
		bool SaveCurrentSceneTo(const std::string& p_path);
        bool SaveSceneTo(Engine::Scene& scene, const std::string& path);
        void SaveSceneAs(Engine::Scene& scene);

		/**
		* Load a scene from the disk
		* @param p_path
		* @param p_absolute
		*/
		void LoadSceneFromDisk(const std::string& p_path, bool p_absolute = false);
        bool LoadSceneAdditiveFromDisk(const std::string& p_path, bool p_absolute = false);
        bool RestorePrefabInstancesForSceneFromDisk(
            Engine::Scene& scene,
            const NLS::Engine::ObjectGraphDocument& document,
            const std::string& scenePath,
            bool clearExistingRegistry = false,
            bool prioritizeMeshArtifactLoadsUntilSaturated = false);

        bool RestorePrefabInstancesForCurrentSceneFromDisk(
            bool prioritizeMeshArtifactLoadsUntilSaturated = false);

		/**
		* Returns true if the current scene has been loaded from disk
		*/
		bool IsCurrentSceneLoadedFromDisk() const;

		/**
		* Save the current scene to its disk location
		*/
		void SaveSceneChanges();
		bool SaveActivePrefabStage();
		bool CloseActivePrefabStage(bool saveBeforeClose);
		// Opens a prefab asset in Prefab Mode. `assetPath` is project-relative ("Assets/...");
		// `subAssetKey` selects the prefab artifact inside the source file (an unknown key falls
		// back to the manifest's primary prefab sub-asset).
		bool OpenPrefabStageFromAsset(std::string assetPath, std::string subAssetKey, std::string& error);
		// Reveals a project asset in the Asset Browser (select and ping).
		bool PingAsset(std::string projectRelativePath);

		/**
		* Mark the live scene that owns the actor as changed for persistence and rendering.
		* @param p_actor Actor whose owning scene should be invalidated
		*/
		void MarkOwningSceneDirty(Engine::GameObject& p_actor);

		/**
		* Save the current scene to a new disk location (Can create a duplication of the scene file)
		*/
		void SaveAs();

		/**
		* Ask whether unsaved scene changes should be saved before a destructive scene operation.
		* Returns false when the caller should cancel the operation.
		*/
		bool PromptSaveCurrentSceneIfDirty();
		#pragma endregion

		#pragma region BUILDING
		/**
		* Ask the user to select the build folder
		*/
		std::optional<std::string> SelectBuildFolder();

		/**
		* Build the current project with the selected build profile.
		* The editor delegates to NullusBuild so the UI and CI share one path.
		* @param p_autoRun
		* @param p_tempFolder
		* @param p_profileId empty selects the project default profile
		*/
		void Build(bool p_autoRun = false, bool p_tempFolder = false, const std::string& p_profileId = {});

		/**
		* Build the current project at the given location
		* @param p_configuration retained for callers that still name a configuration
		* @param p_buildPath
		* @param p_autoRun
		* @param p_profileId empty selects the project default profile
		*/
		void BuildAtLocation(
			const std::string& p_configuration,
			const std::string p_buildPath,
			bool p_autoRun = false,
			const std::string& p_profileId = {});
		#pragma endregion

		#pragma region ACTION_SYSTEM
		/**
		* Prepare an action for a future call
		* @param p_action
		* @param p_frames
		*/
			void DelayAction(std::function<void()> p_action, uint32_t p_frames = 1);
			void ScheduleImportedResourceTrim();
			bool TrackBackgroundTask(
				std::function<void()> task,
				NLS::Base::JobPriority priority = NLS::Base::JobPriority::Normal);
			bool TrackOpportunisticBackgroundTask(
				std::function<void()> task,
				NLS::Base::JobPriority priority = NLS::Base::JobPriority::Normal);
        struct SceneMutationToken
        {
            uint64_t mainSceneGeneration = 0u;
            uint64_t prefabStageGeneration = 0u;
        };
        SceneMutationToken CaptureSceneMutationToken() const;
        // All scene-facing editor modules obtain their stable Undo scope here.
        // Play sandbox activation is deliberately not a new Edit-scene scope.
        [[nodiscard]] NLS::Editor::UndoScopeId GetUndoScopeForScene(
            const Engine::Scene& scene) const;
        // Raises SceneManager's dirty marker when the edit-scene Undo scope holds
        // undoable work. Called once per frame; it only ever raises the marker,
        // because a save or a scene load lowers it themselves.
        void SynchronizeEditSceneDirtyMarker();
        [[nodiscard]] NLS::Editor::UndoScopeId GetActivePrefabStageUndoScope() const;
        void NotifyPrefabStageOpened();
        ListenerID TrackGameObjectDestroyedListener(std::function<void(Engine::GameObject&)> callback);
        void ReleaseGameObjectDestroyedListener(ListenerID listener);
        void ReleaseTrackedGameObjectDestroyedListeners();
        struct PendingAssetDropParentGuard
        {
            const Engine::GameObject* parentAddress = nullptr;
            ListenerID destroyedListener = InvalidListenerID;
            std::shared_ptr<bool> parentDestroyed;
        };
		void CompletePendingAssetDrop(
			std::string path,
			bool focusOnCreation,
			Engine::Scene* scene,
            SceneMutationToken sceneToken,
            PendingAssetDropParentGuard parentGuard,
			NLS::Editor::EditorAssetDragDropBridgeResult importResult);
		void QueuePrefabInstanceAssetResolution(
			NLS::Editor::PrefabInstanceRecord* instance,
			const NLS::Engine::PrefabArtifact* prefab,
			std::string label,
            PrefabInstancePreviewResourceHandoff previewResourceHandoff = {},
            PrefabInstanceAssetResolutionOptions options = {});

		/**
		* Execute every actions that should be executed at this frame (Decrement the frame counter for each actions)
		*/
		void ExecuteDelayedActions();
		#pragma endregion

	public:
        Event<Engine::GameObject&> GameObjectSelectedEvent;
        Event<Engine::GameObject&> GameObjectUnselectedEvent;
		Event<EEditorMode> EditorModeChangedEvent;
		Event<> PlayEvent;
        Event<> BuildEvent;

	private:
		Context& m_context;
		PanelsManager& m_panelsManager;

		EEditorMode m_editorMode = EEditorMode::EDIT;
        PlayModeController m_playController;
        NLS::Scripting::RuntimePlaySession m_runtimePlaySession;
        bool EnterPlaySession(uint64_t sessionId, std::string& error);
        bool ExitPlaySession(std::string& error);
        std::optional<NLS::Editor::PrefabStageState> m_prefabStageBeforePlay;
        PanelsManager::Layout m_layoutBeforePlay;
        std::string m_focusedPanelBeforePlay;
        std::vector<NLS::InstanceID> m_expandedBeforePlay;
        NLS::InstanceID m_selectionBeforePlay = NLS::InstanceID_None;
        NLS::Editor::InspectorTargetSet m_inspectorSelectionBeforePlay;
        bool m_playActivationFrozen = false;
        bool m_playMementoValid = false;

		std::vector<std::pair<uint32_t, std::function<void()>>> m_delayedActions;
		std::mutex m_delayedActionsMutex;
		std::vector<ListenerID> m_gameObjectDestroyedListeners;
        std::mutex m_gameObjectDestroyedListenersMutex;
        // Tracks every visible-scene activation, including Play sandbox
        // swaps, for transient async editor operations.
        uint64_t m_mainSceneGeneration = 0u;
        // The document key is deliberately independent from the scene path:
        // Save As must preserve Undo history for the same live Edit scene.
        // Both values rotate only after a successful real scene replacement,
        // never while entering or leaving the Play sandbox.
        std::string m_editSceneUndoDocumentKey = "edit-scene:1";
        uint64_t m_editSceneUndoGeneration = 1u;
        uint64_t m_prefabStageGeneration = 0u;
        EditorBackgroundTaskTracker m_backgroundTasks;
        ListenerID m_sceneSourcePathChangedListener = InvalidListenerID;
        ListenerID m_sceneDirtyStateChangedListener = InvalidListenerID;
        ListenerID m_sceneLoadListener = InvalidListenerID;
        ListenerID m_sceneLoadSucceededListener = InvalidListenerID;
        ListenerID m_sceneUnloadListener = InvalidListenerID;
        ListenerID m_gameObjectMarkedDestroyListener = InvalidListenerID;
        bool m_importedResourceTrimScheduled = false;

		//tinyxml2::XMLDocument m_sceneBackup;
		void RefreshWindowTitle();
	};
}

#include "Core/EditorActions.inl"
