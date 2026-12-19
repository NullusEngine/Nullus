#include "Core/ResourceManagement/MaterialManager.h"
#include "ArtifactRequestPaths.h"

#include <Debug/Logger.h>
#include <Jobs/BackgroundJobQueue.h>
#include <Jobs/JobSystem.h>
#include <Profiling/AllocationTracker.h>

#include "Core/ResourceManagement/TextureManager.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <Rendering/Resources/Texture.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Assets/ArtifactManifest.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/SerializedFile.h"

namespace
{
thread_local NLS::Core::ResourceLoadProgressCallback g_resourceLoadProgressCallback;

struct MaterialArtifactReadResult
{
    std::shared_ptr<NLS::Render::MaterialAsset> asset;
    std::optional<NLS::Render::ResolvedMaterialAsset> resolved;
    size_t payloadBytes = 0u;
};

struct AsyncMaterialArtifactRequest
{
    const NLS::Core::MaterialManager* owner = nullptr;
    std::string path;
	std::string realPath;
	std::optional<std::filesystem::file_time_type> writeTime;
			std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
			size_t cancelableInterestCount = 0u;
			size_t sharedInterestCount = 0u;
			bool previewPriority = false;
			bool retryCancelledCompletion = false;
			NLS::Base::JobHandle jobHandle;
		std::future<MaterialArtifactReadResult> future;
	};

struct FailedMaterialArtifactLoad
{
	const NLS::Core::MaterialManager* owner = nullptr;
	std::string realPath;
	std::optional<std::filesystem::file_time_type> writeTime;
};

struct AsyncMaterialArtifactStateKey
{
	const NLS::Core::MaterialManager* owner = nullptr;
	std::string path;
	std::string realPath;

	[[nodiscard]] bool operator==(const AsyncMaterialArtifactStateKey& other) const
	{
		return owner == other.owner && path == other.path;
	}
};

struct AsyncMaterialArtifactStateKeyHash
{
	[[nodiscard]] size_t operator()(const AsyncMaterialArtifactStateKey& key) const
	{
		return std::hash<const NLS::Core::MaterialManager*>{}(key.owner) ^
			(std::hash<std::string>{}(key.path) << 1u);
	}
};

std::mutex g_asyncMaterialMutex;
std::unordered_map<AsyncMaterialArtifactStateKey, AsyncMaterialArtifactRequest, AsyncMaterialArtifactStateKeyHash> g_asyncMaterialRequests;
std::unordered_map<AsyncMaterialArtifactStateKey, FailedMaterialArtifactLoad, AsyncMaterialArtifactStateKeyHash> g_failedAsyncMaterialArtifacts;
std::unordered_set<AsyncMaterialArtifactStateKey, AsyncMaterialArtifactStateKeyHash> g_cancelledAsyncMaterialArtifacts;
std::atomic_size_t g_activeMaterialArtifactWorkers {0u};
	constexpr size_t kMaxPendingAsyncMaterialArtifactRequests = 32u;
	// Keep a small bounded reserve for visible thumbnail preview dependencies.
	constexpr size_t kMaxPreviewReservedAsyncMaterialArtifactRequests = 4u;
	constexpr size_t kMaxQueuedAsyncMaterialArtifactRequests = 256u;
	constexpr size_t kMaxTotalAsyncMaterialArtifactRequests = 512u;

bool IsMaterialArtifactPath(const std::string& path)
{
	return NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
		path,
		NLS::Core::ArtifactType::Material,
		1u,
		0u).has_value();
}

std::optional<std::filesystem::file_time_type> TryGetLastWriteTime(const std::string& path)
{
	std::error_code error;
	auto writeTime = std::filesystem::last_write_time(path, error);
	if (error)
		return std::nullopt;
	return writeTime;
}

std::string NormalizeResolvedArtifactPath(std::string path)
{
	if (path.empty())
		return {};

	std::replace(path.begin(), path.end(), '\\', '/');
	return std::filesystem::path(path).lexically_normal().generic_string();
}

using TrackedMaterialArtifactPaths = NLS::Render::ArtifactRequestPaths<NLS::Core::MaterialManager, NormalizeResolvedArtifactPath>;

bool ArtifactPathMatchesResolvedPath(
	const std::string& candidateRealPath,
	const std::string& targetRealPath)
{
    if (candidateRealPath == targetRealPath)
        return true;
    if (NLS::Render::HaveDistinctArtifactFilenames(candidateRealPath, targetRealPath))
        return false;
    return NormalizeResolvedArtifactPath(candidateRealPath) == NormalizeResolvedArtifactPath(targetRealPath);
}
}

