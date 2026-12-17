#pragma once

#include <atomic>
#include <any>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "CoreDef.h"
#include "Core/ResourceManagement/ResourceHandle.h"
#include "Core/Assets/PluginAssetPath.h"
#include "Core/ServiceLocator.h"
#include "Containers/Map.h"
#include "Containers/Set.h"
#include "Containers/Vector.h"


namespace NLS::Core
{
	struct ResourceLoadProgress
	{
		std::string resourceType;
		std::string path;
		std::string message;
		bool completed = false;
		bool succeeded = false;
	};

	using ResourceLoadProgressCallback = std::function<void(const ResourceLoadProgress&)>;

	struct AsyncArtifactRequestDiagnostics
	{
		size_t totalRequests = 0u;
		size_t activeRequests = 0u;
		size_t readyRequests = 0u;
		size_t queuedRequests = 0u;
		size_t failedRequests = 0u;
		size_t previewRequests = 0u;
		size_t previewActiveRequests = 0u;
		size_t previewQueuedRequests = 0u;
		size_t runtimeUploadPendingRequests = 0u;
		size_t maxActiveRequests = 0u;
	};

	class NLS_RESOURCE_MANAGEMENT_API ResourceLoadProgressScope
	{
	public:
		explicit ResourceLoadProgressScope(ResourceLoadProgressCallback callback);
		~ResourceLoadProgressScope();

		ResourceLoadProgressScope(const ResourceLoadProgressScope&) = delete;
		ResourceLoadProgressScope& operator=(const ResourceLoadProgressScope&) = delete;

		static void Report(const ResourceLoadProgress& progress);

	private:
		ResourceLoadProgressCallback m_previousCallback;
	};

	/**
	* Handle the management of various resources of variable type
	*/
	template<typename T>
	class AResourceManager
	{
	public:
		AResourceManager()
			: m_instanceId(__NEXT_INSTANCE_ID.fetch_add(1u, std::memory_order_relaxed))
		{
			m_lifecycleToken->manager.store(this, std::memory_order_release);
		}

		AResourceManager(const AResourceManager&) = delete;
		AResourceManager& operator=(const AResourceManager&) = delete;

		virtual ~AResourceManager()
		{
			// Derived managers call CloseOwnerLifetime in their own destructor,
			// after releasing their records while their destroy hook was still
			// valid. Anything still pinned here belongs to an owner that outlived
			// the manager; its deleter sees the detached token and deliberately
			// leaves the object alone instead of calling a destroyed hook.
			m_lifecycleToken->manager.store(nullptr, std::memory_order_release);
		}

		/**
		 * Marks the manager as no longer able to run its destroy hook.
		 *
		 * Derived managers call this at the end of their destructor, after
		 * UnloadResources. Pins that survive that point leak deliberately rather
		 * than dispatch a virtual call on a partially destroyed manager.
		 */
		void CloseOwnerLifetime()
		{
			m_lifecycleToken->manager.store(nullptr, std::memory_order_release);
		}

		uint64_t GetInstanceId() const { return m_instanceId; }

		// A project session can resolve content-addressed paths through its manifest.
		// An empty optional leaves source and procedural paths with this manager.
		using PublishedArtifactLoader = std::function<std::optional<std::shared_ptr<T>>(const std::string&)>;
		void SetPublishedArtifactLoader(PublishedArtifactLoader loader)
		{
			std::lock_guard lock(m_resourcesMutex);
			m_publishedArtifactLoader = std::move(loader);
		}
		std::optional<T*> LoadPublishedArtifact(const std::string& path);

		/**
		* Handle the creation of a resource and register it
		* @param p_path
		*/
		T* LoadResource(const std::string& p_path);

		/**
		* Handle the destruction of a resource and unregister it
		* @param p_path
		*/
		void UnloadResource(const std::string& p_path);

		/**
		* Move a resource to the new given id (path)
		* @param p_previousPath
		* @param p_newPath
		*/
		bool MoveResource(const std::string& p_previousPath, const std::string& p_newPath);

		/**
		* Reload a resource
		* @param p_path
		*/
		void ReloadResource(const std::string& p_path);

		/**
		* Return true if the resource exists (= Is registered)
		* @param p_path
		*/
		bool IsResourceRegistered(const std::string& p_path);

		/**
		* Remove every registered resource from the lookup table and destroy
		* them. Versions still held by a pin are retired first and stay alive
		* until their last pin is released.
		*/
		void UnloadResources();

		/**
		* Register a resource and associate it with a given path.
		* After this method is called, the memory managment of the resource
		* belong the the Resource Manager (Pointer memory deallocation)
		* @param p_path
		* @param p_instance
		*/
		T* RegisterResource(const std::string& p_path, T* p_instance);

			// Publish only when the path has no live record. The raw candidate is
			// cleared when ownership transfers; otherwise its caller still owns it.
			T* RegisterResourceIfAbsent(const std::string& p_path, T*& p_instance);
			std::shared_ptr<T> RegisterSharedResourceIfAbsent(
				const std::string& p_path, std::shared_ptr<T> p_instance);

		/**
		* Unregister a resource (You have to destroy the resource before calling this method
		* to prevent memory leaks)
		* @param p_path
		*/
		void UnregisterResource(const std::string& p_path);

		/**
		* Return the instance linked to the given path or try to load it if not registered.
		* Otherwise it will return nullptr.
		* @param p_path
		* @param p_tryToLoadIfNotFound
		*/
		T* GetResource(const std::string& p_path, bool p_tryToLoadIfNotFound = true);

		// Non-blocking lookup for editor pumps that must yield while another
		// thread is registering or unloading resources.
		bool TryGetResource(const std::string& p_path, T*& p_resource);

