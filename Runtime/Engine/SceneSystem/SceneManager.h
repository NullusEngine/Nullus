#pragma once


#include <functional>
#include <memory>
#include <optional>
#include <filesystem>
#include <string>
#include <vector>
#include <cstdint>
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectGraphDocument.h"
#include "EngineDef.h"
namespace NLS::Engine
{
class AssetLoadService;
class RuntimeAssetDatabase;
struct RuntimeAssetRef;
    NLS_ENGINE_API std::optional<ObjectGraphDocument> ReadSceneAsset(
        const AssetLoadService& assets, const RuntimeAssetRef& reference, std::string& error);
    struct SceneLoadProgress
    {
        float normalizedProgress = 0.0f;
        std::string message;
    };

    using SceneLoadProgressCallback = std::function<void(const SceneLoadProgress&)>;

    struct LoadedSceneInfo
    {
        Scene* scene = nullptr;
        std::string name;
        std::string sourcePath;
        uint64_t sessionId = 0u;
        bool loadedFromDisk = false;
        bool dirty = false;
        bool active = false;
    };

	/**
	* The scene manager of the current scene
	*/
	class NLS_ENGINE_API SceneManager
	{
	public:

		/** 
		* Default constructor
		* @param p_sceneRootFolder (Optional)
		*/
		SceneManager(const std::string& p_sceneRootFolder = "");

		/**
		* Default destructor
		*/
		~SceneManager();

		/**
		* Update
		*/
		void Update();

		/**
		* Queue a source-document scene load until physics callbacks are complete.
		* This is an authoring/document path; published runtime scenes use LoadSceneAsset.
		*/
		void LoadAndPlayDelayed(const std::string& p_path, bool p_absolute = false);

		/**
		* Load an empty scene in memory
		*/
		void LoadEmptyScene();

		/**
		* Load an empty lighted scene in memory
		*/
		void LoadEmptyLightedScene();

		/**
		* Load specific scene in memory
		* @param p_scenePath
		* @param p_absolute (If this setting is set to true, the scene loader will ignore the "SceneRootFolder" given on SceneManager construction)
		*/
		bool LoadScene(const std::string& p_path, bool p_absolute = false);
		bool LoadScene(
            const std::string& p_path,
            bool p_absolute,
            const SceneLoadProgressCallback& p_progressCallback);

        // Editor authoring support. LoadScene remains a single-mode replacement;
        // these entries append scenes while preserving the current active scene.
        bool LoadSceneAdditive(
            const std::string& p_path,
            bool p_absolute = false,
            const SceneLoadProgressCallback& p_progressCallback = {});
        Scene& CreateEmptyAdditiveScene(std::string name = {});
        bool SetActiveScene(Scene& scene);
        bool UnloadScene(Scene& scene);
        bool SaveScene(Scene& scene, const std::string& path);
        void MarkSceneSaved(Scene& scene, const std::string& path);
        [[nodiscard]] std::vector<LoadedSceneInfo> GetLoadedScenes() const;
        [[nodiscard]] bool IsLoadedScene(const Scene& scene) const;
        [[nodiscard]] std::string GetSceneSourcePath(const Scene& scene) const;
        [[nodiscard]] bool HasUnsavedSceneChanges(const Scene& scene) const;
        [[nodiscard]] uint64_t GetSceneSessionId(const Scene& scene) const;
        void MarkSceneDirty(Scene& scene);
        void MarkSceneClean(Scene& scene);

        /// @brief Opens a scene from a path-based player publication.
        /// @param database Mounted runtime files.
        /// @param reference Logical scene file and local ID.
        /// @param progressCallback Optional scene activation progress.
        /// @return True when the transferred scene was activated.
        bool LoadSceneAsset(
            const RuntimeAssetDatabase& database,
            const RuntimeAssetRef& reference,
            const SceneLoadProgressCallback& progressCallback = {});

        /// @brief Resolves a script-facing scene path against packaged runtime files.
        /// @param database Mounted runtime files.
        /// @param path Scene path relative to the project Assets root.
        /// @param progressCallback Optional scene activation progress.
        /// @return True when a matching scene was activated.
        bool LoadSceneAssetBySourcePath(
            const RuntimeAssetDatabase& database,
            const std::string& path,
            const SceneLoadProgressCallback& progressCallback = {});

        /// @brief Opens a scene against a retained development publication.
        /// @param assets Development resource session.
        /// @param reference Source and object key.
        /// @param progressCallback Optional scene activation progress.
        /// @return True after activation.
        bool LoadSceneAsset(
            AssetLoadService& assets,
            const RuntimeAssetRef& reference,
            const SceneLoadProgressCallback& progressCallback = {});

        // Script-facing path requests are resolved through the runtime manifest;
        // the path is relative to the project Assets root, as it is for LoadScene.
        bool LoadSceneAssetBySourcePath(
            AssetLoadService& assets,
            const std::string& path,
            const SceneLoadProgressCallback& progressCallback = {});

		/**
		* Save the current scene to the given path
		* @param p_path
		*/
		bool SaveCurrentScene(const std::string& p_path);

