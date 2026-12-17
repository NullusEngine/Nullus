#pragma once

#include <algorithm>
#include <filesystem>

#include "Assets/ArtifactLoadTelemetry.h"
#include "Core/ResourceManagement/AResourceManager.h"

namespace NLS::Core
{
	/**
	 * Single ownership model.
	 *
	 * Every version is one shared_ptr<T> whose deleter routes through
	 * DestroyResourceForPath. m_records holds the manager's own reference;
	 * handles and pins hold the ResourceRecord, which holds that same shared_ptr.
	 * Retiring a path therefore only drops the manager's reference: the object
	 * survives while any handle or pin is alive and is destroyed exactly once,
	 * outside the manager lock, on the last release.
	 *
	 * The deleter captures a weak manager-liveness token instead of `this`, so a
	 * pin that outlives its manager destroys the object without touching a
	 * destroyed manager.
	 */
	template<typename T>
	inline typename AResourceManager<T>::ResourceRecordPtr AResourceManager<T>::FindRecordLocked(const std::string& p_path) const
	{
		const auto found = m_recordsByPath.find(p_path);
		return found != m_recordsByPath.end() ? found->second : nullptr;
	}

	template<typename T>
	inline T* AResourceManager<T>::LookupLocked(const std::string& p_path) const
	{
		const auto found = m_resources.find(p_path);
		return found != m_resources.end() ? found->second : nullptr;
	}

	template<typename T>
	inline std::shared_ptr<T> AResourceManager<T>::AdoptObject(
		const std::string& p_path,
		T* p_instance)
	{
		if (p_instance == nullptr)
			return {};

		// Destruction always goes through the owning manager's hook: several
		// resource types (Shader, for one) keep a private destructor and may only
		// be released by their loader. A pin that outlives its manager cannot do
		// that safely, so it intentionally leaks instead of guessing.
		auto lifetime = m_lifecycleToken;
		auto* manager = this;
		auto destroy = [manager, p_path](T* resource)
		{
			manager->DestroyResourceForPath(p_path, resource);
		};
		return std::shared_ptr<T>(
			p_instance,
			[destroy = std::move(destroy), lifetime](T* resource) noexcept
			{
				if (lifetime != nullptr &&
					lifetime->manager.load(std::memory_order_acquire) != nullptr)
				{
					destroy(resource);
				}
				// Manager already destroyed: leave the object alone rather than
				// dispatch a virtual call on a destroyed manager.
			});
	}

	template<typename T>
	inline typename AResourceManager<T>::ResourceRecordPtr AResourceManager<T>::PublishRecordLocked(
		const std::string& p_path,
		const std::shared_ptr<T>& p_object,
		ResourceRecordPtr p_previous)
	{
		auto record = std::make_shared<ResourceRecord>();
		record->registeredPath = p_path;
		record->object = p_object;
		record->contentGeneration = p_previous != nullptr ? p_previous->contentGeneration + 1u : 1u;

		m_recordsByPath[p_path] = record;
		m_records.push_back(record);
		m_resources[p_path] = p_object.get();
		if (p_previous)
		{
			p_previous->retired = true;
			std::erase(m_records, p_previous);
			OnResourceUnregistered(p_path, p_previous->object.get());
		}
		return record;
	}

	template<typename T>
	inline std::optional<T*> AResourceManager<T>::LoadPublishedArtifact(const std::string& path)
	{
		PublishedArtifactLoader loader;
		{
			std::lock_guard lock(m_resourcesMutex);
			loader = m_publishedArtifactLoader;
		}
		if (!loader)
			return std::nullopt;
		auto resource = loader(path);
		if (!resource)
			return std::nullopt;
		if (!*resource)
			return static_cast<T*>(nullptr);
		ResourceRecordPtr previous;
		{
			std::lock_guard lock(m_resourcesMutex);
			previous = FindRecordLocked(path);
			if (previous && previous->object == *resource)
				return resource->get();
			PublishRecordLocked(path, *resource, previous);
			m_lifetimeManagedResources.insert(ResourceLifetimeRegistry::NormalizeResourcePath(path));
			OnResourceRegistered(path, resource->get());
		}
		return resource->get();
	}