		/**
		* Returns a strongly-owned, fixed-version view of the resource.
		* The record stays alive until the pin is released, even if the path is
		* unloaded or replaced meanwhile. Returns an empty pin when the resource
		* is not registered and cannot be loaded.
		*/
		ResourcePin<T> PinResource(const std::string& p_path, bool p_tryToLoadIfNotFound = true);
			ResourcePin<T> PinResourceInstance(const T* p_instance);

		/**
		* Non-blocking PinResource for render-thread paths that must not wait on
		* the manager lock. Returns nullopt when the lock is busy.
		*/
		std::optional<ResourcePin<T>> TryPinResource(const std::string& p_path);

		/**
		* Operator overload to get an instance linked to the given path.
		* @note See GetResource for more informations
		* @param p_path
		*/
		T* operator[](const std::string& p_path);

		/**
		* Provide asset paths for the resource managers
		* @important This method MUST be called before trying to access any resource from any resource manager
		* @param p_projectAssetsPath
		* @param p_engineAssetsPath
		*/
		static void ProvideAssetPaths(const std::string& p_projectAssetsPath, const std::string& p_engineAssetsPath);

		/**
		* Returns the resource map
		*/
		std::unordered_map<std::string, T*> GetResources() const;

		/** Returns the number of currently registered resources without copying the map. */
		[[nodiscard]] size_t GetResourceCount() const;

	protected:
		// Snapshot the current registrations while retaining their resource versions.
		std::vector<std::pair<std::string, ResourcePin<T>>> PinRegisteredResources() const;

		/**
		 * One owned resource version.
		 *
		 * The record is the single strong owner of the object. Handles and pins
		 * hold the record, so retiring a path never destroys an object another
		 * user still references; destruction happens exactly once, when the last
		 * owner of the record drops it.
		 */
		struct ResourceRecord
		{
			std::string registeredPath;
			std::shared_ptr<T> object;
			size_t estimatedBytes = 0u;
			uint64_t contentGeneration = 1u;
			// Set when the record no longer answers path lookups.
			bool retired = false;

			[[nodiscard]] T* Get() const noexcept { return object.get(); }
		};

		using ResourceRecordPtr = std::shared_ptr<ResourceRecord>;

		ResourceHandle<T> AcquireResourceHandle(
			ResourceLifetimeRegistry& p_registry,
			const ResourceLifetimeAcquireRequest& p_request);

		// Acquires a lifetime lease only when the exact registered path is
		// already present. Unlike AcquireResourceHandle this method never falls
		// through to LoadResource, which makes it suitable for resident preview
		// publication and other no-I/O probes.
		ResourceHandle<T> AcquireRegisteredResourceHandle(
			ResourceLifetimeRegistry& p_registry,
			const ResourceLifetimeAcquireRequest& p_request);
		size_t TrimUnusedResources(
			ResourceLifetimeRegistry& p_registry,
			ResourceLifetimeResourceType p_type,
			const ResourceLifetimeTrimOptions& p_options = {});

		virtual const char* GetResourceTypeName() const { return "Resource"; }
		virtual T* CreateResource(const std::string& p_path) = 0;
		virtual void DestroyResource(T* p_resource) = 0;
		virtual void DestroyResourceForPath(const std::string& p_path, T* p_resource);
		virtual void ReloadResource(T* p_resource, const std::string& p_path) = 0;
		virtual void OnResourceRegistered(const std::string& p_path, T* p_resource) {}
		virtual void OnResourceUnregistered(const std::string& p_path, T* p_resource) {}
		virtual void OnResourceMoved(const std::string& p_previousPath, const std::string& p_newPath, T* p_resource) {}
		virtual void OnAllResourcesUnregistered() {}
		static std::string GetRealPath(const std::string& p_path);
		static const std::string& GetProjectAssetsPath();
		static const std::string& GetEngineAssetsPath();

	private:
		inline static std::string __PROJECT_ASSETS_PATH = "";
		inline static std::string __ENGINE_ASSETS_PATH = "";
		inline static std::atomic<uint64_t> __NEXT_INSTANCE_ID { 1u };

		[[nodiscard]] ResourceRecordPtr FindRecordLocked(const std::string& p_path) const;
		ResourceRecordPtr PublishRecordLocked(
			const std::string& p_path,
			const std::shared_ptr<T>& p_object,
			ResourceRecordPtr p_previous);
		/** Takes ownership of a raw object without double-owning it. */
		std::shared_ptr<T> AdoptObject(const std::string& p_path, T* p_instance);
		[[nodiscard]] T* LookupLocked(const std::string& p_path) const;

		/**
		 * Lets a resource deleter decide whether the manager is still alive.
		 * `manager` is cleared in the manager destructor, so a pin that outlives
		 * its manager destroys the object without calling back into it.
		 */
		struct LifecycleToken
		{
			std::atomic<const void*> manager{ nullptr };
		};

		const uint64_t m_instanceId;
		mutable std::recursive_mutex m_resourcesMutex;
		PublishedArtifactLoader m_publishedArtifactLoader;
		std::shared_ptr<LifecycleToken> m_lifecycleToken = std::make_shared<LifecycleToken>();
		// Every live and retired version. m_recordsByPath and m_resources only
		// point at the current one; a retired record lives on through the
		// handles/pins that still reference it.
		NLS::Vector<ResourceRecordPtr, Base::AllocationCategory::Rendering> m_records;
		NLS::Map<std::string, ResourceRecordPtr, Base::AllocationCategory::Rendering> m_recordsByPath;
		NLS::Map<std::string, T*, Base::AllocationCategory::Rendering> m_resources;
		NLS::Set<std::string, Base::AllocationCategory::Rendering> m_lifetimeManagedResources;
	};
}

#include "Core/ResourceManagement/AResourceManager.inl"