		/**
		* Save any scene to the given path using the engine scene file format.
		* This does not mutate the current scene manager state.
		* @param p_scene
		* @param p_path
		*/
		static bool SaveSceneToPath(const Scene& p_scene, const std::string& p_path);

		/**
		* Destroy current scene from memory
		*/
		void UnloadCurrentScene();

        /// @brief Clones the Edit scene into an isolated Play sandbox.
        /// @param p_error Optional failure details.
        /// @param preloadReferences Verify and preload referenced artifacts before instantiation.
        /// @return True when the sandbox is active. Failure leaves the Edit scene untouched.
        /// @note Preloading is opt-in for the editor. Player scene loading always defers references.
        bool BeginPlaySandbox(std::string* p_error = nullptr, bool preloadReferences = false);

        /**
         * Stop discarding the active Play scene and restore the suspended Edit
         * scene. A failure leaves the current Play scene active so callers can
         * keep editor mutation history frozen.
         */
        bool DiscardPlaySandbox(std::string* p_error = nullptr);

        [[nodiscard]] bool IsPlaySandboxActive() const;

		/**
		* Return true if a scene is currently loaded
		*/
		bool HasCurrentScene() const;

		/*
		* Return current loaded scene
		*/
		Scene* GetCurrentScene() const;

        const NLS::Engine::ObjectGraphDocument* GetLastLoadedSceneDocument() const;
        const NLS::Engine::ObjectGraphDocument* GetLastLoadedSceneDocument(const Scene& scene) const;

		/**
		* Return the current scene source path
		*/
		std::string GetCurrentSceneSourcePath() const;

		/**
		* Return true if the currently loaded scene has been loaded from a file
		*/
		bool IsCurrentSceneLoadedFromDisk() const;

		/**
		* Store the given path as the current scene source path
		* @param p_path
		*/
		void StoreCurrentSceneSourcePath(const std::string& p_path);

		/**
		* Reset the current scene source path to an empty string
		*/
		void ForgetCurrentSceneSourcePath();

		/**
		* Mark the current scene as changed since the last save/load.
		*/
		void MarkCurrentSceneDirty();

		/**
		* Mark the current scene as matching its last saved/loaded state.
		*/
		void MarkCurrentSceneClean();

		/**
		* Return true if the current scene has unsaved edits.
		*/
		bool HasUnsavedSceneChanges() const;

	public:
		NLS::Event<> SceneLoadEvent;
		// Fired only after a scene replacement has committed successfully.  The
		// legacy SceneLoadEvent remains the activation notification used by
		// runtime/editor views and can also be emitted by the failed-load fallback.
		NLS::Event<> SceneLoadSucceededEvent;
		NLS::Event<> SceneUnloadEvent;
		NLS::Event<const std::string&> CurrentSceneSourcePathChangedEvent;
		NLS::Event<bool> CurrentSceneDirtyStateChangedEvent;
        NLS::Event<> LoadedScenesChangedEvent;
        NLS::Event<const Scene&, bool> SceneDirtyStateChangedEvent;
        NLS::Event<Scene&> SceneAddedEvent;
        NLS::Event<Scene&> SceneRemovingEvent;

	private:
        bool LoadPublishedScene(const RuntimeAssetDatabase& database, const AssetLoadService* development,
                                const RuntimeAssetRef& reference, const SceneLoadProgressCallback& progressCallback);
        bool ReplacePlaySandbox(std::unique_ptr<Scene> p_replacement, std::string* p_error = nullptr);

        struct AdditionalScene
        {
            std::unique_ptr<Scene> scene;
            std::string name;
            std::string sourcePath;
            uint64_t sessionId = 0u;
            bool loadedFromDisk = false;
            bool dirty = false;
            std::optional<NLS::Engine::ObjectGraphDocument> lastLoadedDocument;
        };
        [[nodiscard]] AdditionalScene TakeCurrentSceneForTransfer();
        [[nodiscard]] AdditionalScene* FindAdditionalScene(const Scene& scene);
        [[nodiscard]] const AdditionalScene* FindAdditionalScene(const Scene& scene) const;

		const std::string m_sceneRootFolder;
		Scene* m_currentScene = nullptr;
        std::vector<AdditionalScene> m_additionalScenes;
        uint64_t m_nextSceneSessionId = 0u;
        uint64_t m_currentSceneSessionId = 0u;
        std::vector<Scene*> m_sceneOrder;

        // During Play, m_currentScene points at this ObjectGraph clone while
        // m_editSceneBeforePlay remains alive and untouched. Keep ownership
        // explicit so ordinary scene unload paths cannot delete either twice.
        Scene* m_editSceneBeforePlay = nullptr;
        std::unique_ptr<Scene> m_playSceneSandbox;
        bool m_playSandboxDirty = false;

		bool m_currentSceneLoadedFromPath = false;
		std::string m_currentSceneSourcePath = "";
		bool m_currentSceneDirty = false;
        std::optional<NLS::Engine::ObjectGraphDocument> m_lastLoadedSceneDocument;

		std::function<void()> m_delayedLoadCall;
	};
}