namespace NLS::Core
{
using Material = Render::Material;
using MaterialLoader = Render::MaterialLoader;

ResourceLoadProgressScope::ResourceLoadProgressScope(ResourceLoadProgressCallback callback)
    : m_previousCallback(std::move(g_resourceLoadProgressCallback))
{
    g_resourceLoadProgressCallback = std::move(callback);
}

ResourceLoadProgressScope::~ResourceLoadProgressScope()
{
    g_resourceLoadProgressCallback = std::move(m_previousCallback);
}

void ResourceLoadProgressScope::Report(const ResourceLoadProgress& progress)
{
    if (g_resourceLoadProgressCallback)
        g_resourceLoadProgressCallback(progress);
}

std::string MaterialManager::ResolveResourcePath(const std::string& path)
{
	return GetRealPath(path);
}

namespace
{
Material* FindCachedMaterialByEquivalentArtifactPath(
	MaterialManager& manager,
	const std::string& realPath)
{
	return manager.FindRegisteredMaterialByEquivalentArtifactPath(realPath);
}

auto FindAsyncMaterialRequestByEquivalentArtifactPath(
    std::unordered_map<AsyncMaterialArtifactStateKey, AsyncMaterialArtifactRequest, AsyncMaterialArtifactStateKeyHash>& requests,
    const MaterialManager& manager,
    const std::string& path,
    const std::string& realPath)
{
    // Preview polling usually reuses the exact request path that was queued.
    // Keep that hot path O(1); the equivalent-path scan remains for callers
    // that arrive through a source or absolute alias.
    if (auto exact = requests.find({ &manager, path }); exact != requests.end())
        return exact;
    return std::find_if(
        requests.begin(),
        requests.end(),
        [&manager, &path, &realPath](const auto& entry)
        {
            return entry.second.owner == &manager &&
                (entry.first.path == path ||
                 ArtifactPathMatchesResolvedPath(entry.second.realPath, realPath));
        });
}

auto FindFailedMaterialLoadByEquivalentArtifactPath(
	std::unordered_map<AsyncMaterialArtifactStateKey, FailedMaterialArtifactLoad, AsyncMaterialArtifactStateKeyHash>& failures,
	const MaterialManager& manager,
	const std::string& path,
	const std::string& realPath)
{
	if (auto exact = failures.find({ &manager, path }); exact != failures.end())
		return exact;
	return std::find_if(
		failures.begin(),
		failures.end(),
		[&manager, &path, &realPath](const auto& entry)
		{
			return entry.second.owner == &manager &&
				(entry.first.path == path ||
				 ArtifactPathMatchesResolvedPath(entry.second.realPath, realPath));
	});
}

bool HasResolvedTextureDependencies(const NLS::Render::Material& material)
{
	const auto& texturePaths = material.GetTextureResourcePaths();
	if (texturePaths.empty())
		return true;

	const auto& uniforms = material.GetUniformsData();
	for (const auto& [name, path] : texturePaths)
	{
		if (path.empty())
			continue;

		const auto uniform = uniforms.find(name);
		if (uniform == uniforms.end())
			return false;

		const auto* texture = std::any_cast<NLS::Render::Texture2D*>(&uniform->second);
		if (texture == nullptr || *texture == nullptr)
			return false;
	}
	return true;
}

void EraseCancelledMaterialArtifactByEquivalentPath(
	std::unordered_set<AsyncMaterialArtifactStateKey, AsyncMaterialArtifactStateKeyHash>& cancelledArtifacts,
	const MaterialManager& manager,
	const std::string& path,
	const std::string& realPath)
{
	for (auto it = cancelledArtifacts.begin(); it != cancelledArtifacts.end();)
	{
		if (it->owner == &manager &&
			(it->path == path ||
			 ArtifactPathMatchesResolvedPath(it->realPath, realPath)))
		{
			it = cancelledArtifacts.erase(it);
		}
		else
			++it;
	}
}

class MaterialArtifactWorkerScope
{
public:
	MaterialArtifactWorkerScope() { g_activeMaterialArtifactWorkers.fetch_add(1u, std::memory_order_acq_rel); }
	~MaterialArtifactWorkerScope() { g_activeMaterialArtifactWorkers.fetch_sub(1u, std::memory_order_acq_rel); }
};

struct MaterialArtifactJobPayload
{
	std::string realPath;
	std::shared_ptr<std::atomic_bool> cancellationFlag;
	std::promise<MaterialArtifactReadResult> promise;
};

struct MaterialArtifactLoadSubmission
{
	NLS::Base::JobHandle handle;
	std::future<MaterialArtifactReadResult> future;
};

void RunMaterialArtifactJob(void* userData)
{
    std::unique_ptr<MaterialArtifactJobPayload> payload(static_cast<MaterialArtifactJobPayload*>(userData));
    MaterialArtifactWorkerScope workerScope;
    try
    {
        if (payload->cancellationFlag && payload->cancellationFlag->load(std::memory_order_acquire))
        {
            payload->promise.set_value({});
            return;
        }
        MaterialArtifactReadResult materialPayload;
        std::string readError;
        materialPayload.asset = NLS::Render::MaterialLoader::ReadArtifact(
            payload->realPath, {}, &readError, &materialPayload.payloadBytes);
        if (!materialPayload.asset)
        {
            NLS_LOG_ERROR(
                "Async material artifact read failed: " + payload->realPath + " error=" + (readError.empty() ? std::string("unknown") : readError));
        }
        if (payload->cancellationFlag && payload->cancellationFlag->load(std::memory_order_acquire))
        {
            payload->promise.set_value({});
            return;
        }
        // A standalone definition has no parent lookup or shader/device access.
        if (materialPayload.asset && materialPayload.asset->parent.Empty())
        {
            materialPayload.resolved = NLS::Render::MaterialAssetResolver::Resolve(*materialPayload.asset, {}, readError);
            if (!materialPayload.resolved)
            {
                NLS_LOG_ERROR("Failed to resolve material: " + readError);
                materialPayload.asset.reset();
            }
        }
        payload->promise.set_value(std::move(materialPayload));
    }
    catch (...)
    {
        try
        {
            payload->promise.set_exception(std::current_exception());
        }
        catch (...)
        {
        }
    }
}

void CancelMaterialArtifactJob(void* userData)
{
	std::unique_ptr<MaterialArtifactJobPayload> payload(static_cast<MaterialArtifactJobPayload*>(userData));
	if (payload->cancellationFlag)
		payload->cancellationFlag->store(true, std::memory_order_release);
	try
	{
		payload->promise.set_value({});
	}
	catch (...)
	{
	}
}

MaterialArtifactLoadSubmission StartMaterialArtifactLoad(const AsyncMaterialArtifactRequest& request)
{
	auto payload = std::make_unique<MaterialArtifactJobPayload>();
	payload->realPath = request.realPath;
	payload->cancellationFlag = request.cancelled;
	auto future = payload->promise.get_future();

	NLS::Base::BackgroundJobDesc desc;
	desc.function = RunMaterialArtifactJob;
	desc.userData = payload.get();
	desc.cancelFunction = CancelMaterialArtifactJob;
	desc.cancelUserData = payload.get();
	desc.priority = request.previewPriority
		? NLS::Base::JobPriority::High
		: NLS::Base::JobPriority::Normal;
	desc.debugName = "MaterialManager::AsyncArtifactLoad";

	const auto handle = NLS::Base::ScheduleBackgroundJob(desc);
	if (handle.id == 0u)
		return {};

	(void)payload.release();
	return {handle, std::move(future)};
}

size_t CountActiveMaterialRequests()
{
	return static_cast<size_t>(std::count_if(
		g_asyncMaterialRequests.begin(),
		g_asyncMaterialRequests.end(),
			[](const auto& entry)
			{
				if (!entry.second.future.valid())
					return false;
				if (entry.second.jobHandle.id != 0u &&
					NLS::Base::IsCompleted(entry.second.jobHandle))
				{
					return false;
				}
				return entry.second.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
		}));
}

// Requests hold a slot from the moment they start until a pump retires them, not just
// while their work is unfinished. Counting only the unfinished ones let a burst start
// every request in turn -- each finished quickly and freed its slot immediately -- so a
// large prefab drag produced one live future per material and the "bounded" cap never
// applied. Counting all live futures is what the cap was always meant to bound.
size_t CountLiveMaterialRequests()
{
	return static_cast<size_t>(std::count_if(
		g_asyncMaterialRequests.begin(),
		g_asyncMaterialRequests.end(),
		[](const auto& entry) { return entry.second.future.valid(); }));
}

bool HasMaterialArtifactStartCapacity(const bool previewPriority)
{
	const auto liveCount = CountLiveMaterialRequests();
	const auto limit = kMaxPendingAsyncMaterialArtifactRequests +
		(previewPriority ? kMaxPreviewReservedAsyncMaterialArtifactRequests : 0u);
	return liveCount < limit;
}

size_t CountQueuedMaterialRequestsForOwner(const MaterialManager& manager)
{
	return static_cast<size_t>(std::count_if(
		g_asyncMaterialRequests.begin(),
		g_asyncMaterialRequests.end(),
		[&manager](const auto& entry)
		{
			return entry.second.owner == &manager;
		}));
}

void PromoteQueuedMaterialArtifactLoads(
	MaterialManager& manager,
	const TrackedMaterialArtifactPaths* paths)
{
	for (;;)
	{
		const auto telemetryBegin = std::chrono::steady_clock::now();
		const auto activeCount = CountActiveMaterialRequests();
		const bool regularCapacity = activeCount < kMaxPendingAsyncMaterialArtifactRequests;
		if (activeCount >= kMaxPendingAsyncMaterialArtifactRequests +
			kMaxPreviewReservedAsyncMaterialArtifactRequests)
			return;

		auto found = std::find_if(
			g_asyncMaterialRequests.begin(),
			g_asyncMaterialRequests.end(),
			[&manager, paths](auto& entry)
			{
				if (entry.second.owner != &manager || entry.second.future.valid())
					return false;
                return entry.second.previewPriority && (paths == nullptr || paths->Contains(entry.second.path, entry.second.realPath));
			});
		if (found == g_asyncMaterialRequests.end())
		{
			if (!regularCapacity)
				return;
			found = std::find_if(
				g_asyncMaterialRequests.begin(),
				g_asyncMaterialRequests.end(),
				[&manager, paths](auto& entry)
				{
					if (entry.second.owner != &manager || entry.second.future.valid())
						return false;
                    return paths == nullptr || paths->Contains(entry.second.path, entry.second.realPath);
				});
		}
		NLS::Core::RecordArtifactLoadTelemetry({
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialPromote,
			std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - telemetryBegin),
			g_asyncMaterialRequests.size(),
			paths == nullptr ? std::string {} : std::string { "tracked-material-paths" }
		});
		if (found == g_asyncMaterialRequests.end())
			return;

			try
			{
					auto load = StartMaterialArtifactLoad(found->second);
					if (!load.future.valid())
					{
						if (NLS::Base::IsJobSystemInitialized())
						{
							g_failedAsyncMaterialArtifacts[found->first] =
								{ found->second.owner, found->second.realPath, found->second.writeTime };
							g_asyncMaterialRequests.erase(found);
							continue;
						}
						return;
					}
					found->second.jobHandle = load.handle;
					found->second.future = std::move(load.future);
			}
		catch (...)
		{
			g_failedAsyncMaterialArtifacts[found->first] =
				{ found->second.owner, found->second.realPath, found->second.writeTime };
			g_asyncMaterialRequests.erase(found);
		}
	}
}

void PumpAsyncMaterialArtifactLoads(
	MaterialManager& manager,
	const size_t maxCompletions,
	const TrackedMaterialArtifactPaths* paths,
	const std::function<bool()>& shouldStop = {},
	const bool allowReadyCompletionAfterStop = false)
{
	size_t completedCount = 0u;

	// Match the texture pump's request-map behavior: promotion is a full scan
	// and should happen once per pump slice, not once per completed request.
	{
		std::lock_guard lock(g_asyncMaterialMutex);
		PromoteQueuedMaterialArtifactLoads(manager, paths);
	}

	while (completedCount < maxCompletions)
	{
		AsyncMaterialArtifactRequest request;
		{
			std::lock_guard lock(g_asyncMaterialMutex);
			const auto readyScanTelemetryBegin = std::chrono::steady_clock::now();
			auto found = std::find_if(
				g_asyncMaterialRequests.begin(),
				g_asyncMaterialRequests.end(),
				[&manager, paths](auto& entry)
				{
					if (entry.second.owner != &manager)
						return false;
                    if (paths != nullptr && !paths->Contains(entry.second.path, entry.second.realPath))
                        return false;
                    return entry.second.future.valid() && entry.second.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
				});
			NLS::Core::RecordArtifactLoadTelemetry({
				NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialReadyScan,
				std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - readyScanTelemetryBegin),
				g_asyncMaterialRequests.size(),
				paths == nullptr ? std::string {} : std::string { "tracked-material-paths" }
			});
			if (found == g_asyncMaterialRequests.end())
			{
				return;
			}

            // Runtime materialization can parse and register a large material
            // graph on this thread. Preview priority controls admission, but it
            // must not override the caller's frame budget once the future is
            // ready.
            if (shouldStop && shouldStop() && !allowReadyCompletionAfterStop)
                return;

			request = std::move(found->second);
			g_asyncMaterialRequests.erase(found);
		}

		MaterialArtifactReadResult decoded;
		try
		{
			const auto futureGetTelemetryBegin = std::chrono::steady_clock::now();
			decoded = request.future.get();
			NLS::Core::RecordArtifactLoadTelemetry({
				NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialFutureGet,
				std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - futureGetTelemetryBegin),
				decoded.payloadBytes,
				request.path
			});
		}
		catch (const std::exception& exception)
		{
			NLS_LOG_ERROR(
				std::string("Async material artifact load failed: ") +
				request.realPath +
				" error=" +
				exception.what());
			std::lock_guard lock(g_asyncMaterialMutex);
			g_failedAsyncMaterialArtifacts[{ request.owner, request.path }] =
				{ request.owner, request.realPath, request.writeTime };
			++completedCount;
			continue;
		}
		catch (...)
		{
			NLS_LOG_ERROR("Async material artifact load failed: " + request.realPath + " error=unknown");
			std::lock_guard lock(g_asyncMaterialMutex);
			g_failedAsyncMaterialArtifacts[{ request.owner, request.path }] =
				{ request.owner, request.realPath, request.writeTime };
			++completedCount;
			continue;
		}
		{
			std::lock_guard lock(g_asyncMaterialMutex);
			auto cancelled = std::find_if(
				g_cancelledAsyncMaterialArtifacts.begin(),
				g_cancelledAsyncMaterialArtifacts.end(),
					[&request](const auto& entry)
					{
						return entry.owner == request.owner &&
							(entry.path == request.path ||
							 ArtifactPathMatchesResolvedPath(entry.realPath, request.realPath));
					});
			if (cancelled != g_cancelledAsyncMaterialArtifacts.end())
			{
				g_cancelledAsyncMaterialArtifacts.erase(cancelled);
				++completedCount;
				continue;
			}
		}
		if (decoded.asset)
		{
			if (FindCachedMaterialByEquivalentArtifactPath(manager, request.realPath) != nullptr)
			{
				std::lock_guard lock(g_asyncMaterialMutex);
				g_failedAsyncMaterialArtifacts.erase({ request.owner, request.path });
				++completedCount;
				continue;
			}

			Material* material = nullptr;
			try
			{
				const auto runtimeCreateTelemetryBegin = std::chrono::steady_clock::now();
                const MaterialLoader::LoadOptions options{false, true};
                material = decoded.resolved ? MaterialLoader::CreateFromAsset(request.realPath, *decoded.asset, *decoded.resolved, options) : MaterialLoader::CreateFromDefinition(request.realPath, *decoded.asset, options);
                NLS::Core::RecordArtifactLoadTelemetry({NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialRuntimeCreate,
                                                        std::chrono::duration_cast<std::chrono::microseconds>(
                                                            std::chrono::steady_clock::now() - runtimeCreateTelemetryBegin),
                                                        decoded.payloadBytes,
                                                        request.path});
                if (material && material->IsValid())
                {
                    material->path = request.path;
                    const auto registerTelemetryBegin = std::chrono::steady_clock::now();
					manager.RegisterResource(request.path, material);
					NLS::Core::RecordArtifactLoadTelemetry({
						NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialRegister,
						std::chrono::duration_cast<std::chrono::microseconds>(
							std::chrono::steady_clock::now() - registerTelemetryBegin),
						1u,
						request.path
					});
					material = nullptr;
					std::lock_guard lock(g_asyncMaterialMutex);
					g_failedAsyncMaterialArtifacts.erase({ request.owner, request.path });
                }
                else
                {
					NLS_LOG_ERROR(
						"Async material runtime creation produced an invalid material: " +
						request.realPath);
					if (material)
					{
						NLS::Render::MaterialLoader::Destroy(material);
						material = nullptr;
					}
					std::lock_guard lock(g_asyncMaterialMutex);
					if (request.retryCancelledCompletion &&
						request.cancelableInterestCount + request.sharedInterestCount > 0u)
					{
						request.cancelled = std::make_shared<std::atomic_bool>(false);
						request.jobHandle = {};
						request.future = {};
						request.retryCancelledCompletion = false;
						g_failedAsyncMaterialArtifacts.erase({ request.owner, request.path });
						g_asyncMaterialRequests.emplace(
							AsyncMaterialArtifactStateKey{ request.owner, request.path },
							std::move(request));
					}
					else
					{
						g_failedAsyncMaterialArtifacts[{ request.owner, request.path }] =
							{ request.owner, request.realPath, request.writeTime };
					}
				}
			}
			catch (const std::exception& exception)
			{
				if (material)
					NLS::Render::MaterialLoader::Destroy(material);
				NLS_LOG_ERROR(
					std::string("Async material runtime creation failed: ") +
					request.realPath +
					" error=" +
					exception.what());
				std::lock_guard lock(g_asyncMaterialMutex);
				g_failedAsyncMaterialArtifacts[{ request.owner, request.path }] =
					{ request.owner, request.realPath, request.writeTime };
			}
			catch (...)
			{
				if (material)
					NLS::Render::MaterialLoader::Destroy(material);
				NLS_LOG_ERROR("Async material runtime creation failed: " + request.realPath + " error=unknown");
				std::lock_guard lock(g_asyncMaterialMutex);
				g_failedAsyncMaterialArtifacts[{ request.owner, request.path }] =
					{ request.owner, request.realPath, request.writeTime };
			}
		}
			else
			{
				std::lock_guard lock(g_asyncMaterialMutex);
				if (request.retryCancelledCompletion &&
					request.cancelableInterestCount + request.sharedInterestCount > 0u)
				{
					request.cancelled = std::make_shared<std::atomic_bool>(false);
					request.jobHandle = {};
					request.future = {};
					request.retryCancelledCompletion = false;
					g_failedAsyncMaterialArtifacts.erase({ request.owner, request.path });
					g_asyncMaterialRequests.emplace(
						AsyncMaterialArtifactStateKey{ request.owner, request.path },
						std::move(request));
				}
				else
				{
					g_failedAsyncMaterialArtifacts[{ request.owner, request.path }] =
						{ request.owner, request.realPath, request.writeTime };
				}
			}