	template<typename T>
	inline T* AResourceManager<T>::LoadResource(const std::string & p_path)
	{
		if (const auto published = LoadPublishedArtifact(p_path))
			return *published;
		if (auto resource = GetResource(p_path, false); resource)
			return resource;

		const auto* resourceType = GetResourceTypeName();
		ResourceLoadProgressScope::Report({
			resourceType,
			p_path,
			std::string("Loading ") + resourceType + ": " + p_path,
			false,
			false
		});
		auto* newResource = CreateResource(p_path);
		ResourceLoadProgressScope::Report({
			resourceType,
			p_path,
			std::string(newResource ? "Loaded " : "Failed to load ") + resourceType + ": " + p_path,
			true,
			newResource != nullptr
		});
		if (!newResource)
			return nullptr;

		T* registeredResource = nullptr;
		bool ownsNewResource = false;
		{
			std::lock_guard lock(m_resourcesMutex);
			if (auto resource = m_resources.find(p_path); resource != m_resources.end())
			{
				registeredResource = resource->second;
				ownsNewResource = false;
			}
			else
			{
				// A concurrent load may have published this exact object under
				// another path. Adopting it again would create a second control
				// block for the same pointer, so leave ownership where it is.
				const auto alreadyRegistered = std::find_if(
					m_records.begin(),
					m_records.end(),
					[newResource](const auto& record)
					{
						return record != nullptr && !record->retired && record->object.get() == newResource;
					});
				if (alreadyRegistered != m_records.end())
				{
					registeredResource = newResource;
					ownsNewResource = false;
				}
				else
				{
					PublishRecordLocked(p_path, AdoptObject(p_path, newResource), nullptr);
					registeredResource = newResource;
					ownsNewResource = true;
					OnResourceRegistered(p_path, registeredResource);
				}
			}
		}

		// Only the load that published this pointer may destroy it on failure.
		if (!ownsNewResource && registeredResource != newResource)
			DestroyResource(newResource);

		return registeredResource;
	}

	template<typename T>
	inline void AResourceManager<T>::UnloadResource(const std::string & p_path)
	{
		// Destroy outside the manager lock: resource destructors may call the
		// driver, the RHI or another manager.
		ResourceRecordPtr retired;
		{
			std::lock_guard lock(m_resourcesMutex);
			const auto found = FindRecordLocked(p_path);
			if (found == nullptr)
				return;

			m_recordsByPath.erase(p_path);
			m_resources.erase(p_path);
			m_lifetimeManagedResources.erase(ResourceLifetimeRegistry::NormalizeResourcePath(p_path));

			found->retired = true;
			auto live = std::find(m_records.begin(), m_records.end(), found);
			if (live != m_records.end())
				m_records.erase(live);
			// Erase the registration state before callbacks run: they may re-enter.
			OnResourceUnregistered(p_path, found->object.get());
			retired = found;
		}
		retired.reset();
	}

	template<typename T>
	inline bool AResourceManager<T>::MoveResource(const std::string & p_previousPath, const std::string & p_newPath)
	{
		std::lock_guard lock(m_resourcesMutex);
		const auto previous = m_resources.find(p_previousPath);
		if (previous != m_resources.end() && m_resources.find(p_newPath) == m_resources.end())
		{
			auto* resource = previous->second;
			m_resources[p_newPath] = resource;
			m_resources.erase(previous);

			const auto previousRecord = m_recordsByPath.find(p_previousPath);
			if (previousRecord != m_recordsByPath.end())
			{
				auto record = previousRecord->second;
				m_recordsByPath.erase(previousRecord);
				m_recordsByPath[p_newPath] = record;
				record->registeredPath = p_newPath;
			}

			const auto previousNormalizedPath = ResourceLifetimeRegistry::NormalizeResourcePath(p_previousPath);
			if (m_lifetimeManagedResources.erase(previousNormalizedPath) > 0u)
				m_lifetimeManagedResources.insert(ResourceLifetimeRegistry::NormalizeResourcePath(p_newPath));
			OnResourceMoved(p_previousPath, p_newPath, resource);
			return true;
		}

		return false;
	}

	template<typename T>
	inline void AResourceManager<T>::ReloadResource(const std::string& p_path)
	{
		if (auto resource = GetResource(p_path, false); resource)
		{
			ReloadResource(resource, p_path);
		}
	}

	template<typename T>
	inline bool AResourceManager<T>::IsResourceRegistered(const std::string & p_path)
	{
		std::lock_guard lock(m_resourcesMutex);
		return m_resources.find(p_path) != m_resources.end();
	}

