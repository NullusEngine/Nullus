#include "Core/ResourceManagement/MeshManager.h"
#include "Core/Filesystem/FileSystem.h"

#include <Debug/Logger.h>
#include <Jobs/BackgroundJobQueue.h>
#include <Jobs/JobSystem.h>
#include <Profiling/AllocationTracker.h>
#include <Profiling/PerformanceStageStats.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Guid.h>
#include "Assets/ArtifactManifest.h"
#include <Filesystem/IniFile.h>
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/Resources/Parsers/AssimpParser.h"
#include "Rendering/Resources/Parsers/FbxSdkParser.h"
#include "Core/Filesystem/FileSystemQuery.h"

#ifndef NLS_HAS_ASSIMP_FBX_IMPORTER
#define NLS_HAS_ASSIMP_FBX_IMPORTER 0
#endif

#ifndef NLS_HAS_AUTODESK_FBX_SDK
#define NLS_HAS_AUTODESK_FBX_SDK 0
#endif

namespace
{
using EModelParserFlags = NLS::Render::EModelParserFlags;

std::string ToLower(std::string value)
{
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
    return value;
}

bool IsBuiltinPath(const std::string& path)
{
    return !path.empty() && path[0] == ':';
}

bool IsPrimitiveAliasPath(const std::string& path)
{
    return path.rfind("builtin:Primitive/", 0) == 0;
}

std::optional<std::string> PrimitiveAliasToBuiltinModelPath(const std::string& path)
{
    if (!IsPrimitiveAliasPath(path))
        return std::nullopt;

    auto primitiveName = path.substr(std::string("builtin:Primitive/").size());
    if (primitiveName.empty())
        return std::nullopt;

    primitiveName[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(primitiveName[0])));
    return std::string(":Models/") + primitiveName + ".fbx";
}

bool IsSourceModelExtension(const std::filesystem::path& path)
{
    const auto extension = ToLower(path.extension().string());
    return extension == ".fbx" || extension == ".obj" || extension == ".gltf" || extension == ".glb";
}

bool IsMeshArtifactPath(const std::filesystem::path& path)
{
    return NLS::Render::IsMeshArtifactFile(path);
}

std::string NormalizeResolvedArtifactPath(std::string path)
{
    if (path.empty())
        return {};

    std::replace(path.begin(), path.end(), '\\', '/');
    return std::filesystem::path(path).lexically_normal().generic_string();
}

bool IsAuthorizedContentArtifactPath(const std::string& path)
{
    const auto portableArtifactPath =
        NLS::Core::TryMakePortableContentArtifactPath(path);
    return portableArtifactPath.empty() ||
        NLS::Core::IsRuntimeArtifactPathAuthorized(portableArtifactPath);
}

bool MeshBuffersAreUploaded(const NLS::Render::Mesh& mesh)
{
    for (uint32_t lod = 0u; lod < mesh.GetLODCount(); ++lod)
    {
        const auto* level = mesh.GetLODMesh(lod);
        if (level == nullptr)
            return false;
        const auto indexView = level->GetIndexBufferView();
        if ((level->GetVertexCount() != 0u &&
                level->GetVertexBufferView().explicitBuffer == nullptr) ||
            (level->GetIndexCount() != 0u &&
                (!indexView || indexView->explicitBuffer == nullptr)))
        {
            return false;
        }
    }
    return true;
}

NLS::Render::Mesh* CreateRuntimeMesh(
    const NLS::Render::MeshRuntimeUploadRequest& request)
{
    if (request.vertices.empty())
        return nullptr;

    auto root = std::make_unique<NLS::Render::Mesh>(
        request.vertices,
        request.indices,
        request.materialIndex,
        NLS::Render::MeshBufferUploadMode::GpuOnly,
        request.boundingSphere,
        request.subMeshes);
    if (!request.lodResources.empty())
    {
        std::vector<std::unique_ptr<NLS::Render::Mesh>> lods;
        std::vector<float> screenSizes {1.0f};
        lods.reserve(request.lodResources.size());
        for (const auto& lod : request.lodResources)
        {
            lods.push_back(std::make_unique<NLS::Render::Mesh>(
                lod.vertices,
                lod.indices,
                lod.materialIndex,
                NLS::Render::MeshBufferUploadMode::GpuOnly,
                lod.boundingSphere,
                lod.subMeshes));
            screenSizes.push_back(lod.screenSize);
        }
        root->SetLODResources(std::move(lods), std::move(screenSizes), request.minLOD);
    }
    return root.release();
}

std::filesystem::path NormalizeVirtualBuiltinPath(const std::string& path)
{
    std::string relativePath = path;
    if (IsBuiltinPath(relativePath))
        relativePath.erase(relativePath.begin());
    std::replace(relativePath.begin(), relativePath.end(), '\\', '/');
    return std::filesystem::path(relativePath);
}

std::filesystem::path NormalizeConfiguredRoot(std::string path)
{
    while (!path.empty() && (path.back() == '/' || path.back() == '\\'))
        path.pop_back();
    return std::filesystem::path(path).lexically_normal();
}

EModelParserFlags GetModelMetadata(const std::string& path)
{
    auto metaFile = NLS::Filesystem::IniFile(path + ".meta");
    EModelParserFlags flags = EModelParserFlags::NONE;

    if (metaFile.GetOrDefault("CALC_TANGENT_SPACE", true)) flags |= EModelParserFlags::CALC_TANGENT_SPACE;
    if (metaFile.GetOrDefault("JOIN_IDENTICAL_VERTICES", true)) flags |= EModelParserFlags::JOIN_IDENTICAL_VERTICES;
    if (metaFile.GetOrDefault("MAKE_LEFT_HANDED", false)) flags |= EModelParserFlags::MAKE_LEFT_HANDED;
    if (metaFile.GetOrDefault("TRIANGULATE", true)) flags |= EModelParserFlags::TRIANGULATE;
    if (metaFile.GetOrDefault("REMOVE_COMPONENT", false)) flags |= EModelParserFlags::REMOVE_COMPONENT;
    if (metaFile.GetOrDefault("GEN_NORMALS", false)) flags |= EModelParserFlags::GEN_NORMALS;
    if (metaFile.GetOrDefault("GEN_SMOOTH_NORMALS", true)) flags |= EModelParserFlags::GEN_SMOOTH_NORMALS;
    if (metaFile.GetOrDefault("SPLIT_LARGE_MESHES", false)) flags |= EModelParserFlags::SPLIT_LARGE_MESHES;
    if (metaFile.GetOrDefault("PRE_TRANSFORM_VERTICES", false)) flags |= EModelParserFlags::PRE_TRANSFORM_VERTICES;
    if (metaFile.GetOrDefault("LIMIT_BONE_WEIGHTS", false)) flags |= EModelParserFlags::LIMIT_BONE_WEIGHTS;
    if (metaFile.GetOrDefault("VALIDATE_DATA_STRUCTURE", false)) flags |= EModelParserFlags::VALIDATE_DATA_STRUCTURE;
    if (metaFile.GetOrDefault("IMPROVE_CACHE_LOCALITY", true)) flags |= EModelParserFlags::IMPROVE_CACHE_LOCALITY;
    if (metaFile.GetOrDefault("REMOVE_REDUNDANT_MATERIALS", false)) flags |= EModelParserFlags::REMOVE_REDUNDANT_MATERIALS;
    if (metaFile.GetOrDefault("FIX_INFACING_NORMALS", false)) flags |= EModelParserFlags::FIX_INFACING_NORMALS;
    if (metaFile.GetOrDefault("SORT_BY_PTYPE", false)) flags |= EModelParserFlags::SORT_BY_PTYPE;
    if (metaFile.GetOrDefault("FIND_DEGENERATES", false)) flags |= EModelParserFlags::FIND_DEGENERATES;
    if (metaFile.GetOrDefault("FIND_INVALID_DATA", true)) flags |= EModelParserFlags::FIND_INVALID_DATA;
    if (metaFile.GetOrDefault("GEN_UV_COORDS", true)) flags |= EModelParserFlags::GEN_UV_COORDS;
    if (metaFile.GetOrDefault("TRANSFORM_UV_COORDS", false)) flags |= EModelParserFlags::TRANSFORM_UV_COORDS;
    if (metaFile.GetOrDefault("FIND_INSTANCES", true)) flags |= EModelParserFlags::FIND_INSTANCES;
    if (metaFile.GetOrDefault("OPTIMIZE_MESHES", true)) flags |= EModelParserFlags::OPTIMIZE_MESHES;
    if (metaFile.GetOrDefault("OPTIMIZE_GRAPH", false)) flags |= EModelParserFlags::OPTIMIZE_GRAPH;
    if (metaFile.GetOrDefault("FLIP_UVS", false)) flags |= EModelParserFlags::FLIP_UVS;
    if (metaFile.GetOrDefault("FLIP_WINDING_ORDER", false)) flags |= EModelParserFlags::FLIP_WINDING_ORDER;
    if (metaFile.GetOrDefault("SPLIT_BY_BONE_COUNT", false)) flags |= EModelParserFlags::SPLIT_BY_BONE_COUNT;
    if (metaFile.GetOrDefault("DEBONE", true)) flags |= EModelParserFlags::DEBONE;
    if (metaFile.GetOrDefault("GLOBAL_SCALE", true)) flags |= EModelParserFlags::GLOBAL_SCALE;
    if (metaFile.GetOrDefault("EMBED_TEXTURES", false)) flags |= EModelParserFlags::EMBED_TEXTURES;
    if (metaFile.GetOrDefault("FORCE_GEN_NORMALS", false)) flags |= EModelParserFlags::FORCE_GEN_NORMALS;
    if (metaFile.GetOrDefault("DROP_NORMALS", false)) flags |= EModelParserFlags::DROP_NORMALS;
    if (metaFile.GetOrDefault("GEN_BOUNDING_BOXES", false)) flags |= EModelParserFlags::GEN_BOUNDING_BOXES;

    return flags;
}