			++completedCount;
		}
	}

void ClearAsyncMaterialArtifactStateForOwner(const MaterialManager& manager)
{
	std::vector<AsyncMaterialArtifactRequest> removedRequests;
	{
		std::lock_guard lock(g_asyncMaterialMutex);
		for (auto it = g_asyncMaterialRequests.begin(); it != g_asyncMaterialRequests.end();)
		{
			if (it->second.owner == &manager)
			{
				if (it->second.cancelled)
					it->second.cancelled->store(true, std::memory_order_release);
				removedRequests.push_back(std::move(it->second));
				it = g_asyncMaterialRequests.erase(it);
			}
			else
				++it;
		}
		for (auto it = g_failedAsyncMaterialArtifacts.begin(); it != g_failedAsyncMaterialArtifacts.end();)
		{
			if (it->second.owner == &manager)
				it = g_failedAsyncMaterialArtifacts.erase(it);
			else
				++it;
		}
		for (auto it = g_cancelledAsyncMaterialArtifacts.begin(); it != g_cancelledAsyncMaterialArtifacts.end();)
		{
			if (it->owner == &manager)
				it = g_cancelledAsyncMaterialArtifacts.erase(it);
			else
				++it;
		}
	}
	for (auto& request : removedRequests)
	{
		if (request.jobHandle.id != 0u)
			NLS::Base::Complete(request.jobHandle);
	}
}
}