	template<typename T>
	inline void AResourceManager<T>::UnloadResources()
	{
		NLS::Vector<ResourceRecordPtr, Base::AllocationCategory::Rendering> liveRecords;
		{
			std::lock_guard lock(m_resourcesMutex);
			liveRecords = std::move(m_records);
			m_records.clear();
			m_recordsByPath.clear();
			m_resources.clear();
			m_lifetimeManagedResources.clear();
			for (auto& record : liveRecords)
			{
				if (record != nullptr)
					record->retired = true;
			}
			OnAllResourcesUnregistered();
		}

		// Objects still pinned stay alive until their last owner drops them.
		liveRecords.clear();
	}

	template<typename T>
	inline T* AResourceManager<T>::RegisterResource(const std::string& p_path, T* p_instance)
	{
		ResourceRecordPtr previousRecord;
		{
			std::lock_guard lock(m_resourcesMutex);
			previousRecord = FindRecordLocked(p_path);
			PublishRecordLocked(p_path, AdoptObject(p_path, p_instance), previousRecord);
			m_lifetimeManagedResources.erase(ResourceLifetimeRegistry::NormalizeResourcePath(p_path));
			OnResourceRegistered(p_path, p_instance);
		}

		// A pin still holding the replaced version keeps it alive past this call.
		previousRecord.reset();
		return p_instance;
	}

	template<typename T>
	inline T* AResourceManager<T>::RegisterResourceIfAbsent(const std::string& p_path, T*& p_instance)
	{
		if (!p_instance)
			return nullptr;
		std::lock_guard lock(m_resourcesMutex);
		if (const auto existing = FindRecordLocked(p_path); existing && !existing->retired)
		{
			if (existing->object.get() == p_instance)
				p_instance = nullptr;
			return existing->object.get();
		}
		auto* published = p_instance;
		PublishRecordLocked(p_path, AdoptObject(p_path, p_instance), nullptr);
		m_lifetimeManagedResources.erase(ResourceLifetimeRegistry::NormalizeResourcePath(p_path));
		OnResourceRegistered(p_path, published);
		p_instance = nullptr;
		return published;
	}

	template<typename T>
	inline std::shared_ptr<T> AResourceManager<T>::RegisterSharedResourceIfAbsent(
		const std::string& p_path, std::shared_ptr<T> p_instance)
	{
		if (!p_instance)
			return {};
		{
			std::lock_guard lock(m_resourcesMutex);
			if (const auto existing = FindRecordLocked(p_path); existing && !existing->retired)
				return existing->object;
			PublishRecordLocked(p_path, p_instance, nullptr);
			m_lifetimeManagedResources.insert(ResourceLifetimeRegistry::NormalizeResourcePath(p_path));
			OnResourceRegistered(p_path, p_instance.get());
		}
		return p_instance;
	}

	template<typename T>
	inline ResourceHandle<T> AResourceManager<T>::AcquireResourceHandle(
		ResourceLifetimeRegistry& p_registry,
		const ResourceLifetimeAcquireRequest& p_request)
	{
		const auto resourcePath = p_request.path;
		const auto resourceId = p_registry.Acquire(p_request);
		if (resourceId.normalizedPath.empty())
			return {};
		if (!GetResource(resourcePath, false) && !LoadResource(resourcePath))
		{
			p_registry.Release(resourceId, p_request.ownerToken);
			return {};
		}
		ResourceRecordPtr record;
		{
			std::lock_guard lock(m_resourcesMutex);
			m_lifetimeManagedResources.insert(ResourceLifetimeRegistry::NormalizeResourcePath(resourcePath));
			record = FindRecordLocked(resourcePath);
		}

		// Fixed-version accessor: the handle resolves the record captured here,
		// never the current path binding. A newer registration therefore cannot
		// silently rebind an existing handle. A retired record stays readable for
		// its existing holders; registry generation invalidation is what makes
		// the handle stale.
		return ResourceHandle<T>(
			p_registry,
			resourceId,
			p_request.ownerToken,
			[record](const ResourceId&) -> T*
			{
				if (record == nullptr || record->object == nullptr)
					return nullptr;
				return record->object.get();
			},
			record);
	}