bool WriteMeshArtifact(
    const std::filesystem::path& artifactPath,
    const NLS::Render::ParsedMeshData& mesh)
{
    // `create_directories("")` is a silent success while `CreatePath("")` refuses, so an artifact path with no
    // parent must skip the create rather than fail on it -- that is the empty-guard's whole job.
    std::string directoryDiagnostics;
    if (!artifactPath.parent_path().empty() &&
        !NLS::Core::GetFileSystem().CreatePath(artifactPath.parent_path().string(), &directoryDiagnostics))
        return false;

    NLS::Render::MeshArtifactData artifact;
    artifact.vertices = mesh.vertices;
    artifact.indices = mesh.indices;
    artifact.materialIndex = mesh.materialIndex;
    const auto bytes = NLS::Render::SerializeMeshArtifact(artifact);
    if (bytes.empty())
        return false;

    std::ofstream output(artifactPath, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;

    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return output.good();
}

bool GenerateBuiltinMeshArtifact(
    const std::string& sourcePath,
    const std::filesystem::path& artifactPath,
    const EModelParserFlags parserFlags)
{
    std::vector<NLS::Render::ParsedMeshData> meshes;
    std::vector<std::string> materials;
    const auto extension = ToLower(std::filesystem::path(sourcePath).extension().string());
    bool loaded = false;
    if (extension == ".fbx")
    {
#if NLS_HAS_ASSIMP_FBX_IMPORTER
        {
            NLS::Render::AssimpParser parser;
            loaded = parser.LoadModelData(sourcePath, meshes, materials, parserFlags, nullptr, true);
        }
#endif
#if NLS_HAS_AUTODESK_FBX_SDK
        if (!loaded)
        {
            NLS::Render::FbxSdkParser parser;
            loaded = parser.LoadModelData(sourcePath, meshes, materials, parserFlags, nullptr, true);
        }
#endif
    }
    else
    {
        NLS::Render::AssimpParser parser;
        loaded = parser.LoadModelData(sourcePath, meshes, materials, parserFlags, nullptr, true);
    }
    if (!loaded || meshes.size() != 1u)
        return false;

    return WriteMeshArtifact(artifactPath, meshes.front());
}

std::string ResolveBuiltinMeshArtifactPath(const std::string& path)
{
    std::string sourcePathAlias = path;
    if (const auto primitiveSource = PrimitiveAliasToBuiltinModelPath(path))
        sourcePathAlias = *primitiveSource;

    if (!IsBuiltinPath(sourcePathAlias))
        return {};

    auto relativePath = NormalizeVirtualBuiltinPath(sourcePathAlias);
    if (!IsSourceModelExtension(relativePath))
        return {};

    const auto hashedFileName = NLS::Core::BuildArtifactStorageFileName(
        "BuiltinMeshArtifact:" + relativePath.generic_string());
    relativePath = relativePath.parent_path() / hashedFileName;
    std::error_code error;
    const auto projectAssetsPath = NLS::Core::MeshManager::ProjectAssetsRoot();
    std::filesystem::path projectCachePath;
    if (!projectAssetsPath.empty())
    {
        const auto projectAssetsRoot = NormalizeConfiguredRoot(projectAssetsPath);
        projectCachePath =
            (projectAssetsRoot.parent_path() /
             "Library" / "BuiltinArtifacts" / relativePath).lexically_normal();
        if (NLS::Core::FilesystemQuery::IsRegularFile(projectCachePath).value)
            return projectCachePath.string();
    }

    const auto bundledArtifactPath = std::filesystem::path("Library") / "BuiltinArtifacts" / relativePath;
    const auto realPath = NLS::Core::MeshManager::ResolveResourcePath(
        ":" + bundledArtifactPath.generic_string());
    if (NLS::Core::FilesystemQuery::IsRegularFile(realPath).value)
        return realPath;

    if (!projectCachePath.empty())
    {
        const auto sourcePath = NLS::Core::MeshManager::ResolveResourcePath(sourcePathAlias);
        if (NLS::Core::FilesystemQuery::IsRegularFile(sourcePath).value &&
            GenerateBuiltinMeshArtifact(sourcePath, projectCachePath, GetModelMetadata(sourcePath)))
        {
            return projectCachePath.string();
        }
    }

    return {};
}
}

namespace NLS::Core
{
namespace
{
struct AsyncMeshArtifactRequest
{
    const MeshManager* owner = nullptr;
    std::string path;
    // ResolveArtifactResourcePath normalizes the path once before it enters the async tables.
    std::string realPath;
    std::optional<std::filesystem::file_time_type> writeTime;
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
    size_t cancelableInterestCount = 0u;
    size_t sharedInterestCount = 0u;
    bool previewPriority = false;
    bool retryCancelledCompletion = false;
    std::shared_ptr<const std::vector<uint8_t>> preparedPayload;
    NLS::Base::JobHandle jobHandle;
    std::future<std::optional<NLS::Render::MeshArtifactBundle>> future;
    uint64_t runtimeUploadRequestId = 0u;
};

struct FailedMeshArtifactLoad
{
    const MeshManager* owner = nullptr;
    std::string realPath;
    std::optional<std::filesystem::file_time_type> writeTime;
};

struct AsyncMeshArtifactStateKey
{
    const MeshManager* owner = nullptr;
    std::string path;
    std::string realPath;

    [[nodiscard]] bool operator==(const AsyncMeshArtifactStateKey& other) const
    {
        return owner == other.owner && path == other.path;
    }
};

struct AsyncMeshArtifactStateKeyHash
{
    [[nodiscard]] size_t operator()(const AsyncMeshArtifactStateKey& key) const
    {
        return std::hash<const MeshManager*>{}(key.owner) ^ (std::hash<std::string>{}(key.path) << 1u);
    }
};

std::mutex g_asyncMeshMutex;
std::unordered_map<AsyncMeshArtifactStateKey, AsyncMeshArtifactRequest, AsyncMeshArtifactStateKeyHash> g_asyncMeshRequests;
std::unordered_map<AsyncMeshArtifactStateKey, FailedMeshArtifactLoad, AsyncMeshArtifactStateKeyHash> g_failedAsyncMeshArtifacts;
std::unordered_set<AsyncMeshArtifactStateKey, AsyncMeshArtifactStateKeyHash> g_cancelledAsyncMeshArtifacts;
std::atomic_size_t g_activeMeshArtifactWorkers {0u};
#if defined(NLS_ENABLE_TEST_HOOKS)
std::atomic_size_t g_artifactResourcePathResolutionCount {0u};
#endif
constexpr size_t kMaxPendingAsyncMeshArtifactRequests = 16u;
// Reserve a small, bounded active window for visible thumbnail previews so
// scene/import traffic cannot occupy every artifact worker slot.
constexpr size_t kMaxPreviewReservedAsyncMeshArtifactRequests = 4u;
constexpr size_t kMaxQueuedAsyncMeshArtifactRequests = 256u;
constexpr size_t kMaxTotalAsyncMeshArtifactRequests = 512u;

struct TrackedMeshArtifactPaths
{
    std::unordered_set<std::string> sourcePaths;
    std::unordered_set<std::string> normalizedRealPaths;
};

std::optional<std::filesystem::file_time_type> TryGetLastWriteTime(const std::string& path)
{
    std::error_code error;
    auto writeTime = std::filesystem::last_write_time(path, error);
    if (error)
        return std::nullopt;
    return writeTime;
}

MeshManager::Mesh* FindCachedMeshByEquivalentArtifactPath(
    MeshManager& manager,
    const std::string& realPath)
{
    return manager.FindRegisteredMeshByResolvedArtifactPath(realPath);
}

auto FindAsyncMeshRequestByEquivalentArtifactPath(
    std::unordered_map<AsyncMeshArtifactStateKey, AsyncMeshArtifactRequest, AsyncMeshArtifactStateKeyHash>& requests,
    const MeshManager& manager,
    const std::string& path,
    const std::string& realPath)
{
    if (auto exact = requests.find({ &manager, path }); exact != requests.end())
        return exact;
    return std::find_if(
        requests.begin(),
        requests.end(),
        [&manager, &path, &realPath](const auto& entry)
        {
            return entry.second.owner == &manager && (entry.first.path == path || entry.second.realPath == realPath);
        });
}

auto FindFailedMeshLoadByEquivalentArtifactPath(
    std::unordered_map<AsyncMeshArtifactStateKey, FailedMeshArtifactLoad, AsyncMeshArtifactStateKeyHash>& failures,
    const MeshManager& manager,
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
            return entry.second.owner == &manager && (entry.first.path == path || entry.second.realPath == realPath);
        });
}

void EraseCancelledMeshArtifactByEquivalentPath(
    std::unordered_set<AsyncMeshArtifactStateKey, AsyncMeshArtifactStateKeyHash>& cancelledArtifacts,
    const MeshManager& manager,
    const std::string& path,
    const std::string& realPath)
{
    for (auto it = cancelledArtifacts.begin(); it != cancelledArtifacts.end();)
    {
        if (it->owner == &manager && (it->path == path || it->realPath == realPath))
        {
            it = cancelledArtifacts.erase(it);
        }
        else
            ++it;
    }
}

bool MeshRequestMatchesAnyTrackedPath(
    const AsyncMeshArtifactRequest& request,
    const TrackedMeshArtifactPaths& paths)
{
    if (paths.sourcePaths.find(request.path) != paths.sourcePaths.end())
        return true;
    return !request.realPath.empty() && paths.normalizedRealPaths.contains(request.realPath);
}

TrackedMeshArtifactPaths BuildTrackedMeshArtifactPaths(const std::unordered_set<std::string>& paths)
{
    TrackedMeshArtifactPaths tracked;
    tracked.sourcePaths = paths;
    tracked.normalizedRealPaths.reserve(paths.size());
    for (const auto& path : paths)
    {
        const auto normalized = MeshManager::ResolveArtifactResourcePath(path);
        if (!normalized.empty())
            tracked.normalizedRealPaths.insert(normalized);
    }
    return tracked;
}

class MeshArtifactWorkerScope
{
public:
    MeshArtifactWorkerScope() { g_activeMeshArtifactWorkers.fetch_add(1u, std::memory_order_acq_rel); }
    ~MeshArtifactWorkerScope() { g_activeMeshArtifactWorkers.fetch_sub(1u, std::memory_order_acq_rel); }
};

struct MeshArtifactJobPayload
{
    std::string realPath;
    std::shared_ptr<const std::vector<uint8_t>> preparedPayload;
    std::shared_ptr<std::atomic_bool> cancellationFlag;
    std::promise<std::optional<NLS::Render::MeshArtifactBundle>> promise;
};

struct MeshArtifactLoadSubmission
{
    NLS::Base::JobHandle handle;
    std::future<std::optional<NLS::Render::MeshArtifactBundle>> future;
};