Material* MaterialManager::CreateResource(const std::string& path)
{
	return CreateResource(path, {});
}

Material* MaterialManager::CreateResource(
	const std::string& path,
	const NLS::Render::MaterialLoader::LoadOptions& options)
{
	const auto portablePath = std::filesystem::path(path).generic_string();
	const auto portableArtifactPath = NLS::Core::TryMakePortableContentArtifactPath(portablePath);
	if (!portableArtifactPath.empty() &&
		!NLS::Core::IsRuntimeArtifactPathAuthorized(portableArtifactPath))
	{
		return nullptr;
	}

	std::string realPath = ResolveResourcePath(path);

	Material* material = NLS::Render::MaterialLoader::Create(realPath, options);
	if (material)
		material->path = path;

	return material;
}

MaterialManager::~MaterialManager()
{
	ClearAsyncMaterialArtifactStateForOwner(*this);
	// Release every version while the derived destroy hook is still valid.
	UnloadResources();
	CloseOwnerLifetime();
}

Material* MaterialManager::PrewarmArtifact(const std::string& path)
{
    if (auto published = LoadPublishedArtifact(path))
        return *published;
	if (auto* cached = GetResource(path, false))
		return cached;
	const auto realPath = ResolveResourcePath(path);
	if (auto* cached = FindCachedMaterialByEquivalentArtifactPath(*this, realPath))
		return cached;

	auto* prewarmed = CreateResource(path, {false, false});
	if (prewarmed && prewarmed->IsValid())
		return RegisterResource(path, prewarmed);

	if (prewarmed)
		DestroyResource(prewarmed);
	return nullptr;
}