	template<typename T>
	inline size_t AResourceManager<T>::TrimUnusedResources(
		ResourceLifetimeRegistry& p_registry,
		ResourceLifetimeResourceType p_type,
		const ResourceLifetimeTrimOptions& p_options)
	{
		size_t unloadedCount = 0u;
		for (const auto& [path, resource] : GetResources())
		{
			(void)resource;
			if (p_registry.HasActiveOwners(p_type, path))
			{
				NLS::Core::RecordArtifactLoadTelemetry({
					NLS::Core::ArtifactLoadTelemetryStage::LifetimeTrimSkip,
					{},
					p_registry.GetEstimatedBytes(p_type, path),
					ResourceLifetimeRegistry::NormalizeResourcePath(path) });
			}
		}

		std::unordered_map<std::string, std::vector<std::string>> normalizedResourceIndex;
		{
			std::lock_guard lock(m_resourcesMutex);
			normalizedResourceIndex.reserve(m_resources.size());
			for (auto it = m_resources.begin(); it != m_resources.end(); ++it)
				normalizedResourceIndex[ResourceLifetimeRegistry::NormalizeResourcePath(it->first)].push_back(it->first);
		}

		for (const auto& candidate : p_registry.CollectTrimCandidates(p_options))
		{
			if (candidate.type != p_type)
				continue;

			{
				// TryBeginEviction below covers registry leases. This gate covers
				// the other owner kind: a live handle or pin holds the record
				// itself (not the object, which the record owns), so any
				// reference beyond the manager's own bookkeeping means an
				// external user still holds this version.
				//
				// Baseline is exactly two while the record is registered: one
				// reference in m_records and one in m_recordsByPath.
				constexpr long kManagerRecordReferences = 2;
				std::lock_guard lock(m_resourcesMutex);
				bool externallyOwned = false;
				for (const auto& record : m_records)
				{
					if (record == nullptr || record->retired)
						continue;
					if (ResourceLifetimeRegistry::NormalizeResourcePath(record->registeredPath) != candidate.normalizedPath)
						continue;
					if (record.use_count() > kManagerRecordReferences)
					{
						externallyOwned = true;
						break;
					}
				}
				if (externallyOwned)
				{
					NLS::Core::RecordArtifactLoadTelemetry({
						NLS::Core::ArtifactLoadTelemetryStage::LifetimeTrimSkip,
						{},
						candidate.estimatedBytes,
						candidate.normalizedPath });
					continue;
				}
			}

			if (!p_registry.TryBeginEviction(candidate))
				continue;

			std::vector<std::string> registeredPaths;
			{
				std::lock_guard lock(m_resourcesMutex);
				if (const auto found = normalizedResourceIndex.find(candidate.normalizedPath); found != normalizedResourceIndex.end())
				{
					registeredPaths = found->second;
					normalizedResourceIndex.erase(found);
				}
			}

			std::vector<ResourceRecordPtr> recordsToRetire;
			{
				std::lock_guard lock(m_resourcesMutex);
				for (const auto& registeredPath : registeredPaths)
				{
					const auto found = FindRecordLocked(registeredPath);
					if (found != nullptr)
					{
						recordsToRetire.push_back(found);
						found->retired = true;
						auto live = std::find(m_records.begin(), m_records.end(), found);
						if (live != m_records.end())
							m_records.erase(live);
						m_recordsByPath.erase(registeredPath);
						m_resources.erase(registeredPath);
						OnResourceUnregistered(registeredPath, found->object.get());
					}
					m_lifetimeManagedResources.erase(ResourceLifetimeRegistry::NormalizeResourcePath(registeredPath));
				}
			}

			if (!p_registry.CompleteEviction(candidate.type, candidate.normalizedPath))
			{
				// A new owner acquired the version while we were working. Put the
				// registrations back instead of destroying a resource in use.
				std::lock_guard lock(m_resourcesMutex);
				for (auto& record : recordsToRetire)
				{
					if (record == nullptr || record->object == nullptr)
						continue;
					record->retired = false;
					m_records.push_back(record);
					m_recordsByPath[record->registeredPath] = record;
					m_resources[record->registeredPath] = record->object.get();
					m_lifetimeManagedResources.insert(
						ResourceLifetimeRegistry::NormalizeResourcePath(record->registeredPath));
					OnResourceRegistered(record->registeredPath, record->object.get());
				}
				continue;
			}

			if (registeredPaths.empty())
			{
				++unloadedCount;
				continue;
			}

			for (auto& record : recordsToRetire)
			{
				if (record != nullptr && record->object != nullptr)
					++unloadedCount;
				record.reset();
			}
			NLS::Core::RecordArtifactLoadTelemetry({
				NLS::Core::ArtifactLoadTelemetryStage::Eviction,
				{},
				candidate.estimatedBytes,
				candidate.normalizedPath });
		}
		return unloadedCount;
	}