void RunMeshArtifactJob(void* userData)
{
    std::unique_ptr<MeshArtifactJobPayload> payload(static_cast<MeshArtifactJobPayload*>(userData));
    MeshArtifactWorkerScope workerScope;
    try
    {
        if (payload->cancellationFlag && payload->cancellationFlag->load(std::memory_order_acquire))
            payload->promise.set_value(std::nullopt);
        else if (payload->preparedPayload != nullptr)
            payload->promise.set_value(NLS::Render::DeserializeMeshArtifactBundle(*payload->preparedPayload));
        else
            payload->promise.set_value(NLS::Render::LoadMeshArtifactBundle(payload->realPath));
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

void CancelMeshArtifactJob(void* userData)
{
    std::unique_ptr<MeshArtifactJobPayload> payload(static_cast<MeshArtifactJobPayload*>(userData));
    if (payload->cancellationFlag)
        payload->cancellationFlag->store(true, std::memory_order_release);
    try
    {
        payload->promise.set_value(std::nullopt);
    }
    catch (...)
    {
    }
}

MeshArtifactLoadSubmission StartMeshArtifactLoad(
    AsyncMeshArtifactRequest& request)
{
    auto payload = std::make_unique<MeshArtifactJobPayload>();
    payload->realPath = request.realPath;
    payload->preparedPayload = std::move(request.preparedPayload);
    payload->cancellationFlag = request.cancelled;
    auto future = payload->promise.get_future();

    NLS::Base::BackgroundJobDesc desc;
    desc.function = RunMeshArtifactJob;
    desc.userData = payload.get();
    desc.cancelFunction = CancelMeshArtifactJob;
    desc.cancelUserData = payload.get();
    // Visible thumbnail resource continuations must make progress even while
    // scene/import background work is parsing large prefab artifacts.  The
    // request remains bounded by the preview reservation in the manager; this
    // only gives an already-admitted preview load the scheduler priority it
    // was promised by RequestAsyncArtifactForPreview.
    desc.priority = request.previewPriority
        ? NLS::Base::JobPriority::High
        : NLS::Base::JobPriority::Normal;
    desc.debugName = "MeshManager::AsyncArtifactLoad";

    const auto handle = NLS::Base::ScheduleBackgroundJob(desc);
    if (handle.id == 0u)
    {
        request.preparedPayload = std::move(payload->preparedPayload);
        return {};
    }

    (void)payload.release();
    return {handle, std::move(future)};
}

// Requests hold a slot from the moment they start until a pump retires them, not just
// while their work is unfinished. Counting only the unfinished ones let a burst start
// every request in turn -- each finished quickly and freed its slot immediately -- so a
// large prefab drag produced one live future per mesh and the "bounded" cap never
// applied. Counting all live futures is what the cap was always meant to bound.
size_t CountLiveMeshRequests()
{
    return static_cast<size_t>(std::count_if(
        g_asyncMeshRequests.begin(),
        g_asyncMeshRequests.end(),
        [](const auto& entry) { return entry.second.future.valid(); }));
}

size_t CountActiveMeshRequests()
{
    return static_cast<size_t>(std::count_if(
        g_asyncMeshRequests.begin(),
        g_asyncMeshRequests.end(),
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

size_t CountActiveMeshRequestsForOwner(const MeshManager& manager)
{
    return static_cast<size_t>(std::count_if(
        g_asyncMeshRequests.begin(),
        g_asyncMeshRequests.end(),
        [&manager](const auto& entry)
        {
            if (entry.second.owner != &manager || !entry.second.future.valid())
                return false;
            if (entry.second.jobHandle.id != 0u &&
                NLS::Base::IsCompleted(entry.second.jobHandle))
            {
                return false;
            }
            return entry.second.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
        }));
}

bool HasMeshArtifactStartCapacity(const bool previewPriority)
{
    const auto liveCount = CountLiveMeshRequests();
    const auto limit = kMaxPendingAsyncMeshArtifactRequests +
        (previewPriority ? kMaxPreviewReservedAsyncMeshArtifactRequests : 0u);
    return liveCount < limit;
}

size_t CountQueuedMeshRequestsForOwner(const MeshManager& manager)
{
    return static_cast<size_t>(std::count_if(
        g_asyncMeshRequests.begin(),
        g_asyncMeshRequests.end(),
        [&manager](const auto& entry)
        {
            return entry.second.owner == &manager;
        }));
}

void PromoteQueuedMeshArtifactLoads(
    MeshManager& manager,
    const TrackedMeshArtifactPaths* paths)
{
    for (;;)
    {
        const auto activeCount = CountActiveMeshRequests();
        const bool regularCapacity = activeCount < kMaxPendingAsyncMeshArtifactRequests;
        if (activeCount >= kMaxPendingAsyncMeshArtifactRequests +
            kMaxPreviewReservedAsyncMeshArtifactRequests)
            return;

        auto found = std::find_if(
            g_asyncMeshRequests.begin(),
            g_asyncMeshRequests.end(),
            [&manager, paths](auto& entry)
            {
                if (entry.second.owner != &manager ||
                    entry.second.future.valid() ||
                    entry.second.runtimeUploadRequestId != 0u)
                    return false;
                return entry.second.previewPriority &&
                    (paths == nullptr || MeshRequestMatchesAnyTrackedPath(entry.second, *paths));
            });
        if (found == g_asyncMeshRequests.end())
        {
            if (!regularCapacity)
                return;
            found = std::find_if(
                g_asyncMeshRequests.begin(),
                g_asyncMeshRequests.end(),
                [&manager, paths](auto& entry)
                {
                    if (entry.second.owner != &manager ||
                        entry.second.future.valid() ||
                        entry.second.runtimeUploadRequestId != 0u)
                        return false;
                    return paths == nullptr || MeshRequestMatchesAnyTrackedPath(entry.second, *paths);
                });
        }
        if (found == g_asyncMeshRequests.end())
            return;

            try
            {
                auto load = StartMeshArtifactLoad(found->second);
                if (!load.future.valid())
                {
                    if (NLS::Base::IsJobSystemInitialized())
                    {
                        g_failedAsyncMeshArtifacts[found->first] =
                            { found->second.owner, found->second.realPath, found->second.writeTime };
                        g_asyncMeshRequests.erase(found);
                        continue;
                    }
                    return;
                }
                found->second.jobHandle = load.handle;
                found->second.future = std::move(load.future);
            }
            catch (...)
        {
            g_failedAsyncMeshArtifacts[found->first] =
                { found->second.owner, found->second.realPath, found->second.writeTime };
            g_asyncMeshRequests.erase(found);
        }
    }
}

void PublishMeshUpload(MeshManager& manager, const AsyncMeshArtifactRequest& request, NLS::Render::MeshRuntimeUploadResult& upload)
{
    if (upload.success)
    {
        try
        {
            if (!upload.mesh && upload.uploadRequest)
                upload.mesh.reset(CreateRuntimeMesh(*upload.uploadRequest));
            if (upload.mesh)
            {
                if (!FindCachedMeshByEquivalentArtifactPath(manager, request.realPath))
                {
                    manager.RegisterResource(request.path, upload.mesh.get());
                    upload.mesh.release();
                }
                std::lock_guard lock(g_asyncMeshMutex);
                g_failedAsyncMeshArtifacts.erase({request.owner, request.path});
                return;
            }
        }
        catch (const std::exception& error)
        {
            upload.diagnostic = error.what();
        }
        catch (...)
        {
            upload.diagnostic = "unknown mesh creation error";
        }
    }

    NLS_LOG_ERROR("Async mesh runtime upload failed: " + request.realPath + " error=" + (upload.diagnostic.empty() ? "no mesh produced" : upload.diagnostic));
    std::lock_guard lock(g_asyncMeshMutex);
    g_failedAsyncMeshArtifacts[{request.owner, request.path}] = {request.owner, request.realPath, request.writeTime};
}

constexpr size_t kMaxBuffersPerBatch = 256u;
constexpr size_t kMaxUploadBytesPerBatch = 32u * 1024u * 1024u;

struct ReadyPreviewMesh
{
    AsyncMeshArtifactRequest request;
    NLS::Render::MeshRuntimeUploadResult upload;
};

void PublishPreviewMeshBatch(
    MeshManager& manager,
    NLS::Render::Driver& driver,
    std::vector<ReadyPreviewMesh>& ready,
    std::vector<uint64_t>& sizes)
{
    if (ready.empty())
        return;

    const auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(driver);
    if (device && !sizes.empty() && device->BeginInitialBufferUploadBatch(sizes))
    {
        // The batch owns the transfer until submission. Never expose a buffer while it is being recorded.
        for (auto& entry : ready)
        {
            try
            {
                entry.upload.mesh.reset(CreateRuntimeMesh(*entry.upload.uploadRequest));
            }
            catch (...)
            {
                entry.upload.success = false;
            }
        }
        const bool submitted = device->EndInitialBufferUploadBatch();
        for (auto& entry : ready)
        {
            auto& upload = entry.upload;
            if (!submitted || !upload.mesh || !MeshBuffersAreUploaded(*upload.mesh))
            {
                upload.success = false;
                upload.mesh.reset();
                upload.diagnostic = "preview mesh buffer batch failed";
            }
        }
    }
    for (auto& entry : ready)
        PublishMeshUpload(manager, entry.request, entry.upload);
    ready.clear();
    sizes.clear();
}

void PumpAsyncMeshArtifactLoads(
    MeshManager& manager,
    const size_t maxCompletions,
    const TrackedMeshArtifactPaths* paths,
    const std::function<bool()>& shouldStop = {},
    const bool allowReadyCompletionAfterStop = false)
{
    size_t completedCount = 0u;

    std::vector<std::pair<AsyncMeshArtifactStateKey, uint64_t>> runtimeUploads;
    {
        std::lock_guard lock(g_asyncMeshMutex);
        runtimeUploads.reserve(g_asyncMeshRequests.size());
        for (const auto& [key, request] : g_asyncMeshRequests)
        {
            if (request.owner != &manager || request.runtimeUploadRequestId == 0u)
                continue;
            // A runtime upload is already the completed second half of this
            // manager's request.  It must be retired independently of the
            // current artifact-path inspection window: the preview resource
            // cursor can move to another dependency between the RHI record
            // and completion.  Path filtering here otherwise leaves a ready
            // upload stranded forever when that path is no longer in the
            // current continuation set.
            runtimeUploads.emplace_back(key, request.runtimeUploadRequestId);
        }
    }

    if (auto* driver = NLS::Render::TryGetLocatedDriver(); driver != nullptr)
    {
        std::vector<ReadyPreviewMesh> ready;
        std::vector<uint64_t> sizes;
        size_t bytes = 0;
        for (const auto& [key, uploadRequestId] : runtimeUploads)
        {
            if (completedCount >= maxCompletions)
                break;

            // Polling a ready upload is also the point at which the runtime
            // mesh is materialized and registered. Keep that potentially large
            // operation inside the caller's frame budget; the next pump can
            // retire the same upload without losing it.
            if (shouldStop && shouldStop() && !allowReadyCompletionAfterStop)
                break;

            // Completed RHI uploads are already past the expensive artifact
            // inspection phase.  Retire them even when the ordinary resource
            // pump deadline has elapsed; otherwise a ready result can remain
            // in the driver forever and the thumbnail continuation never sees
            // the registered mesh.  The completion count still bounds the
            // main-thread materialization work.
            auto upload = NLS::Render::DriverResourceAccess::ConsumeMeshRuntimeUploadResult(
                *driver,
                uploadRequestId);
            if (!upload.ready)
                continue;

            AsyncMeshArtifactRequest request;
            {
                std::lock_guard lock(g_asyncMeshMutex);
                auto found = g_asyncMeshRequests.find(key);
                if (found == g_asyncMeshRequests.end() || found->second.runtimeUploadRequestId != uploadRequestId)
                {
                    continue;
                }
                request = std::move(found->second);
                g_asyncMeshRequests.erase(found);
            }

            if (request.previewPriority && upload.success && !upload.mesh && upload.uploadRequest)
            {
                const auto& payload = *upload.uploadRequest;
                const auto uploadBytes = payload.ByteSize();
                const size_t bufferCount = 2u * (1u + payload.lodResources.size());
                if (uploadBytes > kMaxUploadBytesPerBatch - bytes || sizes.size() + bufferCount > kMaxBuffersPerBatch)
                {
                    PublishPreviewMeshBatch(manager, *driver, ready, sizes);
                    bytes = 0u;
                }
                if (uploadBytes <= kMaxUploadBytesPerBatch && bufferCount <= kMaxBuffersPerBatch)
                {
                    const auto appendBuffers = [&sizes](const auto& mesh)
                    {
                        if (!mesh.vertices.empty())
                            sizes.push_back(mesh.vertices.size() * sizeof(NLS::Render::Vertex));
                        if (!mesh.indices.empty())
                            sizes.push_back(mesh.indices.size() * sizeof(uint32_t));
                    };
                    appendBuffers(payload);
                    for (const auto& level : payload.lodResources)
                        appendBuffers(level);
                    bytes += uploadBytes;
                    ready.push_back({std::move(request), std::move(upload)});
                    ++completedCount;
                    continue;
                }
            }
            PublishMeshUpload(manager, request, upload);
            ++completedCount;
        }
        PublishPreviewMeshBatch(manager, *driver, ready, sizes);
    }

    // An empty path window is used by preview continuations solely to retire
    // runtime uploads whose artifact path has already left the inspection
    // cursor.  Do not fall through into the ordinary path-filtered scan:
    // every candidate would normalize its artifact path even though an empty
    // filter can never match it.  On large prefabs this turns a bounded upload
    // poll into an O(request-count) filesystem/path-normalization stall.
    if (paths != nullptr && paths->sourcePaths.empty() && paths->normalizedRealPaths.empty())
        return;

    // Starting a queued artifact job is scheduler bookkeeping, not a bounded
    // main-thread completion.  A thumbnail resource pump may have exhausted
    // its inspection budget before reaching this function; honoring the stop
    // predicate before promoting the matching queued request would leave a
    // request permanently queued even though the worker and preview slots are
    // idle.  Promote it before the completion loop so the next pump can retire
    // the future without allowing this frame to perform synchronous work.
    if (completedCount < maxCompletions)
    {
        std::lock_guard lock(g_asyncMeshMutex);
        PromoteQueuedMeshArtifactLoads(manager, paths);
    }

    while (completedCount < maxCompletions)
    {
        AsyncMeshArtifactRequest request;
        {
            std::lock_guard lock(g_asyncMeshMutex);
            PromoteQueuedMeshArtifactLoads(manager, paths);
            auto found = std::find_if(
                g_asyncMeshRequests.begin(),
                g_asyncMeshRequests.end(),
                [&manager, paths](auto& entry)
                {
                    if (entry.second.owner != &manager)
                        return false;
                    if (paths != nullptr && !MeshRequestMatchesAnyTrackedPath(entry.second, *paths))
                        return false;
                    return entry.second.future.valid() &&
                        entry.second.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                });
            if (found == g_asyncMeshRequests.end())
                return;

            if (shouldStop && shouldStop() && !allowReadyCompletionAfterStop)
                return;

            // A ready future is already past the background loading phase.
            // Preview continuations are allowed to retire it even when the
            // caller's inspection deadline has elapsed: scanning a large
            // prefab can consume the whole budget and otherwise leave ready
            // preview requests stranded indefinitely.  Ordinary resource
            // requests still honor shouldStop above. Completion work remains
            // bounded by maxCompletions, and the path filter still prevents
            // unrelated resources from being materialized in this pump.
            request = std::move(found->second);
            g_asyncMeshRequests.erase(found);
        }

        std::optional<NLS::Render::MeshArtifactBundle> artifact;
        try
        {
            artifact = request.future.get();
        }
        catch (const std::exception& exception)
        {
            NLS_LOG_ERROR(
                std::string("Async mesh artifact load failed: ") +
                request.realPath +
                " error=" +
                exception.what());
            std::lock_guard lock(g_asyncMeshMutex);
            g_failedAsyncMeshArtifacts[{ request.owner, request.path }] = { request.owner, request.realPath, request.writeTime };
            ++completedCount;
            continue;
        }
        catch (...)
        {
            NLS_LOG_ERROR("Async mesh artifact load failed: " + request.realPath + " error=unknown");
            std::lock_guard lock(g_asyncMeshMutex);
            g_failedAsyncMeshArtifacts[{ request.owner, request.path }] = { request.owner, request.realPath, request.writeTime };
            ++completedCount;
            continue;
        }

        {
            std::lock_guard lock(g_asyncMeshMutex);
            auto cancelled = std::find_if(
                g_cancelledAsyncMeshArtifacts.begin(),
                g_cancelledAsyncMeshArtifacts.end(),
                [&request](const auto& entry)
                {
                    return entry.owner == request.owner && (entry.path == request.path || entry.realPath == request.realPath);
                });
            if (cancelled != g_cancelledAsyncMeshArtifacts.end())
            {
                g_cancelledAsyncMeshArtifacts.erase(cancelled);
                ++completedCount;
                continue;
            }
        }

        if (artifact.has_value())
        {
            if (FindCachedMeshByEquivalentArtifactPath(manager, request.realPath) != nullptr)
            {
                std::lock_guard lock(g_asyncMeshMutex);
                g_failedAsyncMeshArtifacts.erase({ request.owner, request.path });
                ++completedCount;
                continue;
            }

            if (auto* driver = NLS::Render::TryGetLocatedDriver();
                driver != nullptr &&
                NLS::Render::DriverRendererAccess::HasExplicitRHI(*driver))
            {
                NLS::Render::MeshRuntimeUploadRequest uploadRequest;
                auto& lod0 = artifact->lodResources.front().mesh;
                uploadRequest.vertices = std::move(lod0.vertices);
                uploadRequest.indices = std::move(lod0.indices);
                uploadRequest.materialIndex = lod0.materialIndex;
                uploadRequest.subMeshes = std::move(lod0.subMeshes);
                uploadRequest.boundingSphere = lod0.boundingSphere;
                uploadRequest.minLOD = artifact->minLOD;
                uploadRequest.lodResources.reserve(artifact->lodResources.size() - 1u);
                for (size_t lodIndex = 1u; lodIndex < artifact->lodResources.size(); ++lodIndex)
                {
                    auto& level = artifact->lodResources[lodIndex];
                    uploadRequest.lodResources.push_back({std::move(level.mesh.vertices), std::move(level.mesh.indices), level.mesh.materialIndex, level.mesh.boundingSphere, level.screenSize, std::move(level.mesh.subMeshes)});
                }
                uploadRequest.debugName = request.path;
                const uint64_t uploadRequestId =
                    NLS::Render::DriverResourceAccess::RequestMeshRuntimeUpload(
                        *driver,
                        std::move(uploadRequest));
                if (uploadRequestId != 0u)
                {
                    request.jobHandle = {};
                    request.future = {};
                    request.runtimeUploadRequestId = uploadRequestId;
                    std::lock_guard lock(g_asyncMeshMutex);
                    g_asyncMeshRequests.emplace(
                        AsyncMeshArtifactStateKey{ request.owner, request.path },
                        std::move(request));
                    ++completedCount;
                    continue;
                }
            }

            MeshManager::Mesh* mesh = nullptr;
            try
            {
                mesh = NLS::Render::Mesh::CreateFromArtifact(*artifact).release();
                manager.RegisterResource(request.path, mesh);
                mesh = nullptr;
                std::lock_guard lock(g_asyncMeshMutex);
                g_failedAsyncMeshArtifacts.erase({ request.owner, request.path });
            }
            catch (const std::exception& exception)
            {
                if (mesh)
                    manager.DestroyResource(mesh);
                NLS_LOG_ERROR(
                    std::string("Async mesh runtime creation failed: ") +
                    request.realPath +
                    " error=" +
                    exception.what());
                std::lock_guard lock(g_asyncMeshMutex);
                g_failedAsyncMeshArtifacts[{ request.owner, request.path }] = { request.owner, request.realPath, request.writeTime };
            }
            catch (...)
            {
                if (mesh)
                    manager.DestroyResource(mesh);
                NLS_LOG_ERROR("Async mesh runtime creation failed: " + request.realPath + " error=unknown");
                std::lock_guard lock(g_asyncMeshMutex);
                g_failedAsyncMeshArtifacts[{ request.owner, request.path }] = { request.owner, request.realPath, request.writeTime };
            }
        }
        else
        {
            std::lock_guard lock(g_asyncMeshMutex);
            if (request.retryCancelledCompletion &&
                request.cancelableInterestCount + request.sharedInterestCount > 0u)
            {
                request.cancelled = std::make_shared<std::atomic_bool>(false);
                request.jobHandle = {};
                request.future = {};
                request.retryCancelledCompletion = false;
                g_failedAsyncMeshArtifacts.erase({ request.owner, request.path });
                g_asyncMeshRequests.emplace(
                    AsyncMeshArtifactStateKey{ request.owner, request.path },
                    std::move(request));
            }
            else
            {
                g_failedAsyncMeshArtifacts[{ request.owner, request.path }] =
                    { request.owner, request.realPath, request.writeTime };
            }
        }

        ++completedCount;
    }
}

void ClearAsyncMeshArtifactStateForOwner(const MeshManager& manager)
{
    std::vector<AsyncMeshArtifactRequest> removedRequests;
    {
        std::lock_guard lock(g_asyncMeshMutex);
        for (auto it = g_asyncMeshRequests.begin(); it != g_asyncMeshRequests.end();)
        {
            if (it->second.owner == &manager)
            {
                if (it->second.cancelled)
                    it->second.cancelled->store(true, std::memory_order_release);
                removedRequests.push_back(std::move(it->second));
                it = g_asyncMeshRequests.erase(it);
            }
            else
                ++it;
        }
        for (auto it = g_failedAsyncMeshArtifacts.begin(); it != g_failedAsyncMeshArtifacts.end();)
        {
            if (it->second.owner == &manager)
                it = g_failedAsyncMeshArtifacts.erase(it);
            else
                ++it;
        }
        for (auto it = g_cancelledAsyncMeshArtifacts.begin(); it != g_cancelledAsyncMeshArtifacts.end();)
        {
            if (it->owner == &manager)
                it = g_cancelledAsyncMeshArtifacts.erase(it);
            else
                ++it;
        }
    }
    for (auto& request : removedRequests)
    {
        if (request.runtimeUploadRequestId != 0u)
        {
            if (auto* driver = NLS::Render::TryGetLocatedDriver(); driver != nullptr)
            {
                NLS::Render::DriverResourceAccess::CancelMeshRuntimeUpload(
                    *driver,
                    request.runtimeUploadRequestId);
            }
        }
        if (request.jobHandle.id != 0u)
            NLS::Base::Complete(request.jobHandle);
    }
}
}

std::string MeshManager::ResolveResourcePath(const std::string& path)
{
    return GetRealPath(path);
}

std::string MeshManager::ResolveArtifactResourcePath(const std::string& path)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    g_artifactResourcePathResolutionCount.fetch_add(1u, std::memory_order_relaxed);
#endif
    auto resolved = ResolveBuiltinMeshArtifactPath(path);
    if (!resolved.empty())
        return NormalizeResolvedArtifactPath(std::move(resolved));
    return NormalizeResolvedArtifactPath(ResolveResourcePath(path));
}

const std::string& MeshManager::ProjectAssetsRoot()
{
    return GetProjectAssetsPath();
}

MeshManager::Mesh* MeshManager::FindRegisteredMeshByResolvedArtifactPath(
    const std::string& realPath) const
{
    const auto normalizedPath = NormalizeResolvedArtifactPath(realPath);
    if (normalizedPath.empty())
        return nullptr;

    std::lock_guard lock(m_meshPathIndexMutex);
    const auto found = m_meshPathIndex.find(normalizedPath);
    return found != m_meshPathIndex.end() ? found->second.resource : nullptr;
}

std::optional<std::string> MeshManager::FindRegisteredMeshPathByResolvedArtifactPath(
    const std::string& realPath) const
{
    const auto normalizedPath = NormalizeResolvedArtifactPath(realPath);
    if (normalizedPath.empty())
        return std::nullopt;

    std::lock_guard lock(m_meshPathIndexMutex);
    const auto found = m_meshPathIndex.find(normalizedPath);
    if (found == m_meshPathIndex.end() || found->second.resource == nullptr)
        return std::nullopt;
    return found->second.registeredPath;
}

void MeshManager::IndexMeshPath(const std::string& path, Mesh* resource)
{
    if (resource == nullptr)
        return;

    // Exact absolute artifact requests already carry their canonical path. Do
    // not resolve them again while indexing a completed async load; besides
    // being redundant, this kept the thumbnail pump on the path-resolution
    // counter for every completion.
    const auto normalizedPath = NormalizeResolvedArtifactPath(
        std::filesystem::path(path).is_absolute() ? path : ResolveArtifactResourcePath(path));
    if (normalizedPath.empty())
        return;

    m_meshPathIndex[normalizedPath] = { path, resource };
    resource->SetSourceArtifactPath(normalizedPath);
}

void MeshManager::RemoveMeshPathIndexEntry(const std::string& path, Mesh* resource)
{
    const auto normalizedPath = NormalizeResolvedArtifactPath(
        std::filesystem::path(path).is_absolute() ? path : ResolveArtifactResourcePath(path));
    if (normalizedPath.empty())
        return;

    const auto found = m_meshPathIndex.find(normalizedPath);
    if (found != m_meshPathIndex.end() &&
        found->second.registeredPath == path &&
        found->second.resource == resource)
    {
        m_meshPathIndex.erase(found);
    }
}

namespace
{
size_t EstimateMeshObjectBytes(const Render::Mesh* mesh)
{
    size_t bytes = 0u;
    if (mesh == nullptr)
        return bytes;
    const uint32_t lodCount = mesh->GetLODCount();
    for (uint32_t lodIndex = 0u; lodIndex < lodCount; ++lodIndex)
    {
        const Render::Mesh* lod = mesh->GetLODMesh(lodIndex);
        if (lod == nullptr)
            continue;
        bytes += static_cast<size_t>(lod->GetVertexCount()) * sizeof(Render::Vertex);
        bytes += static_cast<size_t>(lod->GetIndexCount()) * sizeof(uint32_t);
    }
    return bytes;
}

void RegisterTrackedMeshObject(const std::string& path, Render::Mesh* resource)
{
    if (resource == nullptr)
        return;
    std::vector<void*> references;
    const uint32_t lodCount = resource->GetLODCount();
    for (uint32_t lodIndex = 0u; lodIndex < lodCount; ++lodIndex)
    {
        const Render::Mesh* lod = resource->GetLODMesh(lodIndex);
        if (lod != nullptr && lod->GetRHIMesh() != nullptr)
            references.push_back(const_cast<void*>(static_cast<const void*>(lod->GetRHIMesh().get())));
    }
    NLS::Base::AllocationTracker::RegisterTrackedObject(
        resource,
        "Mesh",
        path,
        EstimateMeshObjectBytes(resource),
        NLS::Base::AllocationCategory::Rendering,
        std::span<void*>(references.data(), references.size()));
}
}

void MeshManager::OnResourceRegistered(const std::string& path, Mesh* resource)
{
    {
        std::lock_guard lock(m_meshPathIndexMutex);
        IndexMeshPath(path, resource);
    }
    RegisterTrackedMeshObject(path, resource);
}

void MeshManager::OnResourceUnregistered(const std::string& path, Mesh* resource)
{
    {
        std::lock_guard lock(m_meshPathIndexMutex);
        RemoveMeshPathIndexEntry(path, resource);
    }
    if (resource != nullptr)
        NLS::Base::AllocationTracker::UnregisterTrackedObject(resource);
}

void MeshManager::OnResourceMoved(
    const std::string& previousPath,
    const std::string& newPath,
    Mesh* resource)
{
    {
        std::lock_guard lock(m_meshPathIndexMutex);
        RemoveMeshPathIndexEntry(previousPath, resource);
        IndexMeshPath(newPath, resource);
    }
    RegisterTrackedMeshObject(newPath, resource);
}

void MeshManager::OnAllResourcesUnregistered()
{
    std::lock_guard lock(m_meshPathIndexMutex);
    m_meshPathIndex.clear();
}

MeshManager::~MeshManager()
{
    ClearAsyncMeshArtifactStateForOwner(*this);
    // Release every version while the derived destroy hook is still valid;
    // pinned versions outlive this call through their owners.
    UnloadResources();
    CloseOwnerLifetime();
}

MeshManager::Mesh* MeshManager::CreateResource(const std::string& path)
{
    const auto realPath = ResolveArtifactResourcePath(path);
    if (!IsAuthorizedContentArtifactPath(path) || !IsAuthorizedContentArtifactPath(realPath))
        return nullptr;

    if (!IsMeshArtifactPath(realPath))
        return nullptr;

    std::optional<NLS::Render::MeshArtifactBundle> meshArtifact;
    {
        NLS::Base::PerformanceStageScope scope(
            NLS::Base::PerformanceStageDomain::Prefab,
            "PrewarmMeshArtifactLoad",
            NLS::Base::PerformanceStageThread::Main);
        meshArtifact = NLS::Render::LoadMeshArtifactBundle(realPath);
    }
    if (!meshArtifact.has_value())
        return nullptr;

    NLS::Base::PerformanceStageScope scope(
        NLS::Base::PerformanceStageDomain::Prefab,
        "PrewarmMeshRuntimeCreate",
        NLS::Base::PerformanceStageThread::Main);
    return NLS::Render::Mesh::CreateFromArtifact(*meshArtifact).release();
}

MeshManager::Mesh* MeshManager::PrewarmArtifact(const std::string& path)
{
    // Prewarm is called again after the pipelined startup prewarm has already registered the
    // meshes. Resolve the live manager record first so a synchronous prewarm pass becomes a cache
    // hit instead of re-running the published-artifact loader for every already-loaded mesh.
    if (auto* cached = GetResource(path, false))
        return cached;
    if (auto published = LoadPublishedArtifact(path))
        return *published;

    const auto realPath = ResolveArtifactResourcePath(path);
    if (!IsAuthorizedContentArtifactPath(path) || !IsAuthorizedContentArtifactPath(realPath))
        return nullptr;

    if (auto* cached = FindCachedMeshByEquivalentArtifactPath(*this, realPath))
        return cached;

    if (!IsMeshArtifactPath(realPath))
        return nullptr;

    std::error_code error;
    if (!NLS::Core::FilesystemQuery::IsRegularFile(realPath).value)
        return nullptr;

    const auto* resourceType = GetResourceTypeName();
    ResourceLoadProgressScope::Report({
        resourceType,
        path,
        std::string("Prewarming ") + resourceType + ": " + path,
        false,
        false
    });
    auto* prewarmed = GetResource(path, true);
    ResourceLoadProgressScope::Report({
        resourceType,
        path,
        std::string(prewarmed ? "Prewarmed " : "Failed to prewarm ") + resourceType + ": " + path,
        true,
        prewarmed != nullptr
    });
    return prewarmed;
}

void MeshManager::PrewarmArtifactsPipelined(
    const std::vector<std::string>& paths,
    const uint32_t maxLODCount,
    std::vector<std::string>* lodLimitedPaths)
{
    if (paths.empty())
        return;

    if (!NLS::Base::IsJobSystemInitialized() ||
        NLS::Base::GetBackgroundJobWorkerCount() == 0u)
    {
        for (const auto& path : paths)
            PrewarmArtifact(path);
        return;
    }
    if (lodLimitedPaths != nullptr)
        lodLimitedPaths->clear();

    NLS::Base::PerformanceStageScope scope(
        NLS::Base::PerformanceStageDomain::Prefab,
        "PrewarmMeshPipelined",
        NLS::Base::PerformanceStageThread::Main);
    const auto begin = std::chrono::steady_clock::now();
    struct Candidate
    {
        std::string path;
        std::string realPath;
    };
    std::unordered_set<std::string> seen;
    seen.reserve(paths.size());

    struct Pending
    {
        Candidate candidate;
        NLS::Base::JobHandle handle;
        std::future<std::optional<NLS::Render::MeshArtifactBundle>> future;
    };
    // The DX12 initial-upload path accepts one batch of up to 256 buffers.
    // Sponza meshes expose several buffers each, so keep enough meshes in
    // flight to fill that batch instead of draining every eight on a fence.
    constexpr size_t kMaxInFlight = 32u;
    std::deque<Pending> pending;
    size_t nextCandidate = 0u;
    size_t scheduled = 0u;
    size_t loaded = 0u;
    size_t failed = 0u;
    size_t batched = 0u;
    size_t batchFailures = 0u;
    size_t uploadBatches = 0u;
    std::shared_ptr<NLS::Render::RHIDevice> device;
    if (auto* driver = NLS::Render::TryGetLocatedDriver())
        device = NLS::Render::DriverRendererAccess::GetExplicitDevice(*driver);
    auto fillWindow = [&]()
    {
        while (pending.size() < kMaxInFlight && nextCandidate < paths.size())
        {
            const auto& path = paths[nextCandidate++];
            if (GetResource(path, false) != nullptr || !IsAuthorizedContentArtifactPath(path))
                continue;

            auto realPath = ResolveArtifactResourcePath(path);
            // The worker validates both native containers and raw LOD bundles during the load.
            // Probing here would parse the metadata or decode the entire bundle on the caller.
            if (!IsAuthorizedContentArtifactPath(realPath) || !seen.insert(realPath).second)
                continue;
            if (FindCachedMeshByEquivalentArtifactPath(*this, realPath) != nullptr || !NLS::Core::FilesystemQuery::IsRegularFile(realPath).value)
                continue;

            Candidate candidate{path, std::move(realPath)};
            AsyncMeshArtifactRequest request;
            request.realPath = candidate.realPath;
            MeshArtifactLoadSubmission submission;
            try
            {
                submission = StartMeshArtifactLoad(request);
            }
            catch (const std::exception& exception)
            {
                NLS_LOG_ERROR("Pipelined mesh artifact scheduling failed: " +
                    candidate.realPath + " error=" + exception.what());
            }
            if (!submission.future.valid())
            {
                if (PrewarmArtifact(candidate.path) != nullptr)
                    ++loaded;
                else
                    ++failed;
                continue;
            }
            pending.push_back({std::move(candidate), submission.handle, std::move(submission.future)});
            ++scheduled;
        }
    };

    struct Ready
    {
        Candidate candidate;
        NLS::Render::MeshArtifactBundle artifact;
    };
    std::vector<Ready> ready;
    ready.reserve(kMaxInFlight);
    std::vector<uint64_t> bufferSizes;
    bufferSizes.reserve(kMaxBuffersPerBatch);
    std::vector<uint64_t> nextBufferSizes;
    size_t uploadBytes = 0u;
    // Batched batches are submitted without waiting on their fence. Remember
    // which meshes are only guaranteed after the final drain so a deferred
    // GPU failure can be repaired instead of leaving a broken mesh registered.
    std::vector<std::string> deferredBatchPaths;
    auto flushReady = [&]()
    {
        if (ready.empty())
            return;
        NLS::Base::PerformanceStageScope createScope(
            NLS::Base::PerformanceStageDomain::Prefab,
            "PrewarmMeshRuntimeCreate",
            NLS::Base::PerformanceStageThread::Main);
        const bool batching = device != nullptr && !bufferSizes.empty() &&
            device->BeginInitialBufferUploadBatch(bufferSizes);
        if (batching)
            ++uploadBatches;
        std::vector<std::unique_ptr<Mesh>> meshes;
        meshes.reserve(ready.size());
        for (const auto& item : ready)
        {
            std::unique_ptr<Mesh> mesh;
            try
            {
                mesh = NLS::Render::Mesh::CreateFromArtifact(item.artifact, maxLODCount);
            }
            catch (const std::exception& exception)
            {
                NLS_LOG_ERROR("Pipelined mesh runtime creation failed: " +
                    item.candidate.path + " error=" + exception.what());
            }
            meshes.push_back(std::move(mesh));
        }
        const bool batchUploaded = !batching || device->EndInitialBufferUploadBatch();
        if (batching && !batchUploaded)
            ++batchFailures;
        for (size_t index = 0u; index < ready.size(); ++index)
        {
            const auto& path = ready[index].candidate.path;
            auto& mesh = meshes[index];
            if (batching && batchUploaded && mesh)
            {
                if (!MeshBuffersAreUploaded(*mesh))
                {
                    mesh.reset();
                    ++batchFailures;
                }
            }
            if (!batchUploaded)
                mesh.reset();
            Mesh* registered = nullptr;
            if (mesh)
            {
                registered = RegisterResource(path, mesh.get());
                if (registered == mesh.get())
                    mesh.release();
            }
            if (!registered && device != nullptr)
                registered = PrewarmArtifact(path);
            ResourceLoadProgressScope::Report({
                GetResourceTypeName(), path,
                std::string(registered ? "Prewarmed " : "Failed to prewarm ") + "Mesh: " + path,
                true, registered != nullptr});
            if (registered != nullptr)
            {
                ++loaded;
                if (batching && batchUploaded)
                {
                    ++batched;
                    deferredBatchPaths.push_back(path);
                }
            }
            else
                ++failed;
        }
        ready.clear();
        bufferSizes.clear();
        uploadBytes = 0u;
    };

    fillWindow();
    while (!pending.empty())
    {
        auto current = std::move(pending.front());
        pending.pop_front();
        std::optional<NLS::Render::MeshArtifactBundle> artifact;
        try
        {
            artifact = current.future.get();
        }
        catch (const std::exception& exception)
        {
            NLS_LOG_ERROR("Pipelined mesh artifact load failed: " +
                current.candidate.realPath + " error=" + exception.what());
        }
        NLS::Base::Complete(current.handle);
        fillWindow();

        if (!artifact.has_value() || artifact->lodResources.empty())
        {
            ++failed;
            continue;
        }
        if (FindCachedMeshByEquivalentArtifactPath(*this, current.candidate.realPath) != nullptr)
        {
            ++loaded;
            continue;
        }

        const size_t uploadLODCount = (std::min)(
            artifact->lodResources.size(), static_cast<size_t>(maxLODCount));
        if (lodLimitedPaths != nullptr && uploadLODCount < artifact->lodResources.size())
            lodLimitedPaths->push_back(current.candidate.path);

        nextBufferSizes.clear();
        nextBufferSizes.reserve(uploadLODCount * 2u);
        size_t nextUploadBytes = 0u;
        for (size_t lodIndex = 0u; lodIndex < uploadLODCount; ++lodIndex)
        {
            const auto& lod = artifact->lodResources[lodIndex];
            if (!lod.mesh.vertices.empty())
                nextBufferSizes.push_back(lod.mesh.vertices.size() * sizeof(NLS::Render::Vertex));
            if (!lod.mesh.indices.empty())
                nextBufferSizes.push_back(lod.mesh.indices.size() * sizeof(uint32_t));
        }
        for (const auto size : nextBufferSizes)
            nextUploadBytes += size;
        if (!ready.empty() &&
            (ready.size() >= kMaxInFlight ||
                bufferSizes.size() + nextBufferSizes.size() > kMaxBuffersPerBatch ||
                nextUploadBytes > kMaxUploadBytesPerBatch - uploadBytes))
        {
            flushReady();
        }
        ResourceLoadProgressScope::Report({
            GetResourceTypeName(), current.candidate.path,
            "Prewarming Mesh: " + current.candidate.path, false, false});
        if (nextBufferSizes.size() > kMaxBuffersPerBatch ||
            nextUploadBytes > kMaxUploadBytesPerBatch)
        {
            ready.push_back({std::move(current.candidate), std::move(*artifact)});
            flushReady();
            continue;
        }
        uploadBytes += nextUploadBytes;
        bufferSizes.insert(bufferSizes.end(), nextBufferSizes.begin(), nextBufferSizes.end());
        ready.push_back({std::move(current.candidate), std::move(*artifact)});
        if (ready.size() == kMaxInFlight)
            flushReady();
    }
    flushReady();

    if (device != nullptr && !deferredBatchPaths.empty())
    {
        const auto drainBegin = std::chrono::steady_clock::now();
        const size_t deferredBatchFailures = device->WaitForInitialUploads();
        NLS_LOG_INFO("[Startup] Pipelined mesh prewarm deferredUploads=" +
            std::to_string(deferredBatchPaths.size()) + " failedBatches=" +
            std::to_string(deferredBatchFailures) + " drainMs=" +
            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - drainBegin).count()));
        if (deferredBatchFailures != 0u)
        {
            for (const auto& path : deferredBatchPaths)
            {
                auto* mesh = FindCachedMeshByEquivalentArtifactPath(*this, ResolveArtifactResourcePath(path));
                if (mesh != nullptr && MeshBuffersAreUploaded(*mesh))
                    continue;

                if (mesh != nullptr)
                    UnloadResource(path);
                if (PrewarmArtifact(path) != nullptr)
                    ++loaded;
                else
                    ++failed;
            }
        }
    }

    scope.AddCounter("scheduledCount", scheduled);
    scope.AddCounter("loadedCount", loaded);
    scope.AddCounter("failedCount", failed);
    scope.AddCounter("batchedCount", batched);
    scope.AddCounter("uploadBatchCount", uploadBatches);
    scope.AddCounter("batchFailureCount", batchFailures);
    NLS_LOG_INFO("[Startup] Pipelined mesh prewarm queued=" + std::to_string(scheduled) +
        " loaded=" + std::to_string(loaded) + " failed=" + std::to_string(failed) +
        " batched=" + std::to_string(batched) + " uploadBatches=" + std::to_string(uploadBatches) +
        " batchFailures=" + std::to_string(batchFailures) +
        " elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - begin).count()));
}

size_t MeshManager::CompleteDeferredLODs(
    const std::vector<std::string>& paths,
    const size_t startIndex,
    const size_t maxMeshesPerCall)
{
    if (startIndex >= paths.size() || maxMeshesPerCall == 0u)
        return paths.size();

    std::shared_ptr<NLS::Render::RHIDevice> device;
    if (auto* driver = NLS::Render::TryGetLocatedDriver())
        device = NLS::Render::DriverRendererAccess::GetExplicitDevice(*driver);

    const size_t endIndex = (std::min)(paths.size(), startIndex + maxMeshesPerCall);
    size_t completed = 0u;
    for (size_t pathIndex = startIndex; pathIndex < endIndex; ++pathIndex)
    {
        const auto& path = paths[pathIndex];
        const auto realPath = ResolveArtifactResourcePath(path);
        auto* root = FindCachedMeshByEquivalentArtifactPath(*this, realPath);
        if (root == nullptr || root->GetLODCount() > 1u)
            continue;

        auto bundle = NLS::Render::LoadMeshArtifactBundle(realPath);
        if (!bundle.has_value() || bundle->lodResources.size() <= 1u)
            continue;

        std::vector<uint64_t> bufferSizes;
        bufferSizes.reserve((bundle->lodResources.size() - 1u) * 2u);
        for (size_t lodIndex = 1u; lodIndex < bundle->lodResources.size(); ++lodIndex)
        {
            const auto& lod = bundle->lodResources[lodIndex].mesh;
            if (!lod.vertices.empty())
                bufferSizes.push_back(lod.vertices.size() * sizeof(NLS::Render::Vertex));
            if (!lod.indices.empty())
                bufferSizes.push_back(lod.indices.size() * sizeof(uint32_t));
        }

        const bool batching = device != nullptr && !bufferSizes.empty() &&
            device->BeginInitialBufferUploadBatch(bufferSizes);
        std::vector<std::unique_ptr<Mesh>> lods;
        std::vector<float> screenSizes;
        lods.reserve(bundle->lodResources.size() - 1u);
        screenSizes.reserve(bundle->lodResources.size());
        screenSizes.push_back(bundle->lodResources.front().screenSize);
        for (size_t lodIndex = 1u; lodIndex < bundle->lodResources.size(); ++lodIndex)
        {
            const auto& level = bundle->lodResources[lodIndex];
            lods.push_back(std::make_unique<Mesh>(
                level.mesh.vertices,
                level.mesh.indices,
                level.mesh.materialIndex,
                NLS::Render::MeshBufferUploadMode::GpuOnly,
                level.mesh.boundingSphere,
                level.mesh.subMeshes));
            screenSizes.push_back(level.screenSize);
        }

        const bool uploaded = !batching || device->EndInitialBufferUploadBatch();
        if (!uploaded)
        {
            NLS_LOG_WARNING(
                "Deferred mesh LOD completion failed to submit for " + path);
            continue;
        }
        if (device != nullptr)
            (void)device->WaitForInitialUploads();

        const bool valid = std::all_of(
            lods.begin(),
            lods.end(),
            [](const std::unique_ptr<Mesh>& lod)
            {
                return lod != nullptr && MeshBuffersAreUploaded(*lod);
            });
        if (!valid)
        {
            NLS_LOG_WARNING(
                "Deferred mesh LOD completion produced invalid GPU buffers for " + path);
            continue;
        }

        root->SetLODResources(std::move(lods), std::move(screenSizes), bundle->minLOD);
        ++completed;
    }

    NLS_LOG_INFO(
        "[Startup] Deferred mesh LOD completion processed paths=" +
        std::to_string(endIndex - startIndex) + " completed=" +
        std::to_string(completed) + " nextIndex=" + std::to_string(endIndex));
    return endIndex;
}

MeshManager::Mesh* MeshManager::RequestAsyncArtifact(
    const std::string& path,
    const bool cancelableInterest)
{
    return RequestAsyncArtifactInternal(path, cancelableInterest, false, {});
}

MeshManager::Mesh* MeshManager::RequestAsyncArtifactForPreview(
    const std::string& path,
    const bool cancelableInterest)
{
    return RequestAsyncArtifactInternal(path, cancelableInterest, true, {});
}

MeshManager::Mesh* MeshManager::RequestAsyncPreparedArtifactForPreview(
    const std::string& path,
    std::shared_ptr<const std::vector<uint8_t>> payload,
    const bool cancelableInterest)
{
    return RequestAsyncArtifactInternal(
        path,
        cancelableInterest,
        true,
        std::move(payload));
}

MeshManager::Mesh* MeshManager::RequestAsyncArtifactInternal(
    const std::string& path,
    const bool cancelableInterest,
    const bool previewPriority,
    std::shared_ptr<const std::vector<uint8_t>> preparedPayload)
{
    if (auto* cached = GetResource(path, false))
        return cached;

    const auto realPath = ResolveArtifactResourcePath(path);
    const bool hasPreparedPayload = preparedPayload != nullptr && !preparedPayload->empty();
    // Preview requests may use an absolute artifact path while the scene
    // registered the same mesh through its portable/source path. Resolve the
    // artifact identity through the registration index before starting another
    // async load, regardless of the spelling of the request path.
    if (auto* cached = FindCachedMeshByEquivalentArtifactPath(*this, realPath))
        return cached;
    // Probing a bundle decodes every LOD. The preview worker validates its contents during the actual load.
    const bool storedPreview = previewPriority && !NLS::Core::TryMakePortableContentArtifactPath(realPath).empty();
    if (storedPreview && (!IsAuthorizedContentArtifactPath(path) || !IsAuthorizedContentArtifactPath(realPath)))
        return nullptr;
    if (!storedPreview && !hasPreparedPayload && !IsMeshArtifactPath(realPath))
        return nullptr;

    std::error_code error;
    if (!hasPreparedPayload && !NLS::Core::FilesystemQuery::IsRegularFile(realPath).value)
        return nullptr;

    const auto writeTime = TryGetLastWriteTime(realPath);
    AsyncMeshArtifactRequest request;
    request.owner = this;
    request.path = path;
    request.realPath = realPath;
    request.writeTime = writeTime;
    request.cancelableInterestCount = cancelableInterest ? 1u : 0u;
    request.sharedInterestCount = cancelableInterest ? 0u : 1u;
    request.previewPriority = previewPriority;
    request.preparedPayload = std::move(preparedPayload);
    {
        std::lock_guard lock(g_asyncMeshMutex);
        if (auto existing = FindAsyncMeshRequestByEquivalentArtifactPath(g_asyncMeshRequests, *this, path, realPath);
            existing != g_asyncMeshRequests.end())
        {
            if (cancelableInterest)
                ++existing->second.cancelableInterestCount;
            else
                ++existing->second.sharedInterestCount;
            EraseCancelledMeshArtifactByEquivalentPath(
                g_cancelledAsyncMeshArtifacts,
                *this,
                path,
                realPath);
            if (existing->second.cancelled)
                existing->second.cancelled->store(false, std::memory_order_release);
            existing->second.previewPriority = existing->second.previewPriority || previewPriority;
            if (existing->second.preparedPayload == nullptr &&
                request.preparedPayload != nullptr &&
                !existing->second.future.valid() &&
                existing->second.runtimeUploadRequestId == 0u)
            {
                existing->second.preparedPayload = std::move(request.preparedPayload);
            }
            existing->second.retryCancelledCompletion = true;
            return nullptr;
        }
        auto failed = FindFailedMeshLoadByEquivalentArtifactPath(g_failedAsyncMeshArtifacts, *this, path, realPath);
        if (failed != g_failedAsyncMeshArtifacts.end())
        {
            if (!hasPreparedPayload && failed->second.realPath == realPath && failed->second.writeTime == writeTime)
            {
                return nullptr;
            }
            g_failedAsyncMeshArtifacts.erase(failed);
        }
        EraseCancelledMeshArtifactByEquivalentPath(g_cancelledAsyncMeshArtifacts, *this, path, realPath);
        const auto queuedRequestCount = CountQueuedMeshRequestsForOwner(*this);
        const auto queuedRequestLimit = previewPriority
            ? kMaxTotalAsyncMeshArtifactRequests
            : kMaxQueuedAsyncMeshArtifactRequests;
        if (queuedRequestCount >= queuedRequestLimit)
            return nullptr;
        if (HasMeshArtifactStartCapacity(previewPriority))
        {
            try
            {
                auto load = StartMeshArtifactLoad(request);
                if (load.future.valid())
                {
                    request.jobHandle = load.handle;
                    request.future = std::move(load.future);
                }
                else if (NLS::Base::IsJobSystemInitialized())
                {
                    g_failedAsyncMeshArtifacts[{ this, path }] = { this, realPath, writeTime };
                    return nullptr;
                }
            }
            catch (...)
            {
                g_failedAsyncMeshArtifacts[{ this, path }] = { this, realPath, writeTime };
                return nullptr;
            }
        }
        g_asyncMeshRequests.emplace(AsyncMeshArtifactStateKey{ this, path }, std::move(request));
    }

    return nullptr;
}

void MeshManager::CancelAsyncArtifact(const std::string& path)
{
    if (path.empty())
        return;

    const auto realPath = ResolveArtifactResourcePath(path);
    std::lock_guard lock(g_asyncMeshMutex);
    if (auto found = FindAsyncMeshRequestByEquivalentArtifactPath(g_asyncMeshRequests, *this, path, realPath);
        found != g_asyncMeshRequests.end())
    {
        if (found->second.cancelableInterestCount > 0u)
            --found->second.cancelableInterestCount;
        if (found->second.cancelableInterestCount == 0u && found->second.sharedInterestCount == 0u)
        {
            if (found->second.cancelled)
                found->second.cancelled->store(true, std::memory_order_release);
            if (!found->second.future.valid())
            {
                if (found->second.runtimeUploadRequestId != 0u)
                {
                    if (auto* driver = NLS::Render::TryGetLocatedDriver(); driver != nullptr)
                    {
                        NLS::Render::DriverResourceAccess::CancelMeshRuntimeUpload(
                            *driver,
                            found->second.runtimeUploadRequestId);
                    }
                }
                g_asyncMeshRequests.erase(found);
                return;
            }
            g_cancelledAsyncMeshArtifacts.insert({ found->second.owner, found->second.path, found->second.realPath });
        }
        return;
    }
    if (auto failed = FindFailedMeshLoadByEquivalentArtifactPath(g_failedAsyncMeshArtifacts, *this, path, realPath);
        failed != g_failedAsyncMeshArtifacts.end())
    {
        g_failedAsyncMeshArtifacts.erase(failed);
    }
}

bool MeshManager::IsAsyncArtifactLoadPending(const std::string& path) const
{
    {
        std::lock_guard lock(g_asyncMeshMutex);
        if (g_asyncMeshRequests.find({ this, path }) != g_asyncMeshRequests.end())
            return true;
        if (g_asyncMeshRequests.empty())
            return false;
    }

    const auto realPath = ResolveArtifactResourcePath(path);
    std::lock_guard lock(g_asyncMeshMutex);
    return FindAsyncMeshRequestByEquivalentArtifactPath(
        g_asyncMeshRequests,
        *this,
        path,
        realPath) != g_asyncMeshRequests.end();
}

bool MeshManager::IsAsyncArtifactLoadFailed(const std::string& path) const
{
    {
        std::lock_guard lock(g_asyncMeshMutex);
        if (g_failedAsyncMeshArtifacts.empty())
            return false;
    }

    const auto realPath = ResolveArtifactResourcePath(path);
    const auto writeTime = TryGetLastWriteTime(realPath);
    std::lock_guard lock(g_asyncMeshMutex);
    auto failed = FindFailedMeshLoadByEquivalentArtifactPath(g_failedAsyncMeshArtifacts, *this, path, realPath);
    return failed != g_failedAsyncMeshArtifacts.end() && failed->second.realPath == realPath && failed->second.writeTime == writeTime;
}

bool MeshManager::IsAsyncArtifactLoadPendingExactPath(const std::string& path) const
{
    std::lock_guard lock(g_asyncMeshMutex);
    return g_asyncMeshRequests.find({ this, path }) != g_asyncMeshRequests.end();
}

bool MeshManager::IsAsyncArtifactLoadFailedExactPath(const std::string& path) const
{
    std::string realPath;
    std::optional<std::filesystem::file_time_type> expectedWriteTime;
    {
        std::lock_guard lock(g_asyncMeshMutex);
        const auto failed = g_failedAsyncMeshArtifacts.find({ this, path });
        if (failed == g_failedAsyncMeshArtifacts.end())
            return false;
        realPath = failed->second.realPath;
        expectedWriteTime = failed->second.writeTime;
    }

    return expectedWriteTime == TryGetLastWriteTime(realPath);
}

AsyncArtifactRequestDiagnostics MeshManager::GetAsyncArtifactRequestDiagnostics()
{
    std::lock_guard lock(g_asyncMeshMutex);
    AsyncArtifactRequestDiagnostics diagnostics;
    diagnostics.totalRequests = g_asyncMeshRequests.size();
    diagnostics.activeRequests = CountActiveMeshRequests();
    diagnostics.failedRequests = g_failedAsyncMeshArtifacts.size();
    diagnostics.maxActiveRequests =
        kMaxPendingAsyncMeshArtifactRequests + kMaxPreviewReservedAsyncMeshArtifactRequests;
    for (const auto& [_, request] : g_asyncMeshRequests)
    {
        if (request.previewPriority)
        {
            ++diagnostics.previewRequests;
            if (!request.future.valid())
                ++diagnostics.previewQueuedRequests;
            else if (request.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                ++diagnostics.previewActiveRequests;
        }
        if (request.runtimeUploadRequestId != 0u)
            ++diagnostics.runtimeUploadPendingRequests;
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

AsyncArtifactRequestDiagnostics MeshManager::GetAsyncArtifactRequestDiagnosticsForOwner() const
{
    std::lock_guard lock(g_asyncMeshMutex);
    AsyncArtifactRequestDiagnostics diagnostics;
    diagnostics.maxActiveRequests =
        kMaxPendingAsyncMeshArtifactRequests + kMaxPreviewReservedAsyncMeshArtifactRequests;
    for (const auto& [_, request] : g_asyncMeshRequests)
    {
        if (request.owner != this)
            continue;

        ++diagnostics.totalRequests;
        if (request.previewPriority)
        {
            ++diagnostics.previewRequests;
            if (!request.future.valid())
                ++diagnostics.previewQueuedRequests;
            else if (request.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                ++diagnostics.previewActiveRequests;
        }
        if (request.runtimeUploadRequestId != 0u)
            ++diagnostics.runtimeUploadPendingRequests;
        if (!request.future.valid())
        {
            ++diagnostics.queuedRequests;
            continue;
        }
        if (request.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            ++diagnostics.readyRequests;
    }
    diagnostics.activeRequests = CountActiveMeshRequestsForOwner(*this);
    diagnostics.failedRequests = static_cast<size_t>(std::count_if(
        g_failedAsyncMeshArtifacts.begin(),
        g_failedAsyncMeshArtifacts.end(),
        [this](const auto& entry)
        {
            return entry.second.owner == this;
        }));
    return diagnostics;
}

void MeshManager::PumpAsyncLoads(const size_t maxCompletions)
{
    PumpAsyncMeshArtifactLoads(*this, maxCompletions, nullptr);
}

void MeshManager::PumpAsyncLoadsForPaths(
    const std::unordered_set<std::string>& paths,
    const size_t maxCompletions,
    const std::function<bool()>& shouldStop,
    const bool allowReadyCompletionAfterStop)
{
    const auto trackedPaths = BuildTrackedMeshArtifactPaths(paths);
    PumpAsyncMeshArtifactLoads(
        *this,
        maxCompletions,
        &trackedPaths,
        shouldStop,
        allowReadyCompletionAfterStop);
}

void MeshManager::PumpAsyncLoadsForExactPaths(
    const std::unordered_set<std::string>& paths,
    const size_t maxCompletions,
    const std::function<bool()>& shouldStop,
    const bool allowReadyCompletionAfterStop)
{
    TrackedMeshArtifactPaths trackedPaths;
    trackedPaths.sourcePaths = paths;
    PumpAsyncMeshArtifactLoads(
        *this,
        maxCompletions,
        &trackedPaths,
        shouldStop,
        allowReadyCompletionAfterStop);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void MeshManager::ClearAsyncArtifactRequestStateForTesting()
{
    std::vector<AsyncMeshArtifactRequest> removedRequests;
    {
        std::lock_guard lock(g_asyncMeshMutex);
        removedRequests.reserve(g_asyncMeshRequests.size());
        for (auto& [path, request] : g_asyncMeshRequests)
        {
            if (request.cancelled)
                request.cancelled->store(true, std::memory_order_release);
            removedRequests.push_back(std::move(request));
        }
        g_asyncMeshRequests.clear();
        g_failedAsyncMeshArtifacts.clear();
        g_cancelledAsyncMeshArtifacts.clear();
    }
    for (auto& request : removedRequests)
    {
        if (request.runtimeUploadRequestId != 0u)
        {
            if (auto* driver = NLS::Render::TryGetLocatedDriver(); driver != nullptr)
            {
                NLS::Render::DriverResourceAccess::CancelMeshRuntimeUpload(
                    *driver,
                    request.runtimeUploadRequestId);
            }
        }
        if (request.jobHandle.id != 0u)
            NLS::Base::Complete(request.jobHandle);
    }
}

bool MeshManager::WaitForAsyncArtifactWorkersForTesting(const uint32_t timeoutMilliseconds)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMilliseconds);
    while (true)
    {
        bool hasScheduledWork = false;
        {
            std::lock_guard lock(g_asyncMeshMutex);
            hasScheduledWork = std::any_of(
                g_asyncMeshRequests.begin(),
                g_asyncMeshRequests.end(),
                [](const auto& entry)
                {
                    return entry.second.future.valid() &&
                        entry.second.future.wait_for(std::chrono::milliseconds(0)) !=
                            std::future_status::ready;
                });
        }
        if (!hasScheduledWork &&
            g_activeMeshArtifactWorkers.load(std::memory_order_acquire) == 0u)
        {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

size_t MeshManager::GetMaxPendingAsyncArtifactRequestCountForTesting()
{
    return kMaxPendingAsyncMeshArtifactRequests;
}

size_t MeshManager::GetPendingAsyncArtifactRequestCountForTesting()
{
    std::lock_guard lock(g_asyncMeshMutex);
    return static_cast<size_t>(std::count_if(
        g_asyncMeshRequests.begin(),
        g_asyncMeshRequests.end(),
        [](const auto& entry)
        {
            return entry.second.future.valid();
        }));
}

size_t MeshManager::GetTotalAsyncArtifactRequestCountForTesting()
{
    std::lock_guard lock(g_asyncMeshMutex);
    return g_asyncMeshRequests.size();
}

size_t MeshManager::GetFailedAsyncArtifactRequestCountForTesting()
{
    std::lock_guard lock(g_asyncMeshMutex);
    return g_failedAsyncMeshArtifacts.size();
}

void MeshManager::ResetArtifactResourcePathResolutionCountForTesting()
{
    g_artifactResourcePathResolutionCount.store(0u, std::memory_order_relaxed);
}

size_t MeshManager::GetArtifactResourcePathResolutionCountForTesting()
{
    return g_artifactResourcePathResolutionCount.load(std::memory_order_relaxed);
}
#endif

void MeshManager::DestroyResource(Mesh* resource)
{
    delete resource;
}

void MeshManager::ReloadResource(Mesh* resource, const std::string& path)
{
    if (resource == nullptr)
        return;

    const auto realPath = ResolveArtifactResourcePath(path);
    if (!IsAuthorizedContentArtifactPath(path) || !IsAuthorizedContentArtifactPath(realPath))
        return;

    if (!IsMeshArtifactPath(realPath))
        return;

    auto meshArtifact = NLS::Render::LoadMeshArtifactBundle(realPath);
    if (!meshArtifact.has_value())
        return;

    const auto& lod0 = meshArtifact->lodResources.front().mesh;
    resource->Reload(
        lod0.vertices,
        lod0.indices,
        lod0.materialIndex,
        NLS::Render::MeshBufferUploadMode::GpuOnly,
        lod0.boundingSphere,
        lod0.subMeshes);
    std::vector<std::unique_ptr<MeshManager::Mesh>> lods;
    std::vector<float> screenSizes;
    for (size_t index = 1u; index < meshArtifact->lodResources.size(); ++index)
    {
        const auto& level = meshArtifact->lodResources[index];
        lods.push_back(std::make_unique<MeshManager::Mesh>(
            level.mesh.vertices, level.mesh.indices, level.mesh.materialIndex, NLS::Render::MeshBufferUploadMode::GpuOnly, level.mesh.boundingSphere, level.mesh.subMeshes));
        screenSizes.push_back(level.screenSize);
    }
    screenSizes.insert(screenSizes.begin(), meshArtifact->lodResources.front().screenSize);
    resource->SetLODResources(std::move(lods), std::move(screenSizes), meshArtifact->minLOD);
}
}