Material* MaterialManager::FindRegisteredMaterialByEquivalentArtifactPath(const std::string& path)
{
	if (auto* cached = GetResource(path, false))
		return cached;

	return FindRegisteredMaterialByResolvedArtifactPath(ResolveResourcePath(path));
}

Material* MaterialManager::FindRegisteredMaterialByResolvedArtifactPath(const std::string& realPath) const
{
	const auto normalizedPath = NormalizeResolvedArtifactPath(realPath);
	if (normalizedPath.empty())
		return nullptr;

	std::lock_guard lock(m_materialPathIndexMutex);
	const auto found = m_materialPathIndex.find(normalizedPath);
	return found != m_materialPathIndex.end() ? found->second : nullptr;
}

std::optional<Material*> MaterialManager::TryFindRegisteredMaterialByResolvedArtifactPath(
	const std::string& realPath) const
{
	const auto normalizedPath = NormalizeResolvedArtifactPath(realPath);
	if (normalizedPath.empty())
		return std::optional<Material*> { nullptr };

	std::unique_lock lock(m_materialPathIndexMutex, std::try_to_lock);
	if (!lock.owns_lock())
		return std::nullopt;

	const auto found = m_materialPathIndex.find(normalizedPath);
	return found != m_materialPathIndex.end() ? found->second : nullptr;
}

void MaterialManager::IndexMaterialPath(const std::string& path, Material* resource)
{
	if (resource == nullptr)
		return;

	const auto normalizedPath = NormalizeResolvedArtifactPath(ResolveResourcePath(path));
	if (!normalizedPath.empty())
		m_materialPathIndex[normalizedPath] = resource;
}

void MaterialManager::RemoveMaterialPathIndexEntries(const std::string& path, Material* resource)
{
	const auto normalizedPath = NormalizeResolvedArtifactPath(ResolveResourcePath(path));
	if (!normalizedPath.empty())
	{
		const auto found = m_materialPathIndex.find(normalizedPath);
		if (found != m_materialPathIndex.end() && found->second == resource)
			m_materialPathIndex.erase(found);
	}

	if (resource != nullptr)
	{
		const auto normalizedResourcePath = NormalizeResolvedArtifactPath(ResolveResourcePath(resource->path));
		if (!normalizedResourcePath.empty())
		{
			const auto found = m_materialPathIndex.find(normalizedResourcePath);
			if (found != m_materialPathIndex.end() && found->second == resource)
				m_materialPathIndex.erase(found);
		}
	}
}

void MaterialManager::RebuildMaterialPathIndex()
{
	const auto resources = GetResources();
	std::lock_guard lock(m_materialPathIndexMutex);
	m_materialPathIndex.clear();
	for (const auto& [resourcePath, material] : resources)
	{
		IndexMaterialPath(resourcePath, material);
		if (material != nullptr)
			IndexMaterialPath(material->path, material);
	}
}