	template<typename T>
	inline void AResourceManager<T>::DestroyResourceForPath(const std::string&, T* p_resource)
	{
		DestroyResource(p_resource);
	}

	template<typename T>
	inline void AResourceManager<T>::UnregisterResource(const std::string & p_path)
	{
		ResourceRecordPtr retired;
		{
			std::lock_guard lock(m_resourcesMutex);
			const auto found = FindRecordLocked(p_path);
			if (found != nullptr)
			{
				found->retired = true;
				auto live = std::find(m_records.begin(), m_records.end(), found);
				if (live != m_records.end())
					m_records.erase(live);
				m_recordsByPath.erase(p_path);
				m_resources.erase(p_path);
				OnResourceUnregistered(p_path, found->object.get());
				retired = found;
			}
			m_lifetimeManagedResources.erase(ResourceLifetimeRegistry::NormalizeResourcePath(p_path));
		}
		retired.reset();
	}

	template<typename T>
	inline T* AResourceManager<T>::GetResource(const std::string& p_path, bool p_tryToLoadIfNotFound)
	{
		if (p_tryToLoadIfNotFound)
			return LoadResource(p_path);
		std::lock_guard lock(m_resourcesMutex);
		return LookupLocked(p_path);
	}

	template<typename T>
	inline ResourcePin<T> AResourceManager<T>::PinResource(
		const std::string& p_path,
		bool p_tryToLoadIfNotFound)
	{
		{
			std::lock_guard lock(m_resourcesMutex);
			if (const auto found = FindRecordLocked(p_path); found != nullptr && !found->retired)
				return ResourcePin<T>(found->object.get(), found);
		}

		if (p_tryToLoadIfNotFound)
			(void)LoadResource(p_path);

		std::lock_guard lock(m_resourcesMutex);
		const auto found = FindRecordLocked(p_path);
		if (found == nullptr || found->retired)
			return {};
		return ResourcePin<T>(found->object.get(), found);
	}

	template<typename T>
	inline ResourcePin<T> AResourceManager<T>::PinResourceInstance(const T* p_instance)
	{
		if (!p_instance)
			return {};
		std::lock_guard lock(m_resourcesMutex);
		const auto found = std::find_if(m_records.begin(), m_records.end(), [p_instance](const auto& record)
		{
			return record && !record->retired && record->object.get() == p_instance;
		});
		return found == m_records.end() ? ResourcePin<T>{} : ResourcePin<T>((*found)->object.get(), *found);
	}

	template<typename T>
	inline std::optional<ResourcePin<T>> AResourceManager<T>::TryPinResource(const std::string& p_path)
	{
		std::unique_lock lock(m_resourcesMutex, std::try_to_lock);
		if (!lock.owns_lock())
			return std::nullopt;
		const auto found = FindRecordLocked(p_path);
		if (found == nullptr || found->retired)
			return ResourcePin<T>();
		return ResourcePin<T>(found->object.get(), found);
	}

	template<typename T>
	inline ResourceHandle<T> AResourceManager<T>::AcquireRegisteredResourceHandle(
		ResourceLifetimeRegistry& p_registry,
		const ResourceLifetimeAcquireRequest& p_request)
	{
		if (p_request.path.empty())
			return {};

		ResourceRecordPtr record;
		{
			std::lock_guard lock(m_resourcesMutex);
			record = FindRecordLocked(p_request.path);
			if (record == nullptr || record->retired)
				return {};
		}

		const auto resourceId = p_registry.Acquire(p_request);
		if (resourceId.normalizedPath.empty())
			return {};

		// The manager can be concurrently unloaded between the first probe and
		// lease construction. Drop the registry lease instead of exposing a
		// handle whose resolver would immediately return null.
		{
			std::lock_guard lock(m_resourcesMutex);
			const auto live = FindRecordLocked(p_request.path);
			if (live == nullptr || live->retired)
			{
				p_registry.Release(resourceId, p_request.ownerToken);
				return {};
			}
			m_lifetimeManagedResources.insert(ResourceLifetimeRegistry::NormalizeResourcePath(p_request.path));
			record = live;
		}

		return ResourceHandle<T>(
			p_registry,
			resourceId,
			p_request.ownerToken,
			[this, resourcePath = p_request.path](const ResourceId&) -> T*
			{
				std::lock_guard lock(m_resourcesMutex);
				return LookupLocked(resourcePath);
			},
			record);
	}

	template<typename T>
	inline bool AResourceManager<T>::TryGetResource(
		const std::string& p_path,
		T*& p_resource)
	{
		p_resource = nullptr;
		std::unique_lock lock(m_resourcesMutex, std::try_to_lock);
		if (!lock.owns_lock())
			return false;

		p_resource = LookupLocked(p_path);
		return true;
	}

	template<typename T>
	inline T* AResourceManager<T>::operator[](const std::string & p_path)
	{
		return GetResource(p_path);
	}

	template<typename T>
	inline void AResourceManager<T>::ProvideAssetPaths(const std::string & p_projectAssetsPath, const std::string & p_engineAssetsPath)
	{
		__PROJECT_ASSETS_PATH	= p_projectAssetsPath;
		__ENGINE_ASSETS_PATH	= p_engineAssetsPath;
	}

	template<typename T>
	inline std::unordered_map<std::string, T*> AResourceManager<T>::GetResources() const
	{
		std::lock_guard lock(m_resourcesMutex);
		return std::unordered_map<std::string, T*>(m_resources.begin(), m_resources.end());
	}

	template<typename T>
	inline size_t AResourceManager<T>::GetResourceCount() const
	{
		std::lock_guard lock(m_resourcesMutex);
		return m_resources.size();
	}

	template<typename T>
	inline std::vector<std::pair<std::string, ResourcePin<T>>> AResourceManager<T>::PinRegisteredResources() const
	{
		std::lock_guard lock(m_resourcesMutex);
		std::vector<std::pair<std::string, ResourcePin<T>>> resources;
		resources.reserve(m_recordsByPath.size());
		for (const auto& [path, record] : m_recordsByPath)
			if (record && !record->retired && record->object)
				resources.emplace_back(path, ResourcePin<T>(record->object.get(), record));
		return resources;
	}

	template<typename T>
	std::string AResourceManager<T>::GetRealPath(const std::string& p_path)
	{
		if (p_path.empty())
			return {};

		if (std::filesystem::path(p_path).is_absolute())
			return p_path;

		const auto genericPath = std::filesystem::path(p_path).generic_string();
        const auto pluginLogicalPath = genericPath.rfind("Assets/Plugins/", 0) == 0
            ? genericPath : "Assets/" + genericPath;
        if (pluginLogicalPath.rfind("Assets/Plugins/", 0) == 0 &&
            ServiceLocator::Contains<PluginContentRoots>())
        {
            for (const auto& root : ServiceLocator::Get<PluginContentRoots>().roots)
            {
                const auto prefix = "Assets/Plugins/" + root.logicalPath.parent_path().filename().generic_string() + "/" + root.logicalPath.filename().generic_string() + "/";
                if (pluginLogicalPath.rfind(prefix, 0) != 0) continue;
                try
                {
                    const auto relative = NormalizePluginAssetPath(pluginLogicalPath.substr(prefix.size()));
                    const auto physical = std::filesystem::weakly_canonical(root.physicalPath / std::filesystem::u8path(relative));
                    const auto local = physical.lexically_relative(std::filesystem::weakly_canonical(root.physicalPath));
                    if (!local.empty() && *local.begin() != "..") return physical.string();
                }
                catch (...) { return {}; }
            }
            return {};
        }
		if (genericPath == "Library" || genericPath.rfind("Library/", 0) == 0)
		{
			auto projectAssetsPath = __PROJECT_ASSETS_PATH;
			while (!projectAssetsPath.empty() &&
				(projectAssetsPath.back() == '/' || projectAssetsPath.back() == '\\'))
			{
				projectAssetsPath.pop_back();
			}
			const auto projectRoot = std::filesystem::path(projectAssetsPath).parent_path();
			if (!projectRoot.empty())
				return (projectRoot / std::filesystem::path(genericPath)).string();
		}

		std::string result;

		if (p_path[0] == ':') // The path is an engine path
		{
			result = __ENGINE_ASSETS_PATH + std::string(p_path.data() + 1, p_path.data() + p_path.size());
		}
		else // The path is a project path
		{
			result = __PROJECT_ASSETS_PATH + p_path;
		}

		return result;
	}

	template<typename T>
	const std::string& AResourceManager<T>::GetProjectAssetsPath()
	{
		return __PROJECT_ASSETS_PATH;
	}

	template<typename T>
	const std::string& AResourceManager<T>::GetEngineAssetsPath()
	{
		return __ENGINE_ASSETS_PATH;
	}
}