namespace
{
void RegisterTrackedMaterialObject(const std::string& path, Render::Material* resource)
{
	if (resource == nullptr)
		return;
	std::vector<void*> references;
	if (const auto* shader = resource->GetShader())
		references.push_back(const_cast<void*>(static_cast<const void*>(shader)));
	if (NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
	{
		auto& textureManager = NLS::Core::ServiceLocator::Get<NLS::Core::TextureManager>();
		for (const auto& [name, texturePath] : resource->GetTextureResourcePaths())
		{
			(void)name;
			if (texturePath.empty())
				continue;
			const auto texture = textureManager.TryGetArtifactResource(texturePath);
			if (!texture.has_value() || *texture == nullptr)
				continue;
			auto* texturePointer = static_cast<void*>(*texture);
			if (std::find(references.begin(), references.end(), texturePointer) == references.end())
				references.push_back(texturePointer);
		}
	}
	NLS::Base::AllocationTracker::RegisterTrackedObject(
		resource,
		"Material",
		path,
		sizeof(Render::Material),
		NLS::Base::AllocationCategory::Rendering,
		std::span<void*>(references.data(), references.size()));
}
}

void MaterialManager::OnResourceRegistered(const std::string& path, Material* resource)
{
	{
		std::lock_guard lock(m_materialPathIndexMutex);
		IndexMaterialPath(path, resource);
		if (resource != nullptr)
			IndexMaterialPath(resource->path, resource);
	}
	RegisterTrackedMaterialObject(path, resource);
}

void MaterialManager::OnResourceUnregistered(const std::string& path, Material* resource)
{
	{
		std::lock_guard lock(m_materialPathIndexMutex);
		RemoveMaterialPathIndexEntries(path, resource);
	}
	if (resource != nullptr)
		NLS::Base::AllocationTracker::UnregisterTrackedObject(resource);
}

void MaterialManager::OnResourceMoved(const std::string& previousPath, const std::string& newPath, Material* resource)
{
	{
		std::lock_guard lock(m_materialPathIndexMutex);
		RemoveMaterialPathIndexEntries(previousPath, resource);
		if (resource != nullptr)
			resource->path = newPath;
		IndexMaterialPath(newPath, resource);
		if (resource != nullptr)
			IndexMaterialPath(resource->path, resource);
	}
	RegisterTrackedMaterialObject(newPath, resource);
}

void MaterialManager::OnAllResourcesUnregistered()
{
	std::lock_guard lock(m_materialPathIndexMutex);
	m_materialPathIndex.clear();
}

Material* MaterialManager::PrewarmArtifactWithDependencies(const std::string& path)
{
    if (auto published = LoadPublishedArtifact(path))
        return *published;
	if (auto* cached = GetResource(path, false))
	{
		if (!HasResolvedTextureDependencies(*cached))
			NLS::Render::MaterialLoader::Reload(*cached, ResolveResourcePath(path), {true, true});
		return HasResolvedTextureDependencies(*cached) ? cached : nullptr;
	}
	const auto realPath = ResolveResourcePath(path);
	if (auto* cached = FindCachedMaterialByEquivalentArtifactPath(*this, realPath))
	{
		if (!HasResolvedTextureDependencies(*cached))
			NLS::Render::MaterialLoader::Reload(*cached, realPath, {true, true});
		return HasResolvedTextureDependencies(*cached) ? cached : nullptr;
	}

	auto* prewarmed = CreateResource(path, {true, true});
	if (prewarmed && prewarmed->IsValid())
		return RegisterResource(path, prewarmed);

	if (prewarmed)
		DestroyResource(prewarmed);
	return nullptr;
}

Material* MaterialManager::LoadArtifactWithoutTextures(
    const std::string& path, const std::string& targetPlatform)
{
    if (auto published = LoadPublishedArtifact(path))
        return *published;
	if (auto* cached = GetResource(path, false))
		return cached;
	const auto realPath = ResolveResourcePath(path);
	if (auto* cached = FindCachedMaterialByEquivalentArtifactPath(*this, realPath))
		return cached;

    NLS::Render::MaterialLoader::LoadOptions options;
    options.loadMissingTextures = false;
    options.targetPlatform = targetPlatform;
	auto* loaded = CreateResource(path, options);
	if (loaded && loaded->IsValid())
		return RegisterResource(path, loaded);

	if (loaded)
		DestroyResource(loaded);
	return nullptr;
}

Material* MaterialManager::RequestAsyncArtifact(
	const std::string& path,
	const bool cancelableInterest)
{
	return RequestAsyncArtifactInternal(path, cancelableInterest, false);
}

Material* MaterialManager::RequestAsyncArtifactForPreview(
    const std::string& path,
    const bool cancelableInterest)
{
	return RequestAsyncArtifactInternal(path, cancelableInterest, true);
}

std::optional<MaterialManager::AsyncPreviewRequestResult>
MaterialManager::TryRequestAsyncArtifactForPreview(
    const std::string& path,
    const bool cancelableInterest,
    const bool waitForResourceTable)
{
    return TryRequestAsyncArtifactInternal(path, cancelableInterest, waitForResourceTable, true);
}

std::optional<MaterialManager::AsyncPreviewRequestResult>
MaterialManager::TryRequestAsyncArtifact(
    const std::string& path,
    const bool cancelableInterest,
    const bool waitForResourceTable)
{
    return TryRequestAsyncArtifactInternal(path, cancelableInterest, waitForResourceTable, false);
}

std::optional<MaterialManager::AsyncPreviewRequestResult>
MaterialManager::TryRequestAsyncArtifactInternal(
    const std::string& path,
    const bool cancelableInterest,
    const bool waitForResourceTable,
    const bool previewPriority)
{
    AsyncPreviewRequestResult result;
    if (path.empty())
        return result;

    Material* cached = nullptr;
    if (!TryGetResource(path, cached))
    {
        if (!waitForResourceTable)
            return std::nullopt;
        cached = GetResource(path, false);
    }
    if (cached != nullptr)
    {
        result.resource = cached;
        return result;
    }

    const auto realPath = ResolveResourcePath(path);
    const auto registered = TryFindRegisteredMaterialByResolvedArtifactPath(realPath);
    if (!registered.has_value())
        return std::nullopt;
    if (*registered != nullptr)
    {
        result.resource = *registered;
        return result;
    }

    const bool trustedPreviewArtifactPath = previewPriority && TrackedMaterialArtifactPaths::IsPreviewArtifact(path);
    if (!trustedPreviewArtifactPath && !IsMaterialArtifactPath(realPath))
        return result;

    const auto writeTime = TryGetLastWriteTime(realPath);
    AsyncMaterialArtifactRequest request;
    request.owner = this;
    request.path = path;
    request.realPath = realPath;
    request.writeTime = writeTime;
    request.cancelableInterestCount = cancelableInterest ? 1u : 0u;
    request.sharedInterestCount = cancelableInterest ? 0u : 1u;
    request.previewPriority = previewPriority;

    std::unique_lock lock(g_asyncMaterialMutex, std::try_to_lock);
    if (!lock.owns_lock())
        return std::nullopt;

    if (auto existing = FindAsyncMaterialRequestByEquivalentArtifactPath(
            g_asyncMaterialRequests,
            *this,
            path,
            realPath);
        existing != g_asyncMaterialRequests.end())
    {
        if (cancelableInterest)
            ++existing->second.cancelableInterestCount;
        else
            ++existing->second.sharedInterestCount;
        EraseCancelledMaterialArtifactByEquivalentPath(
            g_cancelledAsyncMaterialArtifacts,
            *this,
            path,
            realPath);
        if (existing->second.cancelled)
            existing->second.cancelled->store(false, std::memory_order_release);
        existing->second.previewPriority = true;
        existing->second.retryCancelledCompletion = true;
        result.pending = true;
        return result;
    }

    auto failed = FindFailedMaterialLoadByEquivalentArtifactPath(
        g_failedAsyncMaterialArtifacts,
        *this,
        path,
        realPath);
    if (failed != g_failedAsyncMaterialArtifacts.end())
    {
        if (ArtifactPathMatchesResolvedPath(failed->second.realPath, realPath) &&
            failed->second.writeTime == writeTime)
        {
            result.failed = true;
            return result;
        }
        g_failedAsyncMaterialArtifacts.erase(failed);
    }

    EraseCancelledMaterialArtifactByEquivalentPath(
        g_cancelledAsyncMaterialArtifacts,
        *this,
        path,
        realPath);
    const auto queuedRequestCount = CountQueuedMaterialRequestsForOwner(*this);
    if (queuedRequestCount >= kMaxTotalAsyncMaterialArtifactRequests)
        return result;

    if (HasMaterialArtifactStartCapacity(true))
    {
        try
        {
            auto load = StartMaterialArtifactLoad(request);
            if (load.future.valid())
            {
                request.jobHandle = load.handle;
                request.future = std::move(load.future);
            }
            else if (NLS::Base::IsJobSystemInitialized())
            {
                g_failedAsyncMaterialArtifacts[{ this, path }] = {
                    this,
                    realPath,
                    writeTime
                };
                result.failed = true;
                return result;
            }
        }
        catch (...)
        {
            g_failedAsyncMaterialArtifacts[{ this, path }] = {
                this,
                realPath,
                writeTime
            };
            result.failed = true;
            return result;
        }
    }

    g_asyncMaterialRequests.emplace(
        AsyncMaterialArtifactStateKey { this, path },
        std::move(request));
    result.pending = true;
    return result;
}

MaterialManager::AsyncArtifactLoadProbeResult
MaterialManager::TryProbeAsyncArtifactLoad(const std::string& path) const
{
    const auto realPath = ResolveResourcePath(path);
    std::optional<std::filesystem::file_time_type> failedWriteTime;
    std::string failedRealPath;
    {
        std::unique_lock lock(g_asyncMaterialMutex, std::try_to_lock);
        if (!lock.owns_lock())
            return AsyncArtifactLoadProbeResult::Busy;

        if (FindAsyncMaterialRequestByEquivalentArtifactPath(
                g_asyncMaterialRequests,
                *this,
                path,
                realPath) != g_asyncMaterialRequests.end())
        {
            return AsyncArtifactLoadProbeResult::Pending;
        }

        const auto failed = FindFailedMaterialLoadByEquivalentArtifactPath(
            g_failedAsyncMaterialArtifacts,
            *this,
            path,
            realPath);
        if (failed == g_failedAsyncMaterialArtifacts.end())
            return AsyncArtifactLoadProbeResult::Missing;

        failedRealPath = failed->second.realPath;
        failedWriteTime = failed->second.writeTime;
    }

    return ArtifactPathMatchesResolvedPath(failedRealPath, realPath) &&
            failedWriteTime == TryGetLastWriteTime(realPath)
        ? AsyncArtifactLoadProbeResult::Failed
        : AsyncArtifactLoadProbeResult::Missing;
}

Material* MaterialManager::RequestAsyncArtifactInternal(
	const std::string& path,
	const bool cancelableInterest,
	const bool previewPriority)
{
	if (auto* cached = GetResource(path, false))
		return cached;

	const auto realPath = ResolveResourcePath(path);
	if (auto* cached = FindCachedMaterialByEquivalentArtifactPath(*this, realPath))
		return cached;
	// Thumbnail preparation already resolved and budget-validated content
	// artifacts. Do not read their payload header again on the UI thread; the
	// background material loader remains the final type/validity check.
    const bool trustedPreviewArtifactPath = previewPriority && TrackedMaterialArtifactPaths::IsPreviewArtifact(path);
    if (!trustedPreviewArtifactPath && !IsMaterialArtifactPath(realPath))
		return nullptr;

		const auto writeTime = TryGetLastWriteTime(realPath);
		AsyncMaterialArtifactRequest request;
		request.owner = this;
		request.path = path;
		request.realPath = realPath;
		request.writeTime = writeTime;
		request.cancelableInterestCount = cancelableInterest ? 1u : 0u;
		request.sharedInterestCount = cancelableInterest ? 0u : 1u;
		request.previewPriority = previewPriority;
		{
			std::lock_guard lock(g_asyncMaterialMutex);
			if (auto existing = FindAsyncMaterialRequestByEquivalentArtifactPath(g_asyncMaterialRequests, *this, path, realPath);
				existing != g_asyncMaterialRequests.end())
			{
				if (cancelableInterest)
					++existing->second.cancelableInterestCount;
				else
					++existing->second.sharedInterestCount;
				EraseCancelledMaterialArtifactByEquivalentPath(
					g_cancelledAsyncMaterialArtifacts,
					*this,
					path,
					realPath);
			if (existing->second.cancelled)
				existing->second.cancelled->store(false, std::memory_order_release);
			existing->second.previewPriority = existing->second.previewPriority || previewPriority;
			existing->second.retryCancelledCompletion = true;
				return nullptr;
			}
		auto failed = FindFailedMaterialLoadByEquivalentArtifactPath(g_failedAsyncMaterialArtifacts, *this, path, realPath);
		if (failed != g_failedAsyncMaterialArtifacts.end())
		{
			if (ArtifactPathMatchesResolvedPath(failed->second.realPath, realPath) &&
				failed->second.writeTime == writeTime)
			{
				return nullptr;
			}
			g_failedAsyncMaterialArtifacts.erase(failed);
		}
		EraseCancelledMaterialArtifactByEquivalentPath(g_cancelledAsyncMaterialArtifacts, *this, path, realPath);
		const auto queuedRequestCount = CountQueuedMaterialRequestsForOwner(*this);
		const auto queuedRequestLimit = previewPriority
			? kMaxTotalAsyncMaterialArtifactRequests
			: kMaxQueuedAsyncMaterialArtifactRequests;
		if (queuedRequestCount >= queuedRequestLimit)
			return nullptr;
		if (HasMaterialArtifactStartCapacity(previewPriority))
		{
			try
			{
					auto load = StartMaterialArtifactLoad(request);
					if (load.future.valid())
					{
						request.jobHandle = load.handle;
						request.future = std::move(load.future);
					}
					else if (NLS::Base::IsJobSystemInitialized())
					{
						g_failedAsyncMaterialArtifacts[{ this, path }] = { this, realPath, writeTime };
						return nullptr;
					}
				}
			catch (...)
			{
				g_failedAsyncMaterialArtifacts[{ this, path }] = { this, realPath, writeTime };
				return nullptr;
			}
			}
			g_asyncMaterialRequests.emplace(AsyncMaterialArtifactStateKey{ this, path }, std::move(request));
		}

		return nullptr;
	}

void MaterialManager::CancelAsyncArtifact(const std::string& path, const bool cancelableInterest)
{
    if (path.empty())
        return;

	const auto realPath = ResolveResourcePath(path);
	std::lock_guard lock(g_asyncMaterialMutex);
	if (auto found = FindAsyncMaterialRequestByEquivalentArtifactPath(g_asyncMaterialRequests, *this, path, realPath);
            found != g_asyncMaterialRequests.end())
    {
        if (cancelableInterest && found->second.cancelableInterestCount > 0u)
            --found->second.cancelableInterestCount;
        if (!cancelableInterest && found->second.sharedInterestCount > 0u)
            --found->second.sharedInterestCount;
        if (found->second.cancelableInterestCount == 0u && found->second.sharedInterestCount == 0u)
        {
			if (found->second.cancelled)
				found->second.cancelled->store(true, std::memory_order_release);
			if (!found->second.future.valid())
			{
				g_asyncMaterialRequests.erase(found);
				return;
			}
			g_cancelledAsyncMaterialArtifacts.insert({ found->second.owner, found->second.path, found->second.realPath });
		}
		return;
	}
	if (auto failed = FindFailedMaterialLoadByEquivalentArtifactPath(g_failedAsyncMaterialArtifacts, *this, path, realPath);
		failed != g_failedAsyncMaterialArtifacts.end())
	{
		g_failedAsyncMaterialArtifacts.erase(failed);
	}
}

bool MaterialManager::IsAsyncArtifactLoadPending(const std::string& path) const
{
    {
        std::lock_guard lock(g_asyncMaterialMutex);
        if (g_asyncMaterialRequests.empty())
            return false;
        if (g_asyncMaterialRequests.contains({this, path}))
            return true;
    }
    const auto realPath = ResolveResourcePath(path);
    std::lock_guard lock(g_asyncMaterialMutex);
    return FindAsyncMaterialRequestByEquivalentArtifactPath(
               g_asyncMaterialRequests,
               *this,
               path,
               realPath)
           != g_asyncMaterialRequests.end();
}

bool MaterialManager::IsAsyncArtifactLoadFailed(const std::string& path) const
{
    {
        std::lock_guard lock(g_asyncMaterialMutex);
        if (g_failedAsyncMaterialArtifacts.empty())
            return false;
    }
    const auto realPath = ResolveResourcePath(path);
    const auto writeTime = TryGetLastWriteTime(realPath);
    std::lock_guard lock(g_asyncMaterialMutex);
    auto failed = FindFailedMaterialLoadByEquivalentArtifactPath(g_failedAsyncMaterialArtifacts, *this, path, realPath);
	return failed != g_failedAsyncMaterialArtifacts.end() &&
			ArtifactPathMatchesResolvedPath(failed->second.realPath, realPath) &&
			failed->second.writeTime == writeTime;
}

AsyncArtifactRequestDiagnostics MaterialManager::GetAsyncArtifactRequestDiagnostics()
{
	std::lock_guard lock(g_asyncMaterialMutex);
	AsyncArtifactRequestDiagnostics diagnostics;
	diagnostics.totalRequests = g_asyncMaterialRequests.size();
	diagnostics.activeRequests = CountActiveMaterialRequests();
	diagnostics.failedRequests = g_failedAsyncMaterialArtifacts.size();
	diagnostics.maxActiveRequests =
		kMaxPendingAsyncMaterialArtifactRequests + kMaxPreviewReservedAsyncMaterialArtifactRequests;
	for (const auto& [_, request] : g_asyncMaterialRequests)
	{
		if (request.previewPriority)
		{
			++diagnostics.previewRequests;
			if (!request.future.valid())
				++diagnostics.previewQueuedRequests;
			else if (request.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
				++diagnostics.previewActiveRequests;
		}
		if (!request.future.valid())
		{
			++diagnostics.queuedRequests;
			continue;
		}
		if (request.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
			++diagnostics.readyRequests;
	}
	return diagnostics;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void MaterialManager::ClearAsyncArtifactRequestStateForTesting()
{
	std::vector<AsyncMaterialArtifactRequest> removedRequests;
	{
		std::lock_guard lock(g_asyncMaterialMutex);
		removedRequests.reserve(g_asyncMaterialRequests.size());
		for (auto& [path, request] : g_asyncMaterialRequests)
		{
			if (request.cancelled)
				request.cancelled->store(true, std::memory_order_release);
			removedRequests.push_back(std::move(request));
		}
		g_asyncMaterialRequests.clear();
		g_failedAsyncMaterialArtifacts.clear();
		g_cancelledAsyncMaterialArtifacts.clear();
	}
	for (auto& request : removedRequests)
	{
		if (request.jobHandle.id != 0u)
			NLS::Base::Complete(request.jobHandle);
	}
}

bool MaterialManager::WaitForAsyncArtifactWorkersForTesting(const uint32_t timeoutMilliseconds)
{
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMilliseconds);
	while (g_activeMaterialArtifactWorkers.load(std::memory_order_acquire) != 0u)
	{
		if (std::chrono::steady_clock::now() >= deadline)
			return false;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return true;
}

size_t MaterialManager::GetPendingAsyncArtifactRequestCountForTesting()
{
	std::lock_guard lock(g_asyncMaterialMutex);
	return static_cast<size_t>(std::count_if(
		g_asyncMaterialRequests.begin(),
		g_asyncMaterialRequests.end(),
		[](const auto& entry)
		{
			return entry.second.future.valid();
			}));
}

size_t MaterialManager::GetMaxPendingAsyncArtifactRequestCountForTesting()
{
	return kMaxPendingAsyncMaterialArtifactRequests;
}

size_t MaterialManager::GetTotalAsyncArtifactRequestCountForTesting()
{
	std::lock_guard lock(g_asyncMaterialMutex);
	return g_asyncMaterialRequests.size();
}

size_t MaterialManager::GetFailedAsyncArtifactRequestCountForTesting()
{
	std::lock_guard lock(g_asyncMaterialMutex);
	return g_failedAsyncMaterialArtifacts.size();
}
#endif

void MaterialManager::PumpAsyncLoads(const size_t maxCompletions)
{
	PumpAsyncMaterialArtifactLoads(*this, maxCompletions, nullptr);
}

void MaterialManager::PumpAsyncLoadsForPaths(
	const std::unordered_set<std::string>& paths,
	const size_t maxCompletions,
	const std::function<bool()>& shouldStop,
	const bool allowReadyCompletionAfterStop)
{
	if (paths.empty())
		return;
	const auto pathBuildTelemetryBegin = std::chrono::steady_clock::now();
    const TrackedMaterialArtifactPaths trackedPaths(paths);
    NLS::Core::RecordArtifactLoadTelemetry({NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewPumpMaterialPathBuild,
                                            std::chrono::duration_cast<std::chrono::microseconds>(
                                                std::chrono::steady_clock::now() - pathBuildTelemetryBegin),
                                            paths.size(),
                                            std::string{"tracked-material-paths"}});
    PumpAsyncMaterialArtifactLoads(
        *this,
        maxCompletions,
        &trackedPaths,
        shouldStop,
        allowReadyCompletionAfterStop);
}

void MaterialManager::ClearShaderReferences(const NLS::Render::Shader* shader)
{
	if (shader == nullptr)
		return;

	for (const auto& [path, material] : GetResources())
	{
		(void)path;
		if (material != nullptr)
			material->ClearShaderReferences(shader);
	}
}

void MaterialManager::DestroyResource(Material* resource)
{
	NLS::Render::MaterialLoader::Destroy(resource);
}

void MaterialManager::ReloadResource(Material* resource, const std::string& path)
{
	std::string realPath = ResolveResourcePath(path);
	NLS::Render::MaterialLoader::Reload(*resource, realPath);
}
}
