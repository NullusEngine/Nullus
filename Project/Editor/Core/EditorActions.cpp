#include <filesystem>
#include "Core/Filesystem/FileSystem.h"

#include "Filesystem/FileSystemQuery.h"
#include "Filesystem/FileSystem.h"
#include <algorithm>
#include <any>
#include <cstdlib>
#include <exception>
#include <future>
#include <iostream>
#include <fstream>
#include <sstream>
#include <chrono>
#include <deque>
#include <iterator>
#include <mutex>
#include <memory>
#include <atomic>
#include <optional>
#include <queue>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <Debug/Logger.h>
#include <Jobs/JobSystem.h>
#include <Profiling/Profiler.h>
#include <Profiling/PerformanceStageStats.h>

#include <Components/MeshRenderer.h>
#include <Components/MeshFilter.h>
#include <Object/Object.h>
#include <Rendering/Resources/Material.h>
#include <Rendering/Resources/Texture2D.h>
#include <Rendering/Resources/Shader.h>
#include <Rendering/EditorDefaultResources.h>
#include <Math/Vector4.h>
#include <Math/Vector2.h>


#include <Windowing/Dialogs/OpenFileDialog.h>
#include <Windowing/Dialogs/SaveFileDialog.h>
#include <Windowing/Dialogs/MessageBox.h>

#include <Utils/PathParser.h>
#include <Utils/String.h>
#include <Utils/SystemCalls.h>
#include <Platform/Process/Process.h>

#include "Core/EditorActions.h"
#include "Undo/SceneUndoScopeResolver.h"
#include "Core/SceneDirtyPolicy.h"
#include "Project/Editor/Assets/DistanceFieldBuildService.h"
#include <Scripting/ProjectPhysicsTiming.h>
#include "Inspector/NativeReflectionAdapter.h"
#include "Scripting/ManagedScriptDebugSession.h"
#include <Rendering/Context/DriverAccess.h>
#include "Undo/EditorUndoService.h"
#include "Undo/EditorUndoMutationContext.h"
#include "Core/PrefabInstanceResourceLifetime.h"
#include "Core/RendererResourceStreamingBudget.h"
#include "Assets/ImportedAssetDB.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetImporterFacade.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/EditorAssetDatabase.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetPathUtils.h"
#include "Assets/ImportedPrefabRendererDependencyTemplates.h"
#include "Assets/AssetThumbnailService.h"
#include "Assets/PreviewRenderableSnapshot.h"
#include "Assets/PrefabEditorWorkflow.h"
#include "Assets/PrefabUtilityFacade.h"
#include "Assets/SceneRestorePrefabArtifactLoader.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Engine/Assets/SpriteAsset.h"
#include "Engine/Components/SpriteRendererComponent.h"
#include "Engine/PrimitiveFactory.h"
#include "Components/TransformComponent.h"
#include "Inspector/EditorSelectionService.h"
#include "Panels/Inspector.h"
#include "Panels/SceneView.h"
#include "Panels/AssetBrowser.h"
#include "ResourceManagement/MaterialManager.h"
#include "ResourceManagement/ShaderManager.h"
#include "ResourceManagement/MeshManager.h"
#include "ResourceManagement/ResourceLifetimeRegistry.h"
#include "Rendering/ResourceManagement/ResourceCacheBudget.h"
#include "Panels/Console.h"
#include "ServiceLocator.h"
#include "Panels/AssetView.h"
#include "Panels/GameView.h"
#include "Panels/Hierarchy.h"
#include "Panels/SceneView.h"
#include "Reflection/Type.h"
#include "Serialize/ObjectGraphDocument.h"
#include "Serialize/ObjectGraphReader.h"
#include "Serialize/ObjectGraphSerializer.h"
#include "Serialize/ObjectGraphWriter.h"
#include "ResourceManagement/TextureManager.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Resources/Loaders/MaterialLoader.h"
// #include "Panels/AssetView.h"

#ifdef MessageBox
#undef MessageBox
#endif
#ifdef ERROR
#undef ERROR
#endif
#ifdef IGNORE
#undef IGNORE
#endif
// #include "Panels/GameView.h"
// #include "Panels/Inspector.h"
// #include "Panels/ProjectSettings.h"

using namespace NLS;
using namespace NLS::Editor;

namespace
{
using NLS::Core::ResourceLifetimeOwnerKind;
using NLS::Core::ResourceLifetimeResourceType;
using NLS::Core::ResourceLifetimeRegistry;

constexpr uint64_t kSceneLoadProgressTaskKey = 0x4E4C5343656E654Cull;
constexpr size_t kImportedResourceTrimCandidatesPerSlice = 8u;
constexpr size_t kImportedResourceTrimBytesPerSlice = 64u * 1024u * 1024u;

std::string FormatDragDropDiagnosticsForLog(
    const NLS::Editor::EditorAssetDragDropBridgeResult& result)
{
    if (result.dragDrop.diagnostics.empty())
        return {};

    std::ostringstream stream;
    bool first = true;
    for (const auto& diagnostic : result.dragDrop.diagnostics)
    {
        if (!first)
            stream << "; ";
        first = false;
        stream << diagnostic.code << ": " << diagnostic.message;
    }
    return stream.str();
}

std::optional<std::string> ReadTextFileAtPath(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
        return std::nullopt;

    std::ostringstream stream;
    stream << input.rdbuf();
    return stream.str();
}

bool WriteTextFileAtomicallyAtPath(const std::filesystem::path& path, const std::string& text)
{
    std::error_code error;
    const auto parentPath = path.parent_path();
    if (!parentPath.empty())
    {
        // A create failure is the only case `if (error)` could fire: an already-existing directory is a success on
        // both sides, so the direct branch means the same thing.
        if (!NLS::Core::GetFileSystem().CreatePath(parentPath.string(), nullptr))
            return false;
    }

    const auto tempPath = path.string() + ".tmp";
    {
        std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
        if (!output.is_open())
            return false;
        output << text;
        if (!output.good())
            return false;
    }

    // Two atomic attempts: rename, and if that fails clear the target and try once more. A copy fallback would
    // leave the file at both paths in the middle of a save.
    std::string renameDiagnostics;
    if (NLS::Core::GetFileSystem().AtomicMove(tempPath, path.string(), &renameDiagnostics))
        return true;

    (void)NLS::Core::GetFileSystem().Delete(path.string(), /*recurse=*/false);
    if (!NLS::Core::GetFileSystem().AtomicMove(tempPath, path.string(), &renameDiagnostics))
    {
        (void)NLS::Core::GetFileSystem().Delete(tempPath, /*recurse=*/false);
        return false;
    }
    return true;
}

std::unordered_map<NLS::Core::AssetId, std::string> BuildUpToDateArtifactSourcePathIndex(
    const std::filesystem::path& projectRoot)
{
    std::unordered_map<NLS::Core::AssetId, std::string> sourcePathByAssetId;
    NLS::Core::ImportedAssetDB artifactDatabase;
    if (!artifactDatabase.Load(projectRoot / "Library" / "ArtifactDB"))
        return sourcePathByAssetId;

    artifactDatabase.VisitRecords([&sourcePathByAssetId](const NLS::Core::ArtifactDatabaseRecord& record)
    {
        if (record.status != NLS::Core::ArtifactRecordStatus::UpToDate ||
            !record.sourceAssetId.IsValid() ||
            record.sourcePath.empty())
        {
            return;
        }

        sourcePathByAssetId.emplace(record.sourceAssetId, NLS::Editor::NormalizeEditorAssetPath(record.sourcePath));
    });
    return sourcePathByAssetId;
}

// The runtime manifest snapshot already materialized every UpToDate record's
// sourcePath during the Context refresh. Deriving the index from it avoids a
// second full LMDB open+scan on the scene-restore path.
std::unordered_map<NLS::Core::AssetId, std::string> BuildArtifactSourcePathIndexFromManifest(
    const NLS::Engine::RuntimeAssetManifest& manifest)
{
    std::unordered_map<NLS::Core::AssetId, std::string> sourcePathByAssetId;
    const auto addEntry = [&sourcePathByAssetId](const NLS::Engine::RuntimeAssetManifestEntry& entry)
    {
        if (!entry.assetId.IsValid() || entry.sourcePath.empty())
            return;
        sourcePathByAssetId.emplace(
            entry.assetId, NLS::Editor::NormalizeEditorAssetPath(entry.sourcePath));
    };
    // Primary entries carry the source asset identity; fill the rest afterwards
    // so a sub-asset entry can never shadow the primary source path.
    for (const auto& entry : manifest.entries)
        if (entry.primary)
            addEntry(entry);
    for (const auto& entry : manifest.entries)
        if (!entry.primary)
            addEntry(entry);
    return sourcePathByAssetId;
}

struct ArtifactSourcePathIndexStamp
{
    int64_t writeTime = 0;
    uintmax_t size = 0u;

    friend bool operator==(const ArtifactSourcePathIndexStamp& lhs, const ArtifactSourcePathIndexStamp& rhs) = default;
};

struct ArtifactSourcePathIndexLoadResult
{
    std::unordered_map<NLS::Core::AssetId, std::string> sourcePathByAssetId;
    bool loadedFromCache = false;
};

constexpr std::string_view kArtifactSourcePathIndexCacheMagic = "NullusSceneRestorePrefabSourceIndexV1";

std::filesystem::path ArtifactSourcePathIndexCachePath(const std::filesystem::path& projectRoot)
{
    return projectRoot / "Library" / "SceneRestorePrefabSourceIndex.cache";
}

std::optional<ArtifactSourcePathIndexStamp> GetArtifactDatabaseStamp(const std::filesystem::path& projectRoot)
{
    const auto artifactDatabaseFile = projectRoot / "Library" / "ArtifactDB" / "data.mdb";
    // Three INDEPENDENT lookups, deliberately not collapsed: each failure returns nullopt for its
    // own reason and the caller treats a partial stamp as untrustworthy, so folding them would let
    // a half-known state be reported as a whole one.
    if (!NLS::Core::FilesystemQuery::IsRegularFile(artifactDatabaseFile).value)
        return std::nullopt;

    // The stamp now stores DateTime ticks (100ns since 0001-01-01) rather than the platform
    // file_clock's epoch, whose unit is implementation-defined. Both sides only compare a stamp
    // against another from this same function, so the change is safe -- but an old log and a new
    // one will show different numbers for the same instant.
    const NLS::Core::QueryResult<NLS::Time::DateTime> writeTime =
        NLS::Core::FilesystemQuery::LastWriteTime(artifactDatabaseFile);
    if (!writeTime.Ok())
        return std::nullopt;
    const NLS::Core::QueryResult<uint64_t> size =
        NLS::Core::FilesystemQuery::FileSize(artifactDatabaseFile);
    if (!size.Ok())
        return std::nullopt;

    return ArtifactSourcePathIndexStamp {
        writeTime.value.ticks,
        size.value
    };
}

std::optional<std::unordered_map<NLS::Core::AssetId, std::string>>
TryLoadArtifactSourcePathIndexCache(
    const std::filesystem::path& projectRoot,
    const ArtifactSourcePathIndexStamp& expectedStamp)
{
    std::ifstream input(ArtifactSourcePathIndexCachePath(projectRoot), std::ios::binary);
    if (!input.is_open())
        return std::nullopt;

    std::string magic;
    std::getline(input, magic);
    if (magic != kArtifactSourcePathIndexCacheMagic)
        return std::nullopt;

    ArtifactSourcePathIndexStamp storedStamp {};
    input >> storedStamp.writeTime >> storedStamp.size;
    if (!input.good() || storedStamp != expectedStamp)
        return std::nullopt;
    input.ignore((std::numeric_limits<std::streamsize>::max)(), '\n');

    std::unordered_map<NLS::Core::AssetId, std::string> sourcePathByAssetId;
    std::string line;
    while (std::getline(input, line))
    {
        if (line.empty())
            continue;

        const auto separator = line.find('\t');
        if (separator == std::string::npos)
            return std::nullopt;

        const auto guid = NLS::Guid::TryParse(std::string_view(line).substr(0u, separator));
        if (!guid.has_value() || !guid->IsValid())
            return std::nullopt;

        const auto sourcePath = line.substr(separator + 1u);
        if (!sourcePath.empty())
            sourcePathByAssetId.emplace(NLS::Core::AssetId(*guid), sourcePath);
    }

    if (!input.eof())
        return std::nullopt;
    return sourcePathByAssetId;
}

void StoreArtifactSourcePathIndexCache(
    const std::filesystem::path& projectRoot,
    const ArtifactSourcePathIndexStamp& stamp,
    const std::unordered_map<NLS::Core::AssetId, std::string>& sourcePathByAssetId)
{
    const auto cachePath = ArtifactSourcePathIndexCachePath(projectRoot);
    const auto tempPath = cachePath.string() + ".tmp";

    std::error_code error;
    // Result discarded: the write below reports the failure, and `error` is reused for it.
    (void)NLS::Core::GetFileSystem().CreatePath(cachePath.parent_path().string(), nullptr);

    {
        std::ofstream output(tempPath, std::ios::binary | std::ios::trunc);
        if (!output.is_open())
            return;

        output << kArtifactSourcePathIndexCacheMagic << '\n';
        output << stamp.writeTime << ' ' << stamp.size << '\n';
        for (const auto& [assetId, sourcePath] : sourcePathByAssetId)
            output << assetId.ToString() << '\t' << sourcePath << '\n';
    }

    (void)NLS::Core::GetFileSystem().Delete(cachePath.string(), /*recurse=*/false);
    // The result of the commit was not inspected by the caller; only the temp file's cleanup was, so that is all
    // that survives here.
    std::string renameDiagnostics;
    if (!NLS::Core::GetFileSystem().AtomicMove(tempPath, cachePath.string(),
            &renameDiagnostics))
        (void)NLS::Core::GetFileSystem().Delete(tempPath, /*recurse=*/false);
}

ArtifactSourcePathIndexLoadResult LoadArtifactSourcePathIndex(
    const std::filesystem::path& projectRoot,
    const NLS::Engine::RuntimeAssetDatabase* runtimeDatabase = nullptr)
{
    if (runtimeDatabase != nullptr)
    {
        auto fromManifest = BuildArtifactSourcePathIndexFromManifest(runtimeDatabase->GetManifest());
        if (!fromManifest.empty())
            return {std::move(fromManifest), true};
    }

    const auto stamp = GetArtifactDatabaseStamp(projectRoot);
    if (stamp.has_value())
    {
        if (auto cached = TryLoadArtifactSourcePathIndexCache(projectRoot, *stamp))
            return {std::move(*cached), true};
    }

    auto sourcePathByAssetId = BuildUpToDateArtifactSourcePathIndex(projectRoot);
    if (stamp.has_value() && !sourcePathByAssetId.empty())
        StoreArtifactSourcePathIndexCache(projectRoot, *stamp, sourcePathByAssetId);
    return {std::move(sourcePathByAssetId), false};
}

}

namespace
{

constexpr size_t kEditorBackgroundTaskQueueCapacity = 256u;
constexpr size_t kRendererResourceResolutionBindTasksPerFrame = 192u;
constexpr size_t kRendererResourceResolutionInFlightPollTasksPerFrame = 96u;
constexpr size_t kRendererResourceResolutionScheduleTasksPerFrame = 256u;
constexpr auto kRendererResourceResolutionMeshRetryBaseDelay = std::chrono::milliseconds(16);
constexpr auto kRendererResourceResolutionMeshRetryMaxDelay = std::chrono::milliseconds(250);
constexpr auto kRendererResourceResolutionMeshMissingRetryBudget = std::chrono::seconds(5);
constexpr size_t kRendererResourceResolutionMeshMissingMaxRetries = 24u;
constexpr size_t kMaxSharedSceneLoadMeshArtifactLoads = 4096u;
enum class RendererResourceResolutionTaskKind
{
    Mesh,
    Material
};

const char* DragDropOperationStatusLabel(const NLS::Editor::DragDropOperationStatus status)
{
    using NLS::Editor::DragDropOperationStatus;
    switch (status)
    {
    case DragDropOperationStatus::Committed:
        return "committed";
    case DragDropOperationStatus::Failed:
        return "failed";
    case DragDropOperationStatus::Rejected:
        return "rejected";
    default:
        return "unknown";
    }
}

using MeshArtifactLoadState = NLS::Editor::PrefabInstanceMeshArtifactLoadState;

std::chrono::steady_clock::time_point ComputeNextMeshArtifactRetryTime(const size_t retryCount)
{
    const auto multiplier = static_cast<int64_t>(std::min<size_t>(retryCount, 5u));
    const auto scale = static_cast<std::chrono::milliseconds::rep>(1ll << multiplier);
    const auto delay = std::min(
        kRendererResourceResolutionMeshRetryBaseDelay * scale,
        kRendererResourceResolutionMeshRetryMaxDelay);
    return std::chrono::steady_clock::now() + delay;
}

bool MeshArtifactRetryReady(const MeshArtifactLoadState& state)
{
    return state.nextRetryTime == std::chrono::steady_clock::time_point {} ||
        std::chrono::steady_clock::now() >= state.nextRetryTime;
}

bool MeshArtifactRetryBudgetExceeded(const MeshArtifactLoadState& state)
{
    if (state.retryCount >= kRendererResourceResolutionMeshMissingMaxRetries)
        return true;

    return state.firstRetryTime != std::chrono::steady_clock::time_point {} &&
        std::chrono::steady_clock::now() - state.firstRetryTime >=
            kRendererResourceResolutionMeshMissingRetryBudget;
}

void MarkMeshArtifactLoadMissingRetryOrFailed(MeshArtifactLoadState& state)
{
    if (state.firstRetryTime == std::chrono::steady_clock::time_point {})
        state.firstRetryTime = std::chrono::steady_clock::now();

    if (MeshArtifactRetryBudgetExceeded(state))
    {
        state.failed = true;
        state.artifactMissing = false;
        state.nextRetryTime = {};
        return;
    }

    state.failed = false;
    state.artifactMissing = true;
    state.nextRetryTime = ComputeNextMeshArtifactRetryTime(state.retryCount);
    ++state.retryCount;
}

bool MeshArtifactLoadNeedsRetry(const std::shared_ptr<MeshArtifactLoadState>& state)
{
    if (!state)
        return false;

    std::lock_guard lock(state->mutex);
    return state->completed &&
        !state->failed &&
        (state->artifactMissing || !state->accepted) &&
        MeshArtifactRetryReady(*state);
}

struct RendererResourceResolutionTask
{
    RendererResourceResolutionTaskKind kind = RendererResourceResolutionTaskKind::Mesh;
    NLS::Engine::ObjectId sourceObject;
    std::string modelPath;
    NLS::Array<std::string> materialPaths;
    bool materialHintsApplied = false;
    bool failed = false;
    size_t nextMaterialSlot = 0u;
    size_t nextTextureSlot = 0u;
    std::shared_ptr<MeshArtifactLoadState> meshLoad;
};

struct RendererResourceLiveObjectIndex
{
    const NLS::Editor::PrefabInstanceRecord* instance = nullptr;
    size_t mappingCount = 0u;
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*> objectsBySourceId;
};

struct RendererResourceResolutionState
{
    std::string ownerToken;
    NLS::Editor::ImportJobId job;
    NLS::Engine::Scene* scene = nullptr;
    NLS::Core::AssetId prefabAssetId;
    std::string prefabSubAssetKey;
    std::deque<RendererResourceResolutionTask> remainingTasks;
    std::deque<RendererResourceResolutionTask> inFlightTasks;
    std::unordered_map<std::string, std::shared_ptr<MeshArtifactLoadState>> meshLoadsByPath;
    std::unordered_set<std::string> materialLoadsByPath;
    std::unordered_set<std::string> textureLoadsByPath;
    std::vector<std::string> materialPrewarmPaths;
    size_t nextMaterialPrewarmPath = 0u;
    std::mutex asyncLoadsMutex;
    mutable std::mutex lifecycleMutex;
    std::atomic_bool cancelled = false;
    bool failed = false;
    ListenerID destroyedListener = InvalidListenerID;
    NLS::Editor::EditorActions::SceneMutationToken sceneToken;
    NLS::Engine::GameObject* instanceRoot = nullptr;
    RendererResourceLiveObjectIndex liveObjects;
    std::shared_ptr<struct RendererResourceResolutionStats> stats;
    size_t completedTasks = 0u;
    size_t totalTasks = 0u;
    std::chrono::steady_clock::time_point lastResidentLiveResourcePublishAttempt;
    bool rootRenderingSuppressedUntilRendererResourcesReady = false;
    bool keepRootRenderingSuppressedOnFailure = false;
    bool allowProgressiveRevealBeforeAllResourcesReady = false;
    bool shareSceneLoadFrameBudget = false;
    bool shareMeshArtifactLoads = false;
    bool prioritizeMeshArtifactLoadsUntilSaturated = false;
    NLS::Editor::PrefabRendererResourceStreamingBudget streamingBudget =
        NLS::Editor::GetSceneLoadPrefabRendererResourceStreamingBudget();
    bool renderContentChangedThisStep = false;
    std::atomic_bool completed = false;
    std::atomic_size_t revealedObjectCount = 0u;
    // A startup fail-open leaves the resource resolver alive so it can finish
    // in the background, but it must no longer block unrelated thumbnail work.
    std::atomic_bool degradedOpen = false;
    bool lastSceneLoadFrameBudgetExpiredAtEntry = false;
    std::chrono::steady_clock::time_point lastSceneLoadDiagnosticLogTime {};
    std::chrono::steady_clock::time_point lastLiveResourceReadyCheckTime {};
    std::chrono::steady_clock::time_point lastProgressReportTime {};
    size_t lastProgressReportCompletedTasks = static_cast<size_t>(-1);
    std::chrono::steady_clock::time_point lastCachedRendererBindCheckTime {};
    size_t lastSceneLoadDiagnosticCompletedTasks = 0u;
    size_t lastSceneLoadDiagnosticRevealedObjects = 0u;
    std::string lastMeshBindPendingPath;
    std::string lastMeshBindPendingReason;
};

struct RendererResourceResolutionDiagnosticSnapshot
{
    size_t remainingMeshTasks = 0u;
    size_t remainingMaterialTasks = 0u;
    size_t inFlightMeshTasks = 0u;
    size_t inFlightMaterialTasks = 0u;
    size_t meshLoadsPending = 0u;
    size_t meshLoadsCompleted = 0u;
    size_t meshLoadsMissing = 0u;
    size_t meshLoadsFailed = 0u;
    size_t meshLoadsRejected = 0u;
    size_t meshLoadsSkipped = 0u;
    size_t revealedObjectCount = 0u;
    size_t trackedMaterialPathCount = 0u;
    size_t trackedTexturePathCount = 0u;
    NLS::Core::AsyncArtifactRequestDiagnostics materialRequests;
    NLS::Core::AsyncArtifactRequestDiagnostics textureRequests;
    std::string inFlightMeshStateSummary;
    std::string lastMeshBindPendingPath;
    std::string lastMeshBindPendingReason;
};

bool StartMeshArtifactLoad(
    NLS::Editor::EditorActions& actions,
    RendererResourceResolutionTask& task,
    RendererResourceResolutionState& resolutionState);

size_t CountTrackedRendererResourcePaths(
    RendererResourceResolutionState& state,
    bool textures);

void AccumulateRendererResourceResolutionTaskDiagnostics(
    RendererResourceResolutionDiagnosticSnapshot& diagnostics,
    const RendererResourceResolutionTask& task,
    const bool inFlight)
{
    if (task.kind == RendererResourceResolutionTaskKind::Mesh)
    {
        if (inFlight)
            ++diagnostics.inFlightMeshTasks;
        else
            ++diagnostics.remainingMeshTasks;
        return;
    }

    if (inFlight)
        ++diagnostics.inFlightMaterialTasks;
    else
        ++diagnostics.remainingMaterialTasks;
}

RendererResourceResolutionDiagnosticSnapshot BuildRendererResourceResolutionDiagnosticSnapshot(
    RendererResourceResolutionState& state)
{
    RendererResourceResolutionDiagnosticSnapshot diagnostics;
    diagnostics.revealedObjectCount = state.revealedObjectCount.load(std::memory_order_acquire);
    diagnostics.trackedMaterialPathCount = CountTrackedRendererResourcePaths(state, false);
    diagnostics.trackedTexturePathCount = CountTrackedRendererResourcePaths(state, true);
    for (const auto& task : state.remainingTasks)
        AccumulateRendererResourceResolutionTaskDiagnostics(diagnostics, task, false);
    for (const auto& task : state.inFlightTasks)
        AccumulateRendererResourceResolutionTaskDiagnostics(diagnostics, task, true);

    size_t summarizedMeshTasks = 0u;
    std::ostringstream meshStates;
    for (const auto& task : state.inFlightTasks)
    {
        if (task.kind != RendererResourceResolutionTaskKind::Mesh ||
            summarizedMeshTasks >= 8u)
        {
            continue;
        }
        if (summarizedMeshTasks != 0u)
            meshStates << ';';
        meshStates << task.modelPath << "{";
        if (!task.meshLoad)
        {
            meshStates << "load=null}";
            ++summarizedMeshTasks;
            continue;
        }
        std::lock_guard meshLoadLock(task.meshLoad->mutex);
        meshStates
            << "accepted=" << (task.meshLoad->accepted ? 1 : 0)
            << ",completed=" << (task.meshLoad->completed ? 1 : 0)
            << ",missing=" << (task.meshLoad->artifactMissing ? 1 : 0)
            << ",failed=" << (task.meshLoad->failed ? 1 : 0)
            << ",data=" << (task.meshLoad->data != nullptr ? 1 : 0)
            << ",transient=" << (task.meshLoad->transientMesh != nullptr ? 1 : 0)
            << ",retry=" << task.meshLoad->retryCount
            << '}';
        ++summarizedMeshTasks;
    }
    diagnostics.inFlightMeshStateSummary = meshStates.str();
    diagnostics.lastMeshBindPendingPath = state.lastMeshBindPendingPath;
    diagnostics.lastMeshBindPendingReason = state.lastMeshBindPendingReason;

    std::unique_lock loadsLock(state.asyncLoadsMutex, std::try_to_lock);
    if (!loadsLock.owns_lock())
    {
        ++diagnostics.meshLoadsSkipped;
    }
    else
    {
        for (const auto& entry : state.meshLoadsByPath)
        {
            const auto& meshLoad = entry.second;
            if (!meshLoad)
                continue;

            std::unique_lock meshLoadLock(meshLoad->mutex, std::try_to_lock);
            if (!meshLoadLock.owns_lock())
            {
                ++diagnostics.meshLoadsSkipped;
                continue;
            }
            if (!meshLoad->completed)
                ++diagnostics.meshLoadsPending;
            else
                ++diagnostics.meshLoadsCompleted;
            if (meshLoad->artifactMissing)
                ++diagnostics.meshLoadsMissing;
            if (meshLoad->failed)
                ++diagnostics.meshLoadsFailed;
            if (!meshLoad->accepted)
                ++diagnostics.meshLoadsRejected;
        }
    }

    if (NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>())
    {
        diagnostics.materialRequests =
            NLS::Core::MaterialManager::GetAsyncArtifactRequestDiagnostics();
    }
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
    {
        diagnostics.textureRequests =
            NLS::Core::TextureManager::GetAsyncArtifactRequestDiagnostics();
    }

    return diagnostics;
}

RendererResourceResolutionDiagnosticSnapshot BuildRendererResourceResolutionProgressDiagnosticSnapshot(
    RendererResourceResolutionState& state)
{
    RendererResourceResolutionDiagnosticSnapshot diagnostics;
    diagnostics.revealedObjectCount = state.revealedObjectCount.load(std::memory_order_acquire);
    diagnostics.trackedMaterialPathCount = CountTrackedRendererResourcePaths(state, false);
    diagnostics.trackedTexturePathCount = CountTrackedRendererResourcePaths(state, true);
    for (const auto& task : state.remainingTasks)
        AccumulateRendererResourceResolutionTaskDiagnostics(diagnostics, task, false);
    for (const auto& task : state.inFlightTasks)
        AccumulateRendererResourceResolutionTaskDiagnostics(diagnostics, task, true);
    return diagnostics;
}

void AppendAsyncArtifactRequestDiagnostics(
    std::ostringstream& message,
    const char* label,
    const NLS::Core::AsyncArtifactRequestDiagnostics& diagnostics)
{
    message
        << ' ' << label << "Requests="
        << diagnostics.totalRequests
        << " active=" << diagnostics.activeRequests
        << " ready=" << diagnostics.readyRequests
        << " queued=" << diagnostics.queuedRequests
        << " failed=" << diagnostics.failedRequests
        << " maxActive=" << diagnostics.maxActiveRequests;
}

void LogSceneLoadRendererResourceResolutionDiagnostics(
    RendererResourceResolutionState& state,
    const char* reason)
{
    NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::Diagnostics");
    if (!state.shareSceneLoadFrameBudget)
        return;

    const std::string_view reasonView(reason);
    const bool isProgress = reasonView == "progress";
    bool stalledProgressNeedsFullDiagnostics = false;
    bool needsFullDiagnostics = reasonView == "failed";
    const auto now = std::chrono::steady_clock::now();
    const auto completedTasks = state.completedTasks;
    const auto revealedObjects = state.revealedObjectCount.load(std::memory_order_acquire);
    if (isProgress && state.lastSceneLoadDiagnosticLogTime != std::chrono::steady_clock::time_point {})
    {
        const auto elapsedSinceLastLog = now - state.lastSceneLoadDiagnosticLogTime;
        if (elapsedSinceLastLog < std::chrono::seconds(1))
            return;
        const bool madeVisibleProgress =
            completedTasks != state.lastSceneLoadDiagnosticCompletedTasks ||
            revealedObjects != state.lastSceneLoadDiagnosticRevealedObjects;
        if (!madeVisibleProgress && elapsedSinceLastLog < std::chrono::seconds(5))
            return;
        stalledProgressNeedsFullDiagnostics = !madeVisibleProgress;
        needsFullDiagnostics = needsFullDiagnostics || stalledProgressNeedsFullDiagnostics;
    }
    std::unique_lock stateLock(state.lifecycleMutex, std::try_to_lock);
    if (!stateLock.owns_lock())
    {
        if (!isProgress)
        {
            NLS_LOG_INFO(
                std::string("[SceneLoadRendererResourceResolution] ") +
                reason +
                " diagnosticSkipped=stateLockBusy");
        }
        return;
    }
    state.lastSceneLoadDiagnosticLogTime = now;
    state.lastSceneLoadDiagnosticCompletedTasks = state.completedTasks;
    state.lastSceneLoadDiagnosticRevealedObjects = state.revealedObjectCount.load(std::memory_order_acquire);

    const auto diagnostics = needsFullDiagnostics
        ? BuildRendererResourceResolutionDiagnosticSnapshot(state)
        : BuildRendererResourceResolutionProgressDiagnosticSnapshot(state);
    std::ostringstream message;
    message
        << "[SceneLoadRendererResourceResolution] " << reason
        << " completed=" << state.completedTasks << "/" << state.totalTasks
        << " remainingMesh=" << diagnostics.remainingMeshTasks
        << " remainingMaterial=" << diagnostics.remainingMaterialTasks
        << " inFlightMesh=" << diagnostics.inFlightMeshTasks
        << " inFlightMaterial=" << diagnostics.inFlightMaterialTasks
        << " revealed=" << diagnostics.revealedObjectCount;
    if (!needsFullDiagnostics)
    {
        message << " meshLoadDiagnostics=deferred asyncDiagnostics=deferred";
    }
    else
    {
        message
            << " meshLoadsPending=" << diagnostics.meshLoadsPending
            << " meshLoadsCompleted=" << diagnostics.meshLoadsCompleted
            << " meshLoadsMissing=" << diagnostics.meshLoadsMissing
            << " meshLoadsFailed=" << diagnostics.meshLoadsFailed
            << " meshLoadsRejected=" << diagnostics.meshLoadsRejected
            << " meshLoadsSkipped=" << diagnostics.meshLoadsSkipped;
        if (!diagnostics.inFlightMeshStateSummary.empty())
            message << " inFlightMeshStates=" << diagnostics.inFlightMeshStateSummary;
        if (!diagnostics.lastMeshBindPendingReason.empty())
        {
            message << " lastMeshBindPending=" << diagnostics.lastMeshBindPendingReason;
            if (!diagnostics.lastMeshBindPendingPath.empty())
                message << "(" << diagnostics.lastMeshBindPendingPath << ")";
        }
        message << " budgetExpiredAtEntry="
            << (state.lastSceneLoadFrameBudgetExpiredAtEntry ? 1 : 0);
        message << " trackedMaterialPaths="
            << diagnostics.trackedMaterialPathCount
            << " trackedTexturePaths="
            << diagnostics.trackedTexturePathCount;
        AppendAsyncArtifactRequestDiagnostics(message, "globalMaterial", diagnostics.materialRequests);
        AppendAsyncArtifactRequestDiagnostics(message, "globalTexture", diagnostics.textureRequests);
    }
    NLS_LOG_INFO(message.str());
}

size_t CountInFlightMeshRendererResourceTasks(const RendererResourceResolutionState& state)
{
    return static_cast<size_t>(std::count_if(
        state.inFlightTasks.begin(),
        state.inFlightTasks.end(),
        [](const RendererResourceResolutionTask& task)
        {
            return task.kind == RendererResourceResolutionTaskKind::Mesh;
        }));
}

void PrepareMeshArtifactLoadRetry(
    RendererResourceResolutionTask& task,
    RendererResourceResolutionState& resolutionState)
{
    if (!task.meshLoad)
        return;

    std::lock_guard loadsLock(resolutionState.asyncLoadsMutex);
    const auto found = resolutionState.meshLoadsByPath.find(task.modelPath);
    if (found != resolutionState.meshLoadsByPath.end() && found->second == task.meshLoad)
        resolutionState.meshLoadsByPath.erase(found);
}

struct RendererResourceResolutionStats
{
    size_t scheduledMeshTasks = 0u;
    size_t boundMeshTasks = 0u;
    size_t failedMeshTasks = 0u;
    size_t scheduledMaterialTasks = 0u;
    size_t completedMaterialTasks = 0u;
    size_t boundMaterialSlots = 0u;
    size_t unresolvedMaterialSlots = 0u;
    size_t failedMaterialSlots = 0u;
    size_t prewarmedMaterialPaths = 0u;
    size_t prewarmedTexturePaths = 0u;
    size_t gpuUploadBinds = 0u;
    size_t gpuUploadBytes = 0u;
    size_t gpuUploadBudgetExhaustedSteps = 0u;
    size_t gpuUploadBatches = 0u;
    size_t gpuBatchedBuffers = 0u;
    uint64_t meshBindMicros = 0u;
    uint64_t materialBindMicros = 0u;
    uint64_t preBindMicros = 0u;
};

struct RendererResourceResolutionTextureReadinessSnapshot
{
    size_t textureSlots = 0u;
    size_t loadedTextureSlots = 0u;
    size_t normalTextureSlots = 0u;
    size_t loadedNormalTextureSlots = 0u;
};

std::mutex g_rendererResourceResolutionStatesMutex;
std::vector<std::weak_ptr<RendererResourceResolutionState>> g_rendererResourceResolutionStates;
std::mutex g_sceneLoadRendererResourceBudgetMutex;
std::chrono::steady_clock::time_point g_sceneLoadRendererResourceBudgetFrameStart {};
std::mutex g_sharedSceneLoadMeshLoadsMutex;
std::unordered_map<std::string, std::weak_ptr<MeshArtifactLoadState>> g_sharedSceneLoadMeshLoadsByPath;

void BeginSceneLoadRendererResourceBudgetFrame()
{
    std::lock_guard lock(g_sceneLoadRendererResourceBudgetMutex);
    g_sceneLoadRendererResourceBudgetFrameStart = {};
}

bool SceneLoadRendererResourceFrameBudgetExpired(
    const NLS::Editor::PrefabRendererResourceStreamingBudget& budget)
{
    std::lock_guard lock(g_sceneLoadRendererResourceBudgetMutex);
    if (g_sceneLoadRendererResourceBudgetFrameStart == std::chrono::steady_clock::time_point {})
        g_sceneLoadRendererResourceBudgetFrameStart = std::chrono::steady_clock::now();
    return std::chrono::steady_clock::now() - g_sceneLoadRendererResourceBudgetFrameStart >= budget.frameBudget;
}

std::shared_ptr<MeshArtifactLoadState> FindSharedSceneLoadMeshArtifactLoad(const std::string& pathKey)
{
    if (pathKey.empty())
        return {};

    std::lock_guard lock(g_sharedSceneLoadMeshLoadsMutex);
    const auto found = g_sharedSceneLoadMeshLoadsByPath.find(pathKey);
    if (found == g_sharedSceneLoadMeshLoadsByPath.end())
        return {};

    auto shared = found->second.lock();
    if (!shared)
        g_sharedSceneLoadMeshLoadsByPath.erase(found);
    return shared;
}

bool SharedSceneLoadMeshArtifactLoadCapacityAvailable(const size_t maxInflightLoads)
{
    if (maxInflightLoads == 0u)
        return false;

    std::vector<std::shared_ptr<MeshArtifactLoadState>> liveLoads;
    {
        std::lock_guard lock(g_sharedSceneLoadMeshLoadsMutex);
        // The table includes expired and completed entries, so its size is an upper bound.
        if (g_sharedSceneLoadMeshLoadsByPath.size() < maxInflightLoads)
            return true;
        liveLoads.reserve(g_sharedSceneLoadMeshLoadsByPath.size());
        for (auto iterator = g_sharedSceneLoadMeshLoadsByPath.begin();
            iterator != g_sharedSceneLoadMeshLoadsByPath.end();)
        {
            if (auto shared = iterator->second.lock())
            {
                liveLoads.push_back(std::move(shared));
                ++iterator;
            }
            else
            {
                iterator = g_sharedSceneLoadMeshLoadsByPath.erase(iterator);
            }
        }
    }

    size_t inflightLoads = 0u;
    for (const auto& load : liveLoads)
    {
        std::lock_guard lock(load->mutex);
        if (!load->completed)
            ++inflightLoads;
        if (!NLS::Editor::CanStartSceneLoadSharedMeshArtifactLoad(inflightLoads, maxInflightLoads))
            return false;
    }
    return true;
}

void RegisterSharedSceneLoadMeshArtifactLoad(
    const std::string& pathKey,
    const std::shared_ptr<MeshArtifactLoadState>& state)
{
    if (pathKey.empty() || !state)
        return;

    auto pruneExpired = []
    {
        for (auto iterator = g_sharedSceneLoadMeshLoadsByPath.begin();
            iterator != g_sharedSceneLoadMeshLoadsByPath.end();)
        {
            if (iterator->second.expired())
                iterator = g_sharedSceneLoadMeshLoadsByPath.erase(iterator);
            else
                ++iterator;
        }
    };
    auto pruneCompleted = []
    {
        for (auto iterator = g_sharedSceneLoadMeshLoadsByPath.begin();
            iterator != g_sharedSceneLoadMeshLoadsByPath.end();)
        {
            auto shared = iterator->second.lock();
            if (!shared)
            {
                iterator = g_sharedSceneLoadMeshLoadsByPath.erase(iterator);
                continue;
            }

            bool completed = false;
            {
                std::lock_guard stateLock(shared->mutex);
                completed = shared->completed;
            }
            if (NLS::Editor::CanEvictSceneLoadSharedMeshArtifactLoad(completed))
                iterator = g_sharedSceneLoadMeshLoadsByPath.erase(iterator);
            else
                ++iterator;
        }
    };

    std::lock_guard lock(g_sharedSceneLoadMeshLoadsMutex);
    if (g_sharedSceneLoadMeshLoadsByPath.size() >= kMaxSharedSceneLoadMeshArtifactLoads)
        pruneExpired();
    if (g_sharedSceneLoadMeshLoadsByPath.size() >= kMaxSharedSceneLoadMeshArtifactLoads)
        pruneCompleted();
    if (g_sharedSceneLoadMeshLoadsByPath.size() >= kMaxSharedSceneLoadMeshArtifactLoads)
        return;
    g_sharedSceneLoadMeshLoadsByPath[pathKey] = state;
}

struct RendererResourceInstanceStats
{
    size_t meshRenderers = 0u;
    size_t boundMeshes = 0u;
    size_t materialSlotRenderers = 0u;
    size_t boundMaterialSlotRenderers = 0u;
};

    void CancelRendererResourceMeshLoads(
        RendererResourceResolutionState& state,
        const bool includeSharedSceneLoadMeshLoads = false)
    {
        std::lock_guard lock(state.asyncLoadsMutex);
        for (auto& entry : state.meshLoadsByPath)
        {
            if (entry.second &&
                entry.second->cancelled &&
                (includeSharedSceneLoadMeshLoads || !entry.second->sharedAcrossSceneLoad))
            {
                entry.second->cancelled->store(true, std::memory_order_release);
            }
        }
    }

void CancelRendererResourceMaterialAndTextureInterests(RendererResourceResolutionState& state)
{
    std::unordered_set<std::string> materialLoads;
    std::unordered_set<std::string> textureLoads;
    {
        std::lock_guard lock(state.asyncLoadsMutex);
        materialLoads = std::move(state.materialLoadsByPath);
        textureLoads = std::move(state.textureLoadsByPath);
        state.materialLoadsByPath.clear();
        state.textureLoadsByPath.clear();
    }

    if (NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>())
    {
        auto& materialManager = NLS_SERVICE(NLS::Core::MaterialManager);
        for (const auto& path : materialLoads)
            materialManager.CancelAsyncArtifact(path, false);
    }
    if (NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
    {
        auto& textureManager = NLS_SERVICE(NLS::Core::TextureManager);
        for (const auto& path : textureLoads)
            textureManager.CancelAsyncArtifact(path, false);
    }
}

void AcquireRendererResourceOwner(
    const std::string& ownerToken,
    const ResourceLifetimeResourceType type,
    const std::string& path)
{
    if (ownerToken.empty() || path.empty() ||
        !NLS::Core::ServiceLocator::Contains<ResourceLifetimeRegistry>())
    {
        return;
    }

    NLS_SERVICE(ResourceLifetimeRegistry).Acquire(
        NLS::Core::ResourceLifetimeAcquireRequest {
            ownerToken,
            type,
            path,
            0u,
            ResourceLifetimeOwnerKind::SceneInstance });
}

void AcquirePrefabInstanceResourceOwners(
    const std::string& ownerToken,
    const NLS::Engine::PrefabArtifact& prefab)
{
    if (!NLS::Core::ServiceLocator::Contains<ResourceLifetimeRegistry>())
        return;

    NLS::Editor::AcquirePrefabResolvedAssetResourceOwners(
        NLS_SERVICE(ResourceLifetimeRegistry),
        ownerToken,
        prefab.resolvedAssets);
}

void ReleasePrefabInstanceResourceOwnersFromLocatedRegistry(const std::string& ownerToken)
{
    if (!NLS::Core::ServiceLocator::Contains<ResourceLifetimeRegistry>())
    {
        return;
    }

    NLS::Editor::ReleasePrefabInstanceResourceOwners(
        NLS_SERVICE(ResourceLifetimeRegistry),
        ownerToken);
}

void CancelPreviewResourceHandoff(NLS::Editor::PrefabInstancePreviewResourceHandoff& handoff)
{
    for (auto& entry : handoff.prewarm.meshLoadsByPath)
    {
        if (entry.second && entry.second->cancelled)
            entry.second->cancelled->store(true, std::memory_order_release);
    }
    handoff.prewarm.meshLoadsByPath.clear();

    if (NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>())
    {
        auto& materialManager = NLS_SERVICE(NLS::Core::MaterialManager);
        for (const auto& path : handoff.prewarm.materialLoadsByPath)
            materialManager.CancelAsyncArtifact(path);
    }
    handoff.prewarm.materialLoadsByPath.clear();

    if (NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
    {
        auto& textureManager = NLS_SERVICE(NLS::Core::TextureManager);
        for (const auto& path : handoff.prewarm.textureLoadsByPath)
            textureManager.CancelAsyncArtifact(path);
    }
    handoff.prewarm.textureLoadsByPath.clear();
    handoff.prewarm.prewarmedResources.clear();
    if (NLS::Core::ServiceLocator::Contains<ResourceLifetimeRegistry>())
    {
        NLS_SERVICE(ResourceLifetimeRegistry)
            .ReleaseOwner(handoff.prewarm.ownerToken);
    }
    handoff.prewarm.ownerToken.clear();
}

void PromotePreviewResourceHandoffForCommit(
    const NLS::Editor::PrefabInstancePreviewResourceHandoff& handoff)
{
    for (const auto& entry : handoff.prewarm.meshLoadsByPath)
    {
        if (entry.second && entry.second->cancelled)
            entry.second->cancelled->store(false, std::memory_order_release);
    }

    if (NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>())
    {
        auto& materialManager = NLS_SERVICE(NLS::Core::MaterialManager);
        for (const auto& path : handoff.prewarm.materialLoadsByPath)
            materialManager.RequestAsyncArtifact(path, false);
    }

    if (NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
    {
        auto& textureManager = NLS_SERVICE(NLS::Core::TextureManager);
        for (const auto& path : handoff.prewarm.textureLoadsByPath)
            textureManager.RequestAsyncArtifact(path, false);
    }
}

}

void NLS::Editor::PromotePrefabInstancePreviewResourceHandoffForCommit(
    const NLS::Editor::PrefabInstancePreviewResourceHandoff& handoff)
{
    PromotePreviewResourceHandoffForCommit(handoff);
}

namespace
{

class PreviewResourceHandoffCancelGuard
{
public:
    explicit PreviewResourceHandoffCancelGuard(NLS::Editor::PrefabInstancePreviewResourceHandoff& handoff)
        : m_handoff(&handoff)
    {
    }

    PreviewResourceHandoffCancelGuard(const PreviewResourceHandoffCancelGuard&) = delete;
    PreviewResourceHandoffCancelGuard& operator=(const PreviewResourceHandoffCancelGuard&) = delete;

    ~PreviewResourceHandoffCancelGuard()
    {
        if (m_armed && m_handoff)
            CancelPreviewResourceHandoff(*m_handoff);
    }

    void Disarm()
    {
        m_armed = false;
    }

private:
    NLS::Editor::PrefabInstancePreviewResourceHandoff* m_handoff = nullptr;
    bool m_armed = true;
};

void RegisterRendererResourceResolutionState(const std::shared_ptr<RendererResourceResolutionState>& state)
{
    std::lock_guard lock(g_rendererResourceResolutionStatesMutex);
    g_rendererResourceResolutionStates.erase(
        std::remove_if(
            g_rendererResourceResolutionStates.begin(),
            g_rendererResourceResolutionStates.end(),
            [](const auto& candidate)
            {
                return candidate.expired();
            }),
        g_rendererResourceResolutionStates.end());
    g_rendererResourceResolutionStates.push_back(state);
}

void RefreshPrefabPendingResourcePresentation(
    NLS::Editor::EditorActions& actions,
    const NLS::Core::AssetId prefabAssetId)
{
    if (!prefabAssetId.IsValid())
        return;

    auto& registry = actions.GetContext().prefabInstanceRegistry;
    registry.ClearInstancePendingResourcesForPrefab(prefabAssetId);
    {
        std::lock_guard lock(g_rendererResourceResolutionStatesMutex);
        g_rendererResourceResolutionStates.erase(
            std::remove_if(
                g_rendererResourceResolutionStates.begin(),
                g_rendererResourceResolutionStates.end(),
                [](const auto& candidate)
                {
                    return candidate.expired();
                }),
            g_rendererResourceResolutionStates.end());

        for (const auto& weakState : g_rendererResourceResolutionStates)
        {
            auto state = weakState.lock();
            if (!state ||
                state->prefabAssetId != prefabAssetId ||
                state->cancelled.load(std::memory_order_acquire) ||
                state->completed.load(std::memory_order_acquire))
            {
                continue;
            }

            auto* root = state->instanceRoot;
            if (root && root->IsAlive())
                registry.MarkInstancePendingResources(*root, true);
        }
    }
}

bool ResolutionStateReferencesObject(
    const RendererResourceResolutionState& state,
    const NLS::Engine::GameObject& object)
{
    std::lock_guard lock(state.lifecycleMutex);
    if (const auto* root = state.instanceRoot)
    {
        if (root == &object || root->IsDescendantOf(&object) || object.IsDescendantOf(root))
            return true;
    }

    for (const auto& mapping : state.liveObjects.objectsBySourceId)
    {
        const auto* liveObject = mapping.second;
        if (liveObject == nullptr)
            continue;
        if (liveObject == &object || liveObject->IsDescendantOf(&object) || object.IsDescendantOf(liveObject))
            return true;
    }
    return false;
}

void CancelRendererResourceResolutionForMarkedObject(const NLS::Engine::GameObject& object)
{
    std::lock_guard lock(g_rendererResourceResolutionStatesMutex);
    g_rendererResourceResolutionStates.erase(
        std::remove_if(
            g_rendererResourceResolutionStates.begin(),
            g_rendererResourceResolutionStates.end(),
            [](const auto& candidate)
            {
                return candidate.expired();
            }),
        g_rendererResourceResolutionStates.end());

    for (auto& weakState : g_rendererResourceResolutionStates)
    {
        auto state = weakState.lock();
        if (!state || state->cancelled.load(std::memory_order_acquire) || !ResolutionStateReferencesObject(*state, object))
            continue;

        state->cancelled.store(true, std::memory_order_release);
        CancelRendererResourceMeshLoads(*state);
        CancelRendererResourceMaterialAndTextureInterests(*state);
    }
}

std::string ToGenericPath(const std::filesystem::path& path)
{
    return path.lexically_normal().generic_string();
}

std::filesystem::path ProjectRootFromAssetsPath(const std::string& projectAssetsPath)
{
    auto assetsPath = std::filesystem::path(projectAssetsPath).lexically_normal();
    while (!assetsPath.empty() && !assetsPath.has_filename())
        assetsPath = assetsPath.parent_path();
    return assetsPath.parent_path();
}

std::string BuildPrefabResourcePathFromPayload(
    const NLS::Editor::EditorAssetDragPayload& payload)
{
    auto path = NLS::Editor::GetEditorAssetDragPayloadPath(payload);
    const auto subAssetKey = NLS::Editor::GetEditorAssetDragPayloadSubAssetKey(payload);
    if (!path.empty() && !subAssetKey.empty())
        path += "#" + subAssetKey;
    return path;
}

bool ImportCopiedAssetThroughDatabase(
    const std::string& projectAssetsPath,
    const std::string& destination)
{
    const auto projectRoot = ProjectRootFromAssetsPath(projectAssetsPath);
    auto assetPath = std::filesystem::path(destination).lexically_relative(projectRoot);
    if (assetPath.empty() || assetPath.is_absolute())
        return true;

    for (const auto& part : assetPath)
    {
        if (part == "..")
            return true;
    }

    auto& tracker = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().GetContext().importProgressTracker;
    const auto normalizedAssetPath = ToGenericPath(assetPath);
    auto& actions = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>();
    auto residentPrefabPreviewRegistry = actions.GetContext().residentPrefabPreviewRegistry;
    const bool accepted = actions.TrackBackgroundTask(
        [projectRoot,
         normalizedAssetPath,
         residentPrefabPreviewRegistry = std::move(residentPrefabPreviewRegistry),
         &tracker]
        {
            const auto databaseRoots = NLS::Editor::MakeProjectEditorAssetRoots(projectRoot);
            NLS::Editor::AssetDatabase::SetResidentPrefabPreviewRegistry(residentPrefabPreviewRegistry, databaseRoots);
            NLS::Editor::AssetPreimportScheduler scheduler;
            scheduler.Run(
                databaseRoots,
                tracker,
                {NLS::Editor::AssetPreimportReason::AssetCopiedOrMoved,
                 {std::filesystem::path(normalizedAssetPath)}});
        });
    if (!accepted)
        NLS_LOG_WARNING("Asset database import task was dropped because the editor background queue is saturated or stopping: " + normalizedAssetPath);
    return true;
}

bool RewriteTextAssetPreservingMeta(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    const std::filesystem::path& projectRoot,
    const std::string& assetPath,
    const std::string& contents)
{
    auto relativePath = std::filesystem::path(assetPath).lexically_normal();
    if (relativePath.empty() || relativePath.is_absolute())
        return false;

    for (const auto& part : relativePath)
    {
        if (part == "..")
            return false;
    }

    auto absolutePath = (projectRoot / relativePath).lexically_normal();
    const auto containedPath = absolutePath.lexically_relative(projectRoot.lexically_normal());
    if (containedPath.empty() || containedPath.is_absolute())
        return false;

    for (const auto& part : containedPath)
    {
        if (part == "..")
            return false;
    }

    std::error_code error;
std::string directoryDiagnostics;
    if (!absolutePath.parent_path().empty() && !NLS::Core::GetFileSystem().CreatePath(absolutePath.parent_path().string(), &directoryDiagnostics))

        return false;

    std::ofstream output(absolutePath, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;

    output << contents;
    output.close();
    return output && NLS::Editor::AssetDatabase::ImportAsset(ToGenericPath(relativePath), databaseRoots);
}

NLS::Render::Material* GetOrCreateEditorDefaultMaterial(NLS::Editor::Context& context)
{
    if (!context.editorResources)
        return nullptr;

    auto* shader = context.editorResources->GetLoadedShader("DebugLitColor");
    if (!shader)
        return nullptr;

    static NLS::Render::Material fallback;
    if (fallback.GetShader() != shader)
    {
        fallback.SetShader(shader);
        fallback.path = ":Editor/GeneratedModelFallbackMaterial";
        fallback.Set<Maths::Vector4>("u_Diffuse", { 0.86f, 0.88f, 0.92f, 1.0f });
        fallback.SetBackfaceCulling(false);
        fallback.SetFrontfaceCulling(false);
        fallback.SetDepthTest(true);
        fallback.SetDepthWriting(true);
        fallback.SetColorWriting(true);
    }
    return &fallback;
}

std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*> BuildPrefabInstanceObjectIndex(
    const NLS::Editor::PrefabInstanceRecord& instance)
{
    std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*> objectsBySourceId;
    objectsBySourceId.reserve(instance.sourceByInstanceObject.size());
    for (const auto& mapping : instance.sourceByInstanceObject)
        objectsBySourceId.emplace(mapping.second, const_cast<NLS::Engine::GameObject*>(mapping.first));
    return objectsBySourceId;
}

RendererResourceLiveObjectIndex BuildRendererResourceLiveObjectIndex(
    const NLS::Editor::PrefabInstanceRecord& instance)
{
    RendererResourceLiveObjectIndex index;
    index.instance = &instance;
    index.mappingCount = instance.sourceByInstanceObject.size();
    index.objectsBySourceId = BuildPrefabInstanceObjectIndex(instance);
    return index;
}

bool IsObjectInSceneHierarchy(
    const NLS::Engine::Scene& scene,
    const NLS::Engine::GameObject& object)
{
    for (const auto* root : scene.GetGameObjects())
    {
        if (!root || !root->IsAlive())
            continue;

        if (root == &object || object.IsDescendantOf(root))
            return true;
    }
    return false;
}

std::optional<NLS::Engine::PrefabArtifact> TryLoadPrefabArtifactForRendererResourceResolution(
    const NLS::Editor::Context& context,
    const NLS::Editor::PrefabInstanceRecord& instance)
{
    if (!instance.prefabAssetId.IsValid())
        return std::nullopt;

    const auto projectRoot = ProjectRootFromAssetsPath(context.projectAssetsPath);
    const auto databaseRoots = NLS::Editor::MakeProjectEditorAssetRoots(projectRoot);
    if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots))
        return std::nullopt;

    const auto assetPath = NLS::Editor::AssetDatabase::GUIDToAssetPath(instance.prefabAssetId.ToString(), databaseRoots);
    if (assetPath.empty())
        return std::nullopt;

    return NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(assetPath, instance.prefabSubAssetKey, databaseRoots);
}

NLS::Engine::Scene* ResolveGameObjectCreationScene(
    NLS::Editor::Context& m_context,
    const NLS::Engine::GameObject* parent)
{
    if (parent)
    {
        if (m_context.activePrefabStage.has_value() &&
            m_context.activePrefabStage->editable &&
            m_context.activePrefabStage->stageScene &&
            IsObjectInSceneHierarchy(*m_context.activePrefabStage->stageScene, *parent))
        {
            return m_context.activePrefabStage->stageScene.get();
        }

        auto* currentScene = m_context.sceneManager.GetCurrentScene();
        if (currentScene && IsObjectInSceneHierarchy(*currentScene, *parent))
            return currentScene;

        return nullptr;
    }

    if (m_context.activePrefabStage.has_value() && m_context.activePrefabStage->stageScene)
    {
        if (!m_context.activePrefabStage->editable)
            return nullptr;
        return m_context.activePrefabStage->stageScene.get();
    }

    return m_context.sceneManager.GetCurrentScene();
}

bool IsGameObjectCreationSceneLive(
    NLS::Editor::Context& m_context,
    const NLS::Engine::Scene* scene,
    const NLS::Editor::EditorActions::SceneMutationToken& sceneToken,
    const NLS::Editor::EditorActions& actions)
{
    if (!scene)
        return false;

    const auto currentToken = actions.CaptureSceneMutationToken();
    if (currentToken.mainSceneGeneration != sceneToken.mainSceneGeneration ||
        currentToken.prefabStageGeneration != sceneToken.prefabStageGeneration)
    {
        return false;
    }

    if (m_context.activePrefabStage.has_value() &&
        m_context.activePrefabStage->stageScene &&
        m_context.activePrefabStage->stageScene.get() == scene)
    {
        return true;
    }

    return m_context.sceneManager.GetCurrentScene() == scene;
}

bool IsGameObjectCreationSceneLive(
    NLS::Editor::Context& m_context,
    const NLS::Engine::Scene* scene)
{
    if (!scene)
        return false;

    if (m_context.activePrefabStage.has_value() &&
        m_context.activePrefabStage->stageScene &&
        m_context.activePrefabStage->stageScene.get() == scene)
    {
        return true;
    }

    return m_context.sceneManager.GetCurrentScene() == scene;
}

void MarkGameObjectCreationSceneDirty(
    NLS::Editor::Context& m_context,
    NLS::Engine::Scene& scene)
{
    if (m_context.activePrefabStage.has_value() &&
        m_context.activePrefabStage->stageScene &&
        m_context.activePrefabStage->stageScene.get() == &scene)
    {
        scene.MarkRenderContentChanged();
        m_context.activePrefabStage->dirty = true;
        return;
    }

    if (m_context.sceneManager.IsLoadedScene(scene))
        m_context.sceneManager.MarkSceneDirty(scene);
}

NLS::Engine::Scene* ResolveSceneForLiveObject(
    NLS::Editor::Context& m_context,
    const NLS::Engine::GameObject& object)
{
    if (m_context.activePrefabStage.has_value() &&
        m_context.activePrefabStage->stageScene &&
        IsObjectInSceneHierarchy(*m_context.activePrefabStage->stageScene, object))
    {
        return m_context.activePrefabStage->stageScene.get();
    }

    auto* scene = object.GetScene();
    return scene && m_context.sceneManager.IsLoadedScene(*scene) ? scene : nullptr;
}

bool IsNormalMapTextureUniform(const std::string& uniformName)
{
    return uniformName == "_NormalMap" ||
        uniformName == "u_NormalMap";
}

void BindRendererResourceMaterialTextureParameter(
    NLS::Render::Material& material,
    const std::string& uniformName,
    NLS::Render::Texture2D* texture)
{
    if (texture == nullptr)
        return;

    const auto* existingParameter = material.GetParameterBlock().TryGet(uniformName);
    if (existingParameter != nullptr &&
        existingParameter->type() == typeid(NLS::Render::Texture2D*))
    {
        material.SetRawParameter(uniformName, texture);
        return;
    }

    material.Set<NLS::Render::Texture2D*>(uniformName, texture);
    const auto* parameter = material.GetParameterBlock().TryGet(uniformName);
    if (parameter != nullptr &&
        parameter->type() == typeid(NLS::Render::Texture2D*) &&
        std::any_cast<NLS::Render::Texture2D*>(*parameter) == texture)
    {
        return;
    }

    material.SetRawParameter(uniformName, texture);
}

bool ResolvedMaterialPathMatches(
    const std::string& materialPath,
    const std::string& expectedPath)
{
    if (materialPath == expectedPath)
        return true;
    if (materialPath.empty() || expectedPath.empty())
        return false;

    auto normalizeMaterialPath = [](const std::string& path)
    {
        auto normalized = NLS::Core::MaterialManager::ResolveResourcePath(path);
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        return std::filesystem::path(normalized).lexically_normal().generic_string();
    };
    return normalizeMaterialPath(materialPath) == normalizeMaterialPath(expectedPath);
}

bool HasResolvedMaterialBindings(NLS::Engine::MeshRenderer& meshRenderer)
{
    const auto paths = meshRenderer.GetMaterialPaths();
    if (paths.empty())
        return true;

    const auto references = meshRenderer.GetMaterialReferences();
    for (size_t index = 0u; index < paths.size(); ++index)
    {
        if (paths[index].empty())
            continue;

        if (index < references.size())
        {
            if (auto* referencedMaterial = references[index].Get();
                referencedMaterial != nullptr && referencedMaterial->IsValid())
            {
                continue;
            }
        }

        const auto* material = meshRenderer.GetMaterialAtIndex(static_cast<uint32_t>(index));
        if (!material ||
            !material->IsValid() ||
            !ResolvedMaterialPathMatches(material->path, paths[index]))
        {
            return false;
        }
    }
    return true;
}

const NLS::Editor::PrefabInstanceRecord* ResolveLivePrefabInstance(
    NLS::Editor::EditorActions& actions,
    const RendererResourceResolutionState& state)
{
    if (state.cancelled.load(std::memory_order_acquire))
        return nullptr;

    if (!IsGameObjectCreationSceneLive(actions.GetContext(), state.scene, state.sceneToken, actions))
        return nullptr;

    auto* root = state.instanceRoot;
    if (!root || !root->IsAlive())
        return nullptr;

    if (!IsObjectInSceneHierarchy(*state.scene, *root))
        return nullptr;

    const auto* registered = actions.GetContext().prefabInstanceRegistry.FindRootInstance(*root);
    if (!registered ||
        registered->instanceRoot != root ||
        registered->prefabAssetId != state.prefabAssetId ||
        registered->prefabSubAssetKey != state.prefabSubAssetKey)
    {
        return nullptr;
    }

    return registered;
}

void RendererResourceResolutionTargetDestroyed(
    RendererResourceResolutionState& state,
    NLS::Engine::GameObject& destroyed)
{
    if (state.cancelled.load(std::memory_order_acquire))
        return;

    std::lock_guard lock(state.lifecycleMutex);
    for (const auto& mapping : state.liveObjects.objectsBySourceId)
    {
        if (mapping.second == &destroyed)
        {
            state.cancelled.store(true, std::memory_order_release);
            return;
        }
    }
}

NLS::Engine::GameObject* ResolveLiveTaskObject(
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>& liveObjectsBySourceId,
    const RendererResourceResolutionTask& task)
{
    const auto found = liveObjectsBySourceId.find(task.sourceObject);
    auto* object = found != liveObjectsBySourceId.end() ? found->second : nullptr;
    if (!object || !object->IsAlive())
        return nullptr;
    return object;
}

const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>* EnsureRendererResourceLiveObjectIndex(
    RendererResourceResolutionState& state,
    const NLS::Editor::PrefabInstanceRecord& liveInstance)
{
    std::lock_guard lock(state.lifecycleMutex);
    if (state.liveObjects.instance != &liveInstance ||
        state.liveObjects.mappingCount != liveInstance.sourceByInstanceObject.size())
    {
        state.liveObjects = BuildRendererResourceLiveObjectIndex(liveInstance);
    }

    return &state.liveObjects.objectsBySourceId;
}

bool MeshFilterHasBoundMeshWithoutResolving(const NLS::Engine::MeshFilter& meshFilter)
{
    return meshFilter.HasResolvedTransientMesh() || meshFilter.GetMeshReference().Get() != nullptr;
}

void CountResolvedRendererResources(
    NLS::Engine::GameObject& object,
    RendererResourceInstanceStats& stats)
{
    if (auto* meshRenderer = object.GetComponent<NLS::Engine::MeshRenderer>())
    {
        ++stats.meshRenderers;
        if (auto* meshFilter = object.GetComponent<NLS::Engine::MeshFilter>();
            meshFilter != nullptr && MeshFilterHasBoundMeshWithoutResolving(*meshFilter))
            ++stats.boundMeshes;

        ++stats.materialSlotRenderers;
        if (HasResolvedMaterialBindings(*meshRenderer))
            ++stats.boundMaterialSlotRenderers;
    }

    for (auto* child : object.GetChildren())
    {
        if (child && child->IsAlive())
            CountResolvedRendererResources(*child, stats);
    }
}

RendererResourceInstanceStats CountResolvedRendererResources(NLS::Engine::GameObject& root)
{
    RendererResourceInstanceStats stats;
    CountResolvedRendererResources(root, stats);
    return stats;
}

NLS::Editor::PrefabInstanceAssetResolutionOptions MakeDragDropPrefabInstanceAssetResolutionOptions(
    const NLS::Editor::AssetDragDropResult& dragDrop)
{
    NLS::Editor::PrefabInstanceAssetResolutionOptions options;
    if (dragDrop.deferredAssetReferenceResolutionRequested)
    {
        options.hideRootUntilRendererResourcesReady = true;
        options.keepRootRenderingSuppressedOnFailure = true;
    }
    options.rendererDependencyTemplates = dragDrop.rendererDependencyTemplates;
    return options;
}

std::string NormalizePreviewResourcePathKey(std::string path)
{
    if (path.empty())
        return {};

    std::replace(path.begin(), path.end(), '\\', '/');
    return std::filesystem::path(path).lexically_normal().generic_string();
}

std::string ToProjectRelativeResourcePath(
    const std::string& path,
    const std::string& projectAssetsRoot)
{
    if (path.empty() || projectAssetsRoot.empty())
        return {};

    const auto absolutePath = std::filesystem::path(path).lexically_normal();
    if (!absolutePath.is_absolute())
        return {};

    auto assetsRoot = std::filesystem::path(projectAssetsRoot).lexically_normal();
    while (!assetsRoot.empty() && !assetsRoot.has_filename())
        assetsRoot = assetsRoot.parent_path();

    const auto projectRoot = assetsRoot.parent_path();
    if (projectRoot.empty())
        return {};

    const auto relative = absolutePath.lexically_relative(projectRoot.lexically_normal());
    if (relative.empty() || relative.is_absolute())
        return {};

    for (const auto& part : relative)
    {
        if (part == "..")
            return {};
    }

    return relative.generic_string();
}

std::vector<std::string> BuildEquivalentResourcePathCandidates(
    const std::string& path,
    const std::string& resolvedPath,
    const std::string& projectAssetsRoot)
{
    std::vector<std::string> candidates;
    auto addCandidate = [&candidates](const std::string& candidate)
    {
        if (candidate.empty() ||
            std::find(candidates.begin(), candidates.end(), candidate) != candidates.end())
        {
            return;
        }
        candidates.push_back(candidate);
    };

    auto addPathVariants = [&addCandidate](const std::string& candidate)
    {
        if (candidate.empty())
            return;

        addCandidate(candidate);
        const auto normalized = std::filesystem::path(candidate).lexically_normal();
        addCandidate(normalized.string());
        addCandidate(normalized.generic_string());
    };

    addPathVariants(path);
    addPathVariants(resolvedPath);
    addPathVariants(ToProjectRelativeResourcePath(
        resolvedPath.empty() ? path : resolvedPath,
        projectAssetsRoot));
    return candidates;
}

template <typename ResourceManagerType>
auto FindCachedResourceByEquivalentPath(
    ResourceManagerType& resourceManager,
    const std::vector<std::string>& candidates)
    -> decltype(resourceManager.GetResource(std::declval<std::string>(), false))
{
    for (const auto& candidate : candidates)
    {
        if (auto* cached = resourceManager.GetResource(candidate, false))
            return cached;
    }

    const auto resources = resourceManager.GetResources();
    std::vector<std::string> normalizedCandidates;
    normalizedCandidates.reserve(candidates.size());
    for (const auto& candidate : candidates)
    {
        auto normalized = NormalizePreviewResourcePathKey(candidate);
        if (!normalized.empty() &&
            std::find(normalizedCandidates.begin(), normalizedCandidates.end(), normalized) ==
                normalizedCandidates.end())
        {
            normalizedCandidates.push_back(std::move(normalized));
        }
    }

    for (const auto& [resourcePath, resource] : resources)
    {
        if (resource == nullptr)
            continue;

        const auto normalizedResourcePath = NormalizePreviewResourcePathKey(resourcePath);
        if (std::find(normalizedCandidates.begin(), normalizedCandidates.end(), normalizedResourcePath) !=
            normalizedCandidates.end())
        {
            return resource;
        }
    }

    return nullptr;
}

NLS::Core::MaterialManager::Material* FindCachedMaterialByEquivalentPath(
    NLS::Core::MaterialManager& materialManager,
    const std::string& path)
{
    if (auto* material = materialManager.FindRegisteredMaterialByEquivalentArtifactPath(path))
        return material;

    static std::mutex negativeMemoMutex;
    static std::unordered_map<std::string, size_t> negativeMemo;
    const size_t resourceCount = materialManager.GetResourceCount();
    {
        std::lock_guard lock(negativeMemoMutex);
        if (const auto found = negativeMemo.find(path);
            found != negativeMemo.end() && found->second == resourceCount)
        {
            return nullptr;
        }
    }

    auto* cached = FindCachedResourceByEquivalentPath(
        materialManager,
        BuildEquivalentResourcePathCandidates(
            path,
            NLS::Core::MaterialManager::ResolveResourcePath(path),
            {}));
    {
        std::lock_guard lock(negativeMemoMutex);
        if (cached != nullptr)
            negativeMemo.erase(path);
        else
            negativeMemo[path] = resourceCount;
    }
    return cached;
}

NLS::Core::TextureManager::Texture2D* FindCachedTextureByEquivalentPath(
    NLS::Core::TextureManager& textureManager,
    const std::string& path)
{
    if (auto* texture = textureManager.GetArtifactResource(path, false))
        return texture;
    return textureManager.GetResource(path, false);
}

bool MaterialTextureParameterMatchesResourcePath(
    const NLS::Render::Material& material,
    const std::string& uniformName,
    const std::string& texturePath,
    NLS::Core::TextureManager& textureManager)
{
    const auto* parameter = material.GetParameterBlock().TryGet(uniformName);
    if (parameter == nullptr ||
        parameter->type() != typeid(NLS::Render::Texture2D*))
    {
        return false;
    }

    auto* boundTexture = std::any_cast<NLS::Render::Texture2D*>(*parameter);
    // A scene-restored material can already own the exact texture pointer
    // while the texture manager index is still catching up. Treat that
    // pointer as authoritative for the live instance; the manager lookup is
    // only the fallback for path-only material references.
    if (boundTexture != nullptr && boundTexture->GetTextureHandle() != nullptr)
    {
        return true;
    }
    const auto* currentTexture = FindCachedTextureByEquivalentPath(textureManager, texturePath);
    return currentTexture != nullptr &&
        currentTexture->GetTextureHandle() != nullptr &&
        boundTexture == currentTexture;
}

NLS::Render::Texture2D* FindBoundMaterialTexture(
    const NLS::Render::Material& material,
    const std::string& uniformName)
{
    const auto* parameter = material.GetParameterBlock().TryGet(uniformName);
    if (parameter == nullptr ||
        parameter->type() != typeid(NLS::Render::Texture2D*))
        return nullptr;
    auto* boundTexture = std::any_cast<NLS::Render::Texture2D*>(*parameter);
    return boundTexture;
}

size_t CountPendingTrackedRendererResourceTextureLoads(RendererResourceResolutionState& state)
{
    if (state.textureLoadsByPath.empty() ||
        !NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
    {
        return 0u;
    }

    auto& textureManager = NLS_SERVICE(NLS::Core::TextureManager);
    size_t pendingTextureLoadCount = 0u;
    for (const auto& texturePath : state.textureLoadsByPath)
    {
        if (texturePath.empty())
            continue;
        if (auto* texture = FindCachedTextureByEquivalentPath(textureManager, texturePath))
        {
            if (texture->GetTextureHandle() != nullptr)
                continue;
            ++pendingTextureLoadCount;
            continue;
        }
        if (textureManager.IsAsyncArtifactLoadFailed(texturePath))
            continue;
        if (textureManager.IsAsyncArtifactLoadPending(texturePath))
            ++pendingTextureLoadCount;
    }
    return pendingTextureLoadCount;
}

bool HasPendingTrackedRendererResourceTextureLoads(RendererResourceResolutionState& state)
{
    return CountPendingTrackedRendererResourceTextureLoads(state) > 0u;
}

NLS::Core::MeshManager::Mesh* FindCachedMeshByEquivalentPath(
    NLS::Core::MeshManager& meshManager,
    const std::string& path)
{
    // Resolution polls this on every step for each pending mesh task. A miss
    // used to copy and normalize-scan the whole mesh cache every time; memoize
    // misses keyed by registry size so repeated polls stay O(1) until a new
    // mesh registers.
    static std::mutex negativeMemoMutex;
    static std::unordered_map<std::string, size_t> negativeMemo;
    const size_t resourceCount = meshManager.GetResourceCount();
    {
        std::lock_guard lock(negativeMemoMutex);
        if (const auto found = negativeMemo.find(path);
            found != negativeMemo.end() && found->second == resourceCount)
        {
            return nullptr;
        }
    }

    auto* cached = FindCachedResourceByEquivalentPath(
        meshManager,
        BuildEquivalentResourcePathCandidates(
            path,
            NLS::Core::MeshManager::ResolveResourcePath(path),
            NLS::Core::MeshManager::ProjectAssetsRoot()));
    {
        std::lock_guard lock(negativeMemoMutex);
        if (cached != nullptr)
            negativeMemo.erase(path);
        else
            negativeMemo[path] = resourceCount;
    }
    return cached;
}

void ApplyRendererResourceMaterialPathHints(
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>& liveObjectsBySourceId,
    const std::vector<RendererResourceResolutionTask>& materialTasks)
{
    for (const auto& materialTask : materialTasks)
    {
        if (materialTask.kind != RendererResourceResolutionTaskKind::Material)
            continue;

        const auto foundObject = liveObjectsBySourceId.find(materialTask.sourceObject);
        auto* object = foundObject != liveObjectsBySourceId.end() ? foundObject->second : nullptr;
        if (!object || !object->IsAlive())
            continue;

        if (auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>())
            meshRenderer->SetMaterialPathHints(materialTask.materialPaths);
    }
}

void AdoptPreviewResourceHandoff(
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>& liveObjectsBySourceId,
    const std::vector<RendererResourceResolutionTask>& meshTasks,
    const std::vector<RendererResourceResolutionTask>& materialTasks,
    NLS::Editor::PrefabInstancePreviewResourceHandoff& handoff,
    std::unordered_map<std::string, std::shared_ptr<MeshArtifactLoadState>>& meshLoadsByPath)
{
    ApplyRendererResourceMaterialPathHints(liveObjectsBySourceId, materialTasks);

    if (handoff.prewarm.meshLoadsByPath.empty())
        return;

    std::unordered_map<std::string, std::shared_ptr<MeshArtifactLoadState>> loadsByNormalizedPath;
    loadsByNormalizedPath.reserve(handoff.prewarm.meshLoadsByPath.size());
    for (auto& entry : handoff.prewarm.meshLoadsByPath)
    {
        if (!entry.second)
            continue;
        loadsByNormalizedPath.emplace(NormalizePreviewResourcePathKey(entry.first), entry.second);
        meshLoadsByPath.emplace(entry.first, entry.second);
    }

    for (const auto& task : meshTasks)
    {
        if (task.kind != RendererResourceResolutionTaskKind::Mesh || task.modelPath.empty())
            continue;

        const auto foundLoad = loadsByNormalizedPath.find(NormalizePreviewResourcePathKey(task.modelPath));
        if (foundLoad == loadsByNormalizedPath.end() || !foundLoad->second)
            continue;

        meshLoadsByPath.emplace(task.modelPath, foundLoad->second);
        const auto foundObject = liveObjectsBySourceId.find(task.sourceObject);
        auto* object = foundObject != liveObjectsBySourceId.end() ? foundObject->second : nullptr;
        if (!object || !object->IsAlive())
            continue;

        auto* meshFilter = object->GetComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>();
        if (!meshFilter || !meshRenderer)
            continue;

        const auto foundMaterialTask = std::find_if(
            materialTasks.begin(),
            materialTasks.end(),
            [&task](const RendererResourceResolutionTask& materialTask)
            {
                return materialTask.kind == RendererResourceResolutionTaskKind::Material &&
                    materialTask.sourceObject == task.sourceObject;
            });
        if (foundMaterialTask != materialTasks.end())
            meshRenderer->SetMaterialPathHints(foundMaterialTask->materialPaths);
        meshRenderer->SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
    }

    // Keep the handoff armed until QueuePrefabInstanceAssetResolution successfully
    // transfers every preview interest into a live resolution state.
}

NLS::Engine::GameObject* FindLiveGameObjectByAddress(
    NLS::Engine::Scene& scene,
    const NLS::Engine::GameObject* candidate)
{
    if (!candidate)
        return nullptr;

    std::vector<NLS::Engine::GameObject*> stack;
    for (auto* root : scene.GetGameObjects())
    {
        if (root)
            stack.push_back(root);
    }

    while (!stack.empty())
    {
        auto* object = stack.back();
        stack.pop_back();
        if (!object)
            continue;
        if (object == candidate)
            return object->IsAlive() ? object : nullptr;

        for (auto* child : object->GetChildren())
        {
            if (child)
                stack.push_back(child);
        }
    }

    return nullptr;
}

template<typename Callback>
void ForEachMeshRendererInSubtree(NLS::Engine::GameObject& root, const Callback& callback)
{
    std::vector<NLS::Engine::GameObject*> stack{&root};
    while (!stack.empty())
    {
        auto* object = stack.back();
        stack.pop_back();
        if (!object || !object->IsAlive())
            continue;

        if (auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>())
            callback(*meshRenderer);

        for (auto* child : object->GetChildren())
        {
            if (child)
                stack.push_back(child);
        }
    }
}

RendererResourceResolutionTextureReadinessSnapshot BuildLiveRendererResourceTextureReadinessSnapshot(
    NLS::Engine::GameObject* root)
{
    RendererResourceResolutionTextureReadinessSnapshot snapshot;
    if (!root || !root->IsAlive())
        return snapshot;

    auto* textureManager = NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>()
        ? &NLS_SERVICE(NLS::Core::TextureManager)
        : nullptr;

    ForEachMeshRendererInSubtree(
        *root,
        [&snapshot, textureManager](NLS::Engine::MeshRenderer& meshRenderer)
        {
            const auto materialCount = meshRenderer.GetMaterials().size();
            for (size_t materialIndex = 0u; materialIndex < materialCount; ++materialIndex)
            {
                const auto* material = meshRenderer.GetMaterialAtIndex(static_cast<uint32_t>(materialIndex));
                if (material == nullptr || !material->IsValid())
                    continue;

                for (const auto& [uniformName, texturePath] : material->GetTextureResourcePaths())
                {
                    if (texturePath.empty())
                        continue;

                    ++snapshot.textureSlots;
                    const bool normalTextureSlot = IsNormalMapTextureUniform(uniformName);
                    if (normalTextureSlot)
                        ++snapshot.normalTextureSlots;

                    if (textureManager == nullptr ||
                        !MaterialTextureParameterMatchesResourcePath(
                            *material,
                            uniformName,
                            texturePath,
                            *textureManager))
                        continue;

                    ++snapshot.loadedTextureSlots;
                    if (normalTextureSlot)
                        ++snapshot.loadedNormalTextureSlots;
                }
            }
        });
    return snapshot;
}

void AcquirePrefabInstanceRendererOwnersFromLiveRoot(
    const std::string& ownerToken,
    NLS::Engine::GameObject& root)
{
    ForEachMeshRendererInSubtree(
        root,
        [&ownerToken](NLS::Engine::MeshRenderer& meshRenderer)
        {
            auto* owner = meshRenderer.gameobject();
            auto* meshFilter = owner != nullptr
                ? owner->GetComponent<NLS::Engine::MeshFilter>()
                : nullptr;
            if (meshFilter != nullptr)
            {
                if (const auto meshPath = meshFilter->GetModelPath(); !meshPath.empty())
                {
                    AcquireRendererResourceOwner(
                        ownerToken,
                        ResourceLifetimeResourceType::Mesh,
                        meshPath);
                }
            }

            const auto materialPaths = meshRenderer.GetMaterialPaths();
            const auto materialSlotCount = (std::max)(
                materialPaths.size(),
                meshRenderer.GetMaterials().size());
            for (size_t index = 0u; index < materialSlotCount; ++index)
            {
                auto* material = meshRenderer.GetMaterialAtIndex(static_cast<uint32_t>(index));
                const auto materialPath = index < materialPaths.size()
                    ? materialPaths[index]
                    : std::string {};
                const auto resolvedMaterialPath = !materialPath.empty()
                    ? materialPath
                    : (material != nullptr ? material->path : std::string {});
                if (!resolvedMaterialPath.empty())
                {
                    AcquireRendererResourceOwner(
                        ownerToken,
                        ResourceLifetimeResourceType::Material,
                        resolvedMaterialPath);
                }

                if (material == nullptr || !material->IsValid())
                    continue;

                for (const auto& [_, texturePath] : material->GetTextureResourcePaths())
                {
                    if (texturePath.empty())
                        continue;

                    AcquireRendererResourceOwner(
                        ownerToken,
                        ResourceLifetimeResourceType::Texture,
                        texturePath);
                }
            }
        });
}

void RefreshPrefabInstanceRendererOwnersFromLiveRoot(
    const std::string& ownerToken,
    NLS::Engine::GameObject& root)
{
    ReleasePrefabInstanceResourceOwnersFromLocatedRegistry(ownerToken);
    AcquirePrefabInstanceRendererOwnersFromLiveRoot(ownerToken, root);
}

void SuppressRendererResourceResolutionRootRendering(NLS::Engine::GameObject& root)
{
    ForEachMeshRendererInSubtree(
        root,
        [](NLS::Engine::MeshRenderer& meshRenderer)
        {
            meshRenderer.SetTransientRenderingSuppressed(true);
        });
}

void RestoreRendererResourceResolutionRootRendering(NLS::Engine::GameObject& root)
{
    ForEachMeshRendererInSubtree(
        root,
        [](NLS::Engine::MeshRenderer& meshRenderer)
        {
            meshRenderer.SetTransientRenderingSuppressed(false);
        });
}

void ReacquirePrefabInstanceRendererOwnersFromLiveScene(
    const NLS::Editor::PrefabInstanceRegistry& prefabInstanceRegistry)
{
    if (!NLS::Core::ServiceLocator::Contains<ResourceLifetimeRegistry>())
        return;

    (void)NLS::Editor::RefreshPrefabInstanceResourceOwnersForTrim(
        NLS_SERVICE(ResourceLifetimeRegistry),
        prefabInstanceRegistry);
}

void RefreshHierarchyAfterPrefabInstanceRegistration(NLS::Editor::PanelsManager& panelsManager)
{
    // Refresh whichever hierarchy panel is present, identified by type and id together.
    if (auto* hierarchy = panelsManager.TryGetPanelAs<NLS::Editor::Hierarchy>("Hierarchy"))
    {
        hierarchy->InvalidateBuild();
    }
}

void RestoreRendererResourceResolutionRootVisibility(RendererResourceResolutionState& state)
{
    if (!state.rootRenderingSuppressedUntilRendererResourcesReady)
        return;

    auto* root = state.instanceRoot;
    if (root && root->IsAlive())
        RestoreRendererResourceResolutionRootRendering(*root);
    if (state.scene)
        state.scene->MarkRenderContentChanged();
    state.rootRenderingSuppressedUntilRendererResourcesReady = false;
}

void PublishResidentPrefabPreviewFromLiveInstance(
    NLS::Editor::EditorActions& actions,
    const NLS::Editor::PrefabInstanceRecord& instance)
{
    auto& context = actions.GetContext();
    const auto* sourcePrefab = instance.SharedSourcePrefab();
    if (context.residentPrefabPreviewRegistry == nullptr ||
        sourcePrefab == nullptr || instance.sourceByInstanceObject.empty())
    {
        return;
    }

    const auto loadedKey =
        NLS::Editor::TryGetImportedPrefabLoadKeyForArtifact(*sourcePrefab);
    const auto sourceAssetPath = loadedKey.has_value()
        ? loadedKey->source.sourceAssetPath
        : std::string {};
    const auto artifactPath = loadedKey.has_value()
        ? loadedKey->prefabArtifactPath
        : std::string {};
    const auto runtimeCacheIdentity = loadedKey.has_value()
        ? loadedKey->runtimeCacheIdentity
        : std::string {};

    if (auto sceneLease = context.residentPrefabPreviewRegistry->EnsureLivePrefabSnapshotForScene(
            std::filesystem::path(context.projectPath),
            instance.prefabAssetId,
            sourceAssetPath,
            instance.prefabSubAssetKey,
            artifactPath,
            runtimeCacheIdentity,
            *sourcePrefab,
            instance.sourceByInstanceObject,
            context.meshManager,
            context.materialManager,
            &context.textureManager,
            context.resourceLifetimeRegistry);
        sceneLease.has_value())
    {
        context.sceneResidentPrefabPreviewLeases.push_back(std::move(*sceneLease));
    }
}

void MarkRendererResourceResolutionSucceeded(
    NLS::Editor::EditorActions& actions,
    NLS::Engine::GameObject& instanceRoot,
    const NLS::Core::AssetId prefabAssetId)
{
    auto& context = actions.GetContext();
    if (context.residentPrefabPreviewRegistry != nullptr)
    {
        if (const auto* instance = context.prefabInstanceRegistry.FindRootInstance(instanceRoot);
            instance != nullptr && instance->SharedSourcePrefab() != nullptr)
        {
            PublishResidentPrefabPreviewFromLiveInstance(actions, *instance);
        }
    }
    context.prefabInstanceRegistry.MarkInstanceResourceFailure(instanceRoot, false);
    context.prefabInstanceRegistry.MarkInstancePendingResources(instanceRoot, false);
    RefreshPrefabPendingResourcePresentation(actions, prefabAssetId);
}

void MarkRendererResourceResolutionFailedPlaceholder(
    NLS::Editor::EditorActions& actions,
    RendererResourceResolutionState& state)
{
    auto* root = state.instanceRoot;
    if (root && root->IsAlive())
    {
        actions.GetContext().prefabInstanceRegistry.MarkInstanceResourceFailure(*root, true);
        actions.GetContext().prefabInstanceRegistry.MarkInstancePendingResources(*root, false);
    }
    if (auto* hierarchy = actions.GetPanelsManager().TryGetPanelAs<NLS::Editor::Hierarchy>("Hierarchy"))
        hierarchy->InvalidateBuild();
}

void RollbackSuppressedRendererResourceResolutionRoot(
    NLS::Editor::EditorActions& actions,
    RendererResourceResolutionState& state)
{
    if (!state.rootRenderingSuppressedUntilRendererResourcesReady)
        return;

    if (!state.keepRootRenderingSuppressedOnFailure)
        RestoreRendererResourceResolutionRootVisibility(state);
    else
        MarkRendererResourceResolutionFailedPlaceholder(actions, state);
}

void RollbackFailedRendererResourceResolutionRoot(
    NLS::Editor::EditorActions& actions,
    RendererResourceResolutionState& state)
{
    if (state.rootRenderingSuppressedUntilRendererResourcesReady)
    {
        RollbackSuppressedRendererResourceResolutionRoot(actions, state);
        return;
    }

    RestoreRendererResourceResolutionRootVisibility(state);
    MarkRendererResourceResolutionFailedPlaceholder(actions, state);
}

void TryRevealRendererResourceResolutionObject(
    RendererResourceResolutionState& state,
    NLS::Engine::GameObject& object)
{
    if (!NLS::Editor::ShouldRevealRendererResourceResolutionObjectBeforeAllReady(
            state.rootRenderingSuppressedUntilRendererResourcesReady,
            state.allowProgressiveRevealBeforeAllResourcesReady))
        return;

    auto* meshFilter = object.GetComponent<NLS::Engine::MeshFilter>();
    auto* meshRenderer = object.GetComponent<NLS::Engine::MeshRenderer>();
    if (!meshFilter || !meshRenderer)
        return;

    if (!MeshFilterHasBoundMeshWithoutResolving(*meshFilter))
        return;

    if (meshRenderer->IsTransientRenderingSuppressed())
    {
        meshRenderer->SetTransientRenderingSuppressed(false);
        state.revealedObjectCount.fetch_add(1u, std::memory_order_acq_rel);
        if (state.scene)
            state.scene->MarkRenderContentChanged();
    }
}

bool BuildPrefabAssetResolutionTasksFromTemplates(
    const std::vector<NLS::Editor::ImportedPrefabRendererDependencyTemplate>& templates,
    const NLS::Editor::PrefabInstanceRecord& instance,
    std::vector<RendererResourceResolutionTask>& meshTasks,
    std::vector<RendererResourceResolutionTask>& materialTasks,
    const std::shared_ptr<RendererResourceResolutionStats>& stats,
    size_t& visitedGameObjects,
    size_t& visitedMeshReferences,
    size_t& visitedMaterialReferences)
{
    const auto instanceObjectsBySourceId = BuildPrefabInstanceObjectIndex(instance);
    for (const auto& dependency : templates)
    {
        auto foundInstanceObject = instanceObjectsBySourceId.find(dependency.sourceObject);
        auto* instanceObject = foundInstanceObject != instanceObjectsBySourceId.end()
            ? foundInstanceObject->second
            : nullptr;
        if (!instanceObject || !instanceObject->IsAlive())
            continue;

        auto* meshFilter = instanceObject->GetComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = instanceObject->GetComponent<NLS::Engine::MeshRenderer>();
        if (!meshRenderer && !meshFilter)
            continue;

        ++visitedGameObjects;
        if (meshRenderer && meshFilter && !dependency.meshPath.empty())
        {
            ++visitedMeshReferences;
            if (stats)
                ++stats->scheduledMeshTasks;
            RendererResourceResolutionTask task;
            task.kind = RendererResourceResolutionTaskKind::Mesh;
            task.sourceObject = dependency.sourceObject;
            task.modelPath = dependency.meshPath;
            meshTasks.push_back(std::move(task));
        }

        if (meshRenderer && !dependency.materialPaths.empty())
        {
            NLS::Array<std::string> resolvedPaths;
            bool hasResolvedMaterial = false;
            for (const auto& materialPath : dependency.materialPaths)
            {
                ++visitedMaterialReferences;
                resolvedPaths.push_back(materialPath);
                hasResolvedMaterial = hasResolvedMaterial || !materialPath.empty();
            }

            if (hasResolvedMaterial)
            {
                if (stats)
                    ++stats->scheduledMaterialTasks;
                RendererResourceResolutionTask task;
                task.kind = RendererResourceResolutionTaskKind::Material;
                task.sourceObject = dependency.sourceObject;
                task.materialPaths = std::move(resolvedPaths);
                materialTasks.push_back(std::move(task));
            }
        }
    }

    return !meshTasks.empty() || !materialTasks.empty();
}

void CollectPrefabAssetResolutionTasks(
    const NLS::Engine::PrefabArtifact& prefab,
    const NLS::Editor::PrefabInstanceRecord& instance,
    const std::shared_ptr<const std::vector<NLS::Editor::ImportedPrefabRendererDependencyTemplate>>&
        cachedRendererDependencyTemplates,
    std::vector<RendererResourceResolutionTask>& meshTasks,
    std::vector<RendererResourceResolutionTask>& materialTasks,
    const std::shared_ptr<RendererResourceResolutionStats>& stats,
    size_t& visitedGameObjects,
    size_t& visitedMeshReferences,
    size_t& visitedMaterialReferences)
{
    const auto builtDependencyTemplates =
        (!cachedRendererDependencyTemplates || cachedRendererDependencyTemplates->empty())
            ? NLS::Editor::BuildImportedPrefabRendererDependencyTemplates(prefab)
            : std::vector<NLS::Editor::ImportedPrefabRendererDependencyTemplate> {};
    const auto& dependencyTemplates =
        (cachedRendererDependencyTemplates && !cachedRendererDependencyTemplates->empty())
            ? *cachedRendererDependencyTemplates
            : builtDependencyTemplates;
    (void)BuildPrefabAssetResolutionTasksFromTemplates(
        dependencyTemplates,
        instance,
        meshTasks,
        materialTasks,
        stats,
        visitedGameObjects,
        visitedMeshReferences,
        visitedMaterialReferences);
}

template<typename RequestAsyncArtifact>
bool TrackRendererResourceAsyncInterest(
    RendererResourceResolutionState& state,
    std::unordered_set<std::string>& trackedPaths,
    const std::string& path,
    const bool currentlyTerminal,
    const RequestAsyncArtifact& requestAsyncArtifact)
{
    bool shouldRequest = false;
    {
        std::lock_guard lock(state.asyncLoadsMutex);
        const auto [_, inserted] = trackedPaths.insert(path);
        shouldRequest = inserted;
        if (!inserted && currentlyTerminal)
        {
            trackedPaths.erase(path);
            trackedPaths.insert(path);
            shouldRequest = true;
        }
    }

    if (shouldRequest)
        requestAsyncArtifact();
    return shouldRequest;
}

// The preview handoff is a snapshot taken before the live instance starts
// resolving its renderer dependencies.  Tasks can discover additional
// material aliases after that handoff, so the manager pump must refresh its
// tracked set from the current task queues instead of relying on the initial
// snapshot forever.
void RefreshTrackedRendererResourceMaterialPaths(
    RendererResourceResolutionState& state)
{
    std::lock_guard lock(state.asyncLoadsMutex);
    const auto collect = [&state](const std::deque<RendererResourceResolutionTask>& tasks)
    {
        for (const auto& task : tasks)
        {
            if (task.kind != RendererResourceResolutionTaskKind::Material)
                continue;
            for (const auto& path : task.materialPaths)
            {
                if (!path.empty())
                    state.materialLoadsByPath.insert(path);
            }
        }
    };
    collect(state.remainingTasks);
    collect(state.inFlightTasks);
}

size_t CountTrackedRendererResourcePaths(
    RendererResourceResolutionState& state,
    const bool textures)
{
    std::lock_guard lock(state.asyncLoadsMutex);
    return textures
        ? state.textureLoadsByPath.size()
        : state.materialLoadsByPath.size();
}

bool HasPendingMeshRendererResourceTasks(const RendererResourceResolutionState& state)
{
    return std::any_of(
               state.remainingTasks.begin(),
               state.remainingTasks.end(),
               [](const RendererResourceResolutionTask& task)
               {
                   return task.kind == RendererResourceResolutionTaskKind::Mesh;
               }) ||
        CountInFlightMeshRendererResourceTasks(state) != 0u;
}

void InitializeRendererResourceMaterialPrewarmPaths(
    RendererResourceResolutionState& state,
    const std::deque<RendererResourceResolutionTask>& tasks)
{
    std::unordered_set<std::string> uniquePaths;
    for (const auto& task : tasks)
    {
        if (task.kind != RendererResourceResolutionTaskKind::Material)
            continue;

        for (const auto& materialPath : task.materialPaths)
        {
            if (!materialPath.empty() && uniquePaths.insert(materialPath).second)
                state.materialPrewarmPaths.push_back(materialPath);
        }
    }
}

size_t CountPendingRendererResourceMaterialPrewarmPaths(
    const RendererResourceResolutionState& state,
    NLS::Core::MaterialManager& materialManager)
{
    return static_cast<size_t>(std::count_if(
        state.materialLoadsByPath.begin(),
        state.materialLoadsByPath.end(),
        [&materialManager](const std::string& materialPath)
        {
            return !materialPath.empty() && materialManager.IsAsyncArtifactLoadPending(materialPath);
        }));
}

void PrewarmRendererResourceMaterialArtifacts(RendererResourceResolutionState& state)
{
    if (!state.shareSceneLoadFrameBudget ||
        state.materialPrewarmPaths.empty() ||
        !NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>())
    {
        return;
    }

    const size_t maxPendingLoads = state.streamingBudget.materialPrewarmsPerFrame;
    if (maxPendingLoads == 0u)
        return;
    if (state.nextMaterialPrewarmPath >= state.materialPrewarmPaths.size())
        return;

    auto& materialManager = NLS_SERVICE(NLS::Core::MaterialManager);
    size_t remainingSlots = maxPendingLoads;
    const auto pendingLoads = CountPendingRendererResourceMaterialPrewarmPaths(state, materialManager);
    if (pendingLoads >= remainingSlots)
        return;
    remainingSlots -= pendingLoads;

    while (state.nextMaterialPrewarmPath < state.materialPrewarmPaths.size() && remainingSlots > 0u)
    {
        const auto pathIndex = state.nextMaterialPrewarmPath++;
        const auto& materialPath = state.materialPrewarmPaths[pathIndex];
        if (FindCachedMaterialByEquivalentPath(materialManager, materialPath) != nullptr ||
            materialManager.IsAsyncArtifactLoadFailed(materialPath))
        {
            continue;
        }

        std::optional<NLS::Core::MaterialManager::AsyncPreviewRequestResult>
            requestResult;
        const bool requested = TrackRendererResourceAsyncInterest(
            state,
            state.materialLoadsByPath,
            materialPath,
            !materialManager.IsAsyncArtifactLoadPending(materialPath),
            [&state, &materialManager, &materialPath, &requestResult]
            {
                AcquireRendererResourceOwner(
                    state.ownerToken,
                    ResourceLifetimeResourceType::Material,
                    materialPath);
                requestResult = materialManager.TryRequestAsyncArtifact(materialPath, false);
            });
        if (materialManager.IsAsyncArtifactLoadPending(materialPath))
        {
            if (requested && state.stats)
                ++state.stats->prewarmedMaterialPaths;
            --remainingSlots;
        }
        else if (requestResult.has_value() &&
            (requestResult->resource != nullptr || requestResult->failed))
        {
            // A completed cache hit or a terminal failure is not a queue
            // admission failure. Advance past it so one malformed/obsolete
            // path cannot strand all later material prewarms.
            continue;
        }
        else if (requestResult.has_value())
        {
            // The manager returned an engaged non-pending miss. Leave the
            // path retryable for task binding, but keep prewarming subsequent
            // paths in this frame.
            continue;
        }
        else
        {
            // nullopt means the manager could not acquire its non-blocking
            // request/index lock. Retry this path on the next frame without
            // preventing the task queue from making progress now.
            state.nextMaterialPrewarmPath = pathIndex;
            break;
        }
    }
}

void PrewarmRendererResourceMeshArtifacts(
    NLS::Editor::EditorActions& actions,
    RendererResourceResolutionState& state)
{
    if (!state.shareSceneLoadFrameBudget ||
        !state.prioritizeMeshArtifactLoadsUntilSaturated ||
        state.remainingTasks.empty())
    {
        return;
    }

    // Bound the prewarm by the per-frame mesh budget instead of the in-flight
    // cap. Scheduling every mesh at once put hundreds of artifact reads on the
    // startup path (Sponza measured ~6s inside the resource queue); the frame
    // loop keeps draining the same set and the pop pass also starts loads, so a
    // small head start preserves pipelining without blocking scene restore.
    // NLS_STARTUP_MESH_PREWARM=all restores the previous unbounded behavior for
    // A/B diagnosis of startup-only rendering regressions.
    size_t maxScheduledLoads = state.streamingBudget.meshPrewarmsPerFrame;
    if (const char* override = std::getenv("NLS_STARTUP_MESH_PREWARM");
        override != nullptr && std::string_view(override) == "all")
    {
        maxScheduledLoads = state.streamingBudget.maxInflightMeshLoads;
    }
    if (maxScheduledLoads == 0u)
        return;

    const bool anyUnstartedMeshLoad = std::any_of(
        state.remainingTasks.begin(),
        state.remainingTasks.end(),
        [](const RendererResourceResolutionTask& task)
        {
            return task.kind == RendererResourceResolutionTaskKind::Mesh && !task.meshLoad;
        });
    if (!anyUnstartedMeshLoad)
        return;

    std::unordered_set<std::string> requestedPaths;
    size_t scheduledLoads = 0u;
    size_t sharedLoads = 0u;
    for (auto& task : state.remainingTasks)
    {
        if (task.kind != RendererResourceResolutionTaskKind::Mesh)
            continue;

        const std::string pathKey = NormalizePreviewResourcePathKey(task.modelPath);
        if (!pathKey.empty() && !requestedPaths.insert(pathKey).second)
            continue;

        if (StartMeshArtifactLoad(actions, task, state))
            ++scheduledLoads;
        else if (task.meshLoad)
            ++sharedLoads;
        if (scheduledLoads >= maxScheduledLoads)
            break;
    }

    if (scheduledLoads != 0u || sharedLoads != 0u)
    {
        NLS_LOG_INFO(
            "Prewarmed renderer mesh artifact loads for scene restore: scheduled=" + std::to_string(scheduledLoads) + " shared=" + std::to_string(sharedLoads) + " uniquePaths=" + std::to_string(requestedPaths.size()));
    }
}

void PrewarmRendererResourceMaterialTextures(RendererResourceResolutionState& state)
{
    if (!state.shareSceneLoadFrameBudget ||
        state.materialLoadsByPath.empty() ||
        !NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>() ||
        !NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
    {
        return;
    }

    const size_t maxPendingLoads = state.streamingBudget.textureCompletionsPerFrame;
    if (maxPendingLoads == 0u)
        return;

    auto& textureManager = NLS_SERVICE(NLS::Core::TextureManager);
    const auto pendingLoads = CountPendingTrackedRendererResourceTextureLoads(state);
    if (pendingLoads >= maxPendingLoads)
        return;
    size_t remainingSlots = maxPendingLoads - pendingLoads;

    auto& materialManager = NLS_SERVICE(NLS::Core::MaterialManager);
    for (const auto& materialPath : state.materialLoadsByPath)
    {
        if (remainingSlots == 0u)
            return;

        auto* material = FindCachedMaterialByEquivalentPath(materialManager, materialPath);
        if (material == nullptr || !material->IsValid())
            continue;

        for (const auto& [_, texturePath] : material->GetTextureResourcePaths())
        {
            if (remainingSlots == 0u)
                return;
            if (texturePath.empty() ||
                FindCachedTextureByEquivalentPath(textureManager, texturePath) != nullptr ||
                textureManager.IsAsyncArtifactLoadFailed(texturePath))
            {
                continue;
            }

        const bool requested = TrackRendererResourceAsyncInterest(
            state,
            state.textureLoadsByPath,
            texturePath,
            !textureManager.IsAsyncArtifactLoadPending(texturePath),
            [&state, &textureManager, &texturePath]
            {
                    AcquireRendererResourceOwner(
                        state.ownerToken,
                        ResourceLifetimeResourceType::Texture,
                        texturePath);
                    (void)textureManager.RequestAsyncArtifact(texturePath, false);
                });
            if (textureManager.IsAsyncArtifactLoadPending(texturePath))
            {
                if (requested && state.stats)
                    ++state.stats->prewarmedTexturePaths;
                --remainingSlots;
            }
        }
    }
}

template<typename FrameBudgetExpired>
bool BindDeferredMaterialTextures(
    NLS::Render::Material& material,
    RendererResourceResolutionTask& task,
    RendererResourceResolutionState& state,
    const std::shared_ptr<RendererResourceResolutionStats>& stats,
    const FrameBudgetExpired& frameBudgetExpired,
    const bool requestMissingTextures,
    const bool blockOnPendingTextures)
{
    NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::BindMaterialTextures");
    if (!NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
        return true;

    const auto& texturePaths = material.GetTextureResourcePaths();
    if (texturePaths.empty())
        return true;

    (void)frameBudgetExpired;
    auto& textureManager = NLS_SERVICE(NLS::Core::TextureManager);
    size_t textureIndex = 0u;
    for (const auto& [uniformName, texturePath] : texturePaths)
    {
        if (textureIndex++ < task.nextTextureSlot)
            continue;

        auto* texture = FindBoundMaterialTexture(material, uniformName);
        if (texture != nullptr && texture->GetTextureHandle() == nullptr)
            texture = nullptr;
        if (texture == nullptr)
            texture = FindCachedTextureByEquivalentPath(textureManager, texturePath);
        if (!texture && requestMissingTextures)
        {
            TrackRendererResourceAsyncInterest(
                state,
                state.textureLoadsByPath,
                texturePath,
                !textureManager.IsAsyncArtifactLoadPending(texturePath) &&
                    !textureManager.IsAsyncArtifactLoadFailed(texturePath),
                [&textureManager, &texture, &texturePath, &state]
                {
                    AcquireRendererResourceOwner(
                        state.ownerToken,
                        ResourceLifetimeResourceType::Texture,
                        texturePath);
                    texture = textureManager.RequestAsyncArtifact(texturePath, false);
                });
        }
        if (!texture && blockOnPendingTextures && textureManager.IsAsyncArtifactLoadPending(texturePath))
        {
            task.nextTextureSlot = textureIndex;
            return false;
        }
        if (!texture && textureManager.IsAsyncArtifactLoadFailed(texturePath))
        {
            task.nextTextureSlot = textureIndex;
            if (blockOnPendingTextures)
            {
                if (stats)
                    ++stats->failedMaterialSlots;
                task.failed = true;
                state.failed = true;
                return true;
            }
            continue;
        }
        if (!texture)
        {
            task.nextTextureSlot = textureIndex;
            if (blockOnPendingTextures)
            {
                if (stats)
                    ++stats->failedMaterialSlots;
                task.failed = true;
                state.failed = true;
                return true;
            }
            continue;
        }

        if (texture)
            BindRendererResourceMaterialTextureParameter(material, uniformName, texture);
        task.nextTextureSlot = textureIndex;
    }

    return true;
}

bool BindTrackedRendererResourceTexturesFromLiveRoot(
    RendererResourceResolutionState& state)
{
    if (!state.instanceRoot ||
        !state.instanceRoot->IsAlive() ||
        !NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
    {
        return false;
    }

    auto& textureManager = NLS_SERVICE(NLS::Core::TextureManager);
    bool hasPendingTexture = false;
    ForEachMeshRendererInSubtree(
        *state.instanceRoot,
        [&state, &textureManager, &hasPendingTexture](NLS::Engine::MeshRenderer& meshRenderer)
        {
            const auto materialCount = meshRenderer.GetMaterials().size();
            for (size_t materialIndex = 0u; materialIndex < materialCount; ++materialIndex)
            {
                auto* material = meshRenderer.GetMaterialAtIndex(static_cast<uint32_t>(materialIndex));
                if (material == nullptr || !material->IsValid())
                    continue;

                for (const auto& [uniformName, texturePath] : material->GetTextureResourcePaths())
                {
                    if (texturePath.empty())
                        continue;

                    if (MaterialTextureParameterMatchesResourcePath(
                        *material,
                        uniformName,
                        texturePath,
                        textureManager))
                    {
                        continue;
                    }

                    if (NLS::Editor::BindCachedRendererResourceMaterialTexture(
                        *material,
                        uniformName,
                        texturePath,
                        textureManager))
                    {
                        continue;
                    }

                    NLS::Render::Texture2D* texture = nullptr;
                    TrackRendererResourceAsyncInterest(
                        state,
                        state.textureLoadsByPath,
                        texturePath,
                        !textureManager.IsAsyncArtifactLoadPending(texturePath) &&
                            !textureManager.IsAsyncArtifactLoadFailed(texturePath),
                        [&state, &textureManager, &texturePath, &texture]
                        {
                            AcquireRendererResourceOwner(
                                state.ownerToken,
                                ResourceLifetimeResourceType::Texture,
                                texturePath);
                            texture = textureManager.RequestAsyncArtifact(texturePath, false);
                        });

                    if (texture)
                        BindRendererResourceMaterialTextureParameter(*material, uniformName, texture);

                    if (MaterialTextureParameterMatchesResourcePath(
                        *material,
                        uniformName,
                        texturePath,
                        textureManager))
                        continue;

                    if (textureManager.IsAsyncArtifactLoadPending(texturePath) || texture != nullptr)
                        hasPendingTexture = true;
                }
            }
        });
    return hasPendingTexture;
}

template<typename FrameBudgetExpired>
bool BindDeferredMaterialPaths(
    NLS::Editor::EditorActions& actions,
    NLS::Engine::MeshRenderer& meshRenderer,
    RendererResourceResolutionTask& task,
    RendererResourceResolutionState& state,
    const std::shared_ptr<RendererResourceResolutionStats>& stats,
    const FrameBudgetExpired& frameBudgetExpired)
{
    NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::BindMaterialPaths");
    if (!meshRenderer.gameobject() || !meshRenderer.gameobject()->IsAlive())
        return true;

    if (!task.materialHintsApplied)
    {
        meshRenderer.SetMaterialPathHints(task.materialPaths);
        task.materialHintsApplied = true;
    }
    if (!NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>())
    {
        if (stats)
            stats->failedMaterialSlots += std::count_if(
                task.materialPaths.begin(),
                task.materialPaths.end(),
                [](const std::string& path)
                {
                    return !path.empty();
                });
        return true;
    }

    auto& materialManager = NLS_SERVICE(NLS::Core::MaterialManager);
    if (task.nextMaterialSlot >= task.materialPaths.size())
    {
        task.nextMaterialSlot = 0u;
    }

    size_t visitedSlots = 0u;
    while (task.nextMaterialSlot < task.materialPaths.size() &&
        visitedSlots < state.streamingBudget.materialPrewarmsPerFrame)
    {
        const auto index = task.nextMaterialSlot;
        ++visitedSlots;
        if (task.materialPaths[index].empty())
        {
            ++task.nextMaterialSlot;
            task.nextTextureSlot = 0u;
            continue;
        }

        auto* material = static_cast<NLS::Render::Material*>(nullptr);
        const auto materialReferences = meshRenderer.GetMaterialReferences();
        if (index < materialReferences.size())
        {
            if (auto* referencedMaterial = materialReferences[index].Get();
                referencedMaterial != nullptr &&
                referencedMaterial->IsValid())
            {
                material = referencedMaterial;
            }
        }
        if (material == nullptr)
            material = FindCachedMaterialByEquivalentPath(materialManager, task.materialPaths[index]);
        if (!material || !material->IsValid())
        {
            TrackRendererResourceAsyncInterest(
                state,
                state.materialLoadsByPath,
                task.materialPaths[index],
                !materialManager.IsAsyncArtifactLoadPending(task.materialPaths[index]) &&
                    !materialManager.IsAsyncArtifactLoadFailed(task.materialPaths[index]),
                [&materialManager, &material, &task, &state, index]
                {
                    AcquireRendererResourceOwner(
                        state.ownerToken,
                        ResourceLifetimeResourceType::Material,
                        task.materialPaths[index]);
                    material = materialManager.RequestAsyncArtifact(task.materialPaths[index], false);
                });
        }
        if ((!material || !material->IsValid()) &&
            materialManager.IsAsyncArtifactLoadPending(task.materialPaths[index]))
        {
            return false;
        }
        if ((!material || !material->IsValid()) &&
            materialManager.IsAsyncArtifactLoadFailed(task.materialPaths[index]))
        {
            if (stats)
                ++stats->failedMaterialSlots;
            ++task.nextMaterialSlot;
            task.nextTextureSlot = 0u;
            continue;
        }
        if (!material || !material->IsValid())
        {
            if (stats)
                ++stats->failedMaterialSlots;
            task.failed = true;
            state.failed = true;
            ++task.nextMaterialSlot;
            task.nextTextureSlot = 0u;
            return true;
        }

        const bool alreadyBound =
            meshRenderer.GetMaterialAtIndex(static_cast<uint32_t>(index)) == material;
        if (!alreadyBound)
        {
            meshRenderer.SetResolvedMaterialFromReference(static_cast<uint32_t>(index), *material);
            const bool materialBound =
                meshRenderer.GetMaterialAtIndex(static_cast<uint32_t>(index)) == material;
            if (!materialBound)
            {
                if (stats)
                    ++stats->failedMaterialSlots;
                task.failed = true;
                state.failed = true;
                ++task.nextMaterialSlot;
                task.nextTextureSlot = 0u;
                return true;
            }
            if (stats)
                ++stats->boundMaterialSlots;
        }

        const bool requestMissingTextures = true;
        const bool blockOnPendingTextures = !state.shareSceneLoadFrameBudget;
        if (!BindDeferredMaterialTextures(
                *material,
                task,
                state,
                stats,
                frameBudgetExpired,
                requestMissingTextures,
                blockOnPendingTextures))
            return false;
        if (task.failed)
        {
            state.failed = true;
            return true;
        }

        ++task.nextMaterialSlot;
        task.nextTextureSlot = 0u;

        if (task.nextMaterialSlot < task.materialPaths.size() &&
            frameBudgetExpired())
        {
            return false;
        }
    }

    return task.nextMaterialSlot >= task.materialPaths.size();
}

bool TransientMeshBuffersAreUploaded(const NLS::Render::Mesh& mesh)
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
                (!indexView.has_value() || indexView->explicitBuffer == nullptr)))
        {
            return false;
        }
    }
    return true;
}

bool BindDeferredMeshPath(
    NLS::Engine::MeshFilter& meshFilter,
    NLS::Engine::MeshRenderer& meshRenderer,
    RendererResourceResolutionTask& task,
    std::string* pendingReason = nullptr,
    const bool useBatchedGpuOnlyUpload = false)
{
    NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::BindMeshPath");
    const auto markPending = [pendingReason](const char* reason)
    {
        if (pendingReason != nullptr)
            *pendingReason = reason;
    };
    if (!meshFilter.gameobject() || !meshFilter.gameobject()->IsAlive())
    {
        return true;
    }

    if (meshFilter.GetMeshReference().Get() != nullptr && !meshFilter.HasResolvedTransientMesh())
    {
        meshRenderer.SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
        return true;
    }

    if (!NLS::Core::ServiceLocator::Contains<NLS::Core::MeshManager>())
    {
        meshFilter.SetModelPathHint(task.modelPath);
        meshRenderer.SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
        return true;
    }

    auto& meshManager = NLS_SERVICE(NLS::Core::MeshManager);
    if (!task.meshLoad)
    {
        NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::FindCachedMesh");
        if (auto* cached = FindCachedMeshByEquivalentPath(meshManager, task.modelPath))
        {
            meshFilter.SetResolvedMeshFromReference(cached);
            meshRenderer.SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
            return true;
        }
        markPending("mesh-load-null-and-cache-miss");
        return false;
    }

    {
        NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::FindCachedMesh");
        if (auto* cached = FindCachedMeshByEquivalentPath(meshManager, task.modelPath))
        {
            meshFilter.SetResolvedMeshFromReference(cached);
            meshRenderer.SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
            return true;
        }
    }

    std::shared_ptr<NLS::Render::Mesh> transientMesh;
    std::shared_ptr<const NLS::Render::MeshArtifactData> data;
    bool loadAccepted = true;
    bool loadFailed = false;
    bool loadCompleted = false;
    bool artifactMissing = false;
    {
        std::lock_guard lock(task.meshLoad->mutex);
        transientMesh = task.meshLoad->transientMesh;
        data = task.meshLoad->data;
        loadAccepted = task.meshLoad->accepted;
        loadFailed = task.meshLoad->failed;
        loadCompleted = task.meshLoad->completed;
        artifactMissing = task.meshLoad->artifactMissing;
    }

    // The worker publishes data and completion under the same mutex, but a
    // retry can reset completion while preserving an already decoded payload.
    // A usable payload is sufficient to bind and must not be stranded behind
    // the transient completion flag.
    if (!loadCompleted && !transientMesh && !data)
    {
        markPending("mesh-load-incomplete");
        return false;
    }

    if (loadFailed)
    {
        meshFilter.SetModelPathHint(task.modelPath);
        meshRenderer.SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
        task.failed = true;
        return true;
    }

    if (!loadAccepted)
    {
        markPending("mesh-load-rejected");
        return false;
    }
    if (artifactMissing && !transientMesh && !data)
    {
        markPending("mesh-artifact-missing");
        return false;
    }

    if (transientMesh)
    {
        meshFilter.SetResolvedTransientMeshFromReference(std::move(transientMesh));
    }
    else if (data)
    {
        if (auto* cached = FindCachedMeshByEquivalentPath(meshManager, task.modelPath))
        {
            meshFilter.SetResolvedMeshFromReference(cached);
        }
        else
        {
            NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::CreateTransientMesh");
            auto owner = std::shared_ptr<NLS::Render::Mesh>(
                new NLS::Render::Mesh(
                    data->vertices,
                    data->indices,
                    data->materialIndex,
                    useBatchedGpuOnlyUpload
                        ? NLS::Render::MeshBufferUploadMode::GpuOnly
                        : NLS::Render::MeshBufferUploadMode::CpuToGpu,
                    data->boundingSphere));
            {
                std::lock_guard lock(task.meshLoad->mutex);
                if (!task.meshLoad->transientMesh)
                {
                    task.meshLoad->transientMesh = owner;
                    task.meshLoad->data.reset();
                }
                else
                {
                    owner = task.meshLoad->transientMesh;
                }
            }
            if (owner)
            {
                meshFilter.SetResolvedTransientMeshFromReference(std::move(owner));
            }
            else
            {
                meshFilter.SetModelPathHint(task.modelPath);
                task.failed = true;
            }
        }
    }
    else
    {
        meshFilter.SetModelPathHint(task.modelPath);
        task.failed = true;
    }
    meshRenderer.SetFrustumBehaviour(NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
    return true;
}

struct CachedRuntimeMaterialBinding
{
    size_t slot = 0u;
    std::string materialPath;
    NLS::Render::Material* material = nullptr;
    std::vector<std::tuple<std::string, std::string, NLS::Render::Texture2D*>> textures;
};

struct CachedRuntimeRendererBinding
{
    NLS::Engine::GameObject* object = nullptr;
    NLS::Engine::MeshFilter* meshFilter = nullptr;
    NLS::Engine::MeshRenderer* meshRenderer = nullptr;
    std::string meshPath;
    NLS::Core::MeshManager::Mesh* mesh = nullptr;
    NLS::Array<std::string> materialPaths;
    std::vector<CachedRuntimeMaterialBinding> materials;
};

bool TryCollectCachedRuntimeMaterialBinding(
    const NLS::Engine::MeshRenderer& meshRenderer,
    const RendererResourceResolutionTask& task,
    NLS::Core::MaterialManager& materialManager,
    NLS::Core::TextureManager* textureManager,
    std::unordered_map<std::string, NLS::Render::Material*>& cachedRuntimeMaterialsByPath,
    std::unordered_map<std::string, NLS::Render::Texture2D*>& cachedRuntimeTexturesByPath,
    CachedRuntimeRendererBinding& binding,
    std::string* failureReason = nullptr)
{
    binding.materialPaths = task.materialPaths;

    const auto materialReferences = meshRenderer.GetMaterialReferences();
    for (size_t index = 0u; index < task.materialPaths.size(); ++index)
    {
        const auto& materialPath = task.materialPaths[index];
        if (materialPath.empty())
            continue;

        auto* material = static_cast<NLS::Render::Material*>(nullptr);
        if (index < materialReferences.size())
        {
            if (auto* referencedMaterial = materialReferences[index].Get();
                referencedMaterial != nullptr &&
                referencedMaterial->IsValid())
            {
                material = referencedMaterial;
            }
        }
        if (material == nullptr)
        {
            const auto materialCacheKey = NormalizePreviewResourcePathKey(materialPath);
            const auto foundMaterial = cachedRuntimeMaterialsByPath.find(materialCacheKey);
            if (foundMaterial != cachedRuntimeMaterialsByPath.end())
            {
                material = foundMaterial->second;
            }
            else
            {
                material = FindCachedMaterialByEquivalentPath(materialManager, materialPath);
                cachedRuntimeMaterialsByPath.emplace(materialCacheKey, material);
            }
        }
        if (!material || !material->IsValid())
        {
            if (failureReason)
                *failureReason = "material not cached: " + materialPath;
            return false;
        }

        CachedRuntimeMaterialBinding materialBinding;
        materialBinding.slot = index;
        materialBinding.materialPath = materialPath;
        materialBinding.material = material;
        for (const auto& [uniformName, texturePath] : material->GetTextureResourcePaths())
        {
            if (texturePath.empty())
                continue;
            if (!textureManager)
            {
                if (failureReason)
                    *failureReason = "texture manager unavailable";
                return false;
            }

            const auto textureCacheKey = NormalizePreviewResourcePathKey(texturePath);
            auto* texture = static_cast<NLS::Render::Texture2D*>(nullptr);
            const auto foundTexture = cachedRuntimeTexturesByPath.find(textureCacheKey);
            if (foundTexture != cachedRuntimeTexturesByPath.end())
            {
                texture = foundTexture->second;
            }
            else
            {
                texture = FindCachedTextureByEquivalentPath(*textureManager, texturePath);
                cachedRuntimeTexturesByPath.emplace(textureCacheKey, texture);
            }
            if (!texture)
            {
                if (failureReason)
                    *failureReason = "texture not cached: " + texturePath;
                return false;
            }
            materialBinding.textures.emplace_back(uniformName, texturePath, texture);
        }
        binding.materials.push_back(std::move(materialBinding));
    }

    return true;
}

struct CachedRendererResourceBindingBatch
{
    size_t boundMeshTasks = 0u;
    size_t boundMaterialTasks = 0u;
    size_t unboundMeshTasks = 0u;
    size_t unboundMaterialTasks = 0u;
    std::string firstFailureReason;

    [[nodiscard]] bool BoundAnything() const
    {
        return boundMeshTasks != 0u || boundMaterialTasks != 0u;
    }

    [[nodiscard]] bool FullyBound() const
    {
        return unboundMeshTasks == 0u && unboundMaterialTasks == 0u;
    }
};

CachedRendererResourceBindingBatch TryBindAvailablePrefabInstanceCachedRendererResources(
    std::vector<RendererResourceResolutionTask>& meshTasks,
    std::vector<RendererResourceResolutionTask>& materialTasks,
    const RendererResourceLiveObjectIndex& liveObjects,
    const std::string& sceneOwnerToken)
{
    CachedRendererResourceBindingBatch result;
    result.unboundMeshTasks = meshTasks.size();
    result.unboundMaterialTasks = materialTasks.size();
    if (meshTasks.empty() && materialTasks.empty())
        return result;
    if (!NLS::Core::ServiceLocator::Contains<NLS::Core::MeshManager>() ||
        !NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>())
    {
        result.firstFailureReason = "mesh or material manager unavailable";
        return result;
    }

    auto& meshManager = NLS_SERVICE(NLS::Core::MeshManager);
    auto& materialManager = NLS_SERVICE(NLS::Core::MaterialManager);
    auto* textureManager = NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>()
        ? &NLS_SERVICE(NLS::Core::TextureManager)
        : nullptr;

    std::unordered_map<NLS::Engine::ObjectId, CachedRuntimeRendererBinding> bindingsBySourceObject;
    bindingsBySourceObject.reserve(meshTasks.size() + materialTasks.size());
    std::unordered_map<std::string, NLS::Core::MeshManager::Mesh*> cachedRuntimeMeshesByPath;
    std::unordered_map<std::string, NLS::Render::Material*> cachedRuntimeMaterialsByPath;
    std::unordered_map<std::string, NLS::Render::Texture2D*> cachedRuntimeTexturesByPath;
    cachedRuntimeMeshesByPath.reserve(meshTasks.size());
    cachedRuntimeMaterialsByPath.reserve(materialTasks.size());

    std::vector<RendererResourceResolutionTask> unboundMeshTasks;
    unboundMeshTasks.reserve(meshTasks.size());
    for (auto& task : meshTasks)
    {
        if (task.kind != RendererResourceResolutionTaskKind::Mesh || task.modelPath.empty())
        {
            ++result.boundMeshTasks;
            continue;
        }

        const auto foundObject = liveObjects.objectsBySourceId.find(task.sourceObject);
        auto* object = foundObject != liveObjects.objectsBySourceId.end() ? foundObject->second : nullptr;
        if (!object || !object->IsAlive())
        {
            if (result.firstFailureReason.empty())
                result.firstFailureReason = "mesh source object unavailable";
            unboundMeshTasks.push_back(std::move(task));
            continue;
        }

        auto* meshFilter = object->GetComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>();
        if (!meshFilter || !meshRenderer)
        {
            if (result.firstFailureReason.empty())
                result.firstFailureReason = "mesh components unavailable";
            unboundMeshTasks.push_back(std::move(task));
            continue;
        }

        const auto meshCacheKey = NormalizePreviewResourcePathKey(task.modelPath);
        auto* mesh = static_cast<NLS::Core::MeshManager::Mesh*>(nullptr);
        const auto foundMesh = cachedRuntimeMeshesByPath.find(meshCacheKey);
        if (foundMesh != cachedRuntimeMeshesByPath.end())
        {
            mesh = foundMesh->second;
        }
        else
        {
            mesh = FindCachedMeshByEquivalentPath(meshManager, task.modelPath);
            cachedRuntimeMeshesByPath.emplace(meshCacheKey, mesh);
        }
        if (!mesh)
        {
            if (result.firstFailureReason.empty())
                result.firstFailureReason = "mesh not cached: " + task.modelPath;
            unboundMeshTasks.push_back(std::move(task));
            continue;
        }

        auto& binding = bindingsBySourceObject[task.sourceObject];
        binding.object = object;
        binding.meshFilter = meshFilter;
        binding.meshRenderer = meshRenderer;
        binding.meshPath = task.modelPath;
        binding.mesh = mesh;
        ++result.boundMeshTasks;
    }
    meshTasks = std::move(unboundMeshTasks);

    std::vector<RendererResourceResolutionTask> unboundMaterialTasks;
    unboundMaterialTasks.reserve(materialTasks.size());
    for (auto& task : materialTasks)
    {
        if (task.kind != RendererResourceResolutionTaskKind::Material)
        {
            ++result.boundMaterialTasks;
            continue;
        }

        const auto foundObject = liveObjects.objectsBySourceId.find(task.sourceObject);
        auto* object = foundObject != liveObjects.objectsBySourceId.end() ? foundObject->second : nullptr;
        if (!object || !object->IsAlive())
        {
            if (result.firstFailureReason.empty())
                result.firstFailureReason = "material source object unavailable";
            unboundMaterialTasks.push_back(std::move(task));
            continue;
        }

        auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>();
        if (!meshRenderer)
        {
            if (result.firstFailureReason.empty())
                result.firstFailureReason = "material renderer unavailable";
            unboundMaterialTasks.push_back(std::move(task));
            continue;
        }

        auto& binding = bindingsBySourceObject[task.sourceObject];
        binding.object = object;
        binding.meshRenderer = meshRenderer;
        const size_t priorMaterialBindingCount = binding.materials.size();
        const auto priorMaterialPaths = binding.materialPaths;
        std::string materialFailureReason;
        if (!TryCollectCachedRuntimeMaterialBinding(
                *meshRenderer,
                task,
                materialManager,
                textureManager,
                cachedRuntimeMaterialsByPath,
                cachedRuntimeTexturesByPath,
                binding,
                &materialFailureReason))
        {
            binding.materials.resize(priorMaterialBindingCount);
            binding.materialPaths = priorMaterialPaths;
            if (result.firstFailureReason.empty())
                result.firstFailureReason = std::move(materialFailureReason);
            unboundMaterialTasks.push_back(std::move(task));
            continue;
        }
        ++result.boundMaterialTasks;
    }
    materialTasks = std::move(unboundMaterialTasks);

    for (auto& [_, binding] : bindingsBySourceObject)
    {
        if (!sceneOwnerToken.empty())
        {
            if (binding.mesh && !binding.meshPath.empty())
            {
                AcquireRendererResourceOwner(
                    sceneOwnerToken,
                    ResourceLifetimeResourceType::Mesh,
                    binding.meshPath);
            }
            for (const auto& materialBinding : binding.materials)
            {
                if (materialBinding.material && !materialBinding.materialPath.empty())
                {
                    AcquireRendererResourceOwner(
                        sceneOwnerToken,
                        ResourceLifetimeResourceType::Material,
                        materialBinding.materialPath);
                }
                for (const auto& [_, texturePath, texture] : materialBinding.textures)
                {
                    if (texture && !texturePath.empty())
                    {
                        AcquireRendererResourceOwner(
                            sceneOwnerToken,
                            ResourceLifetimeResourceType::Texture,
                            texturePath);
                    }
                }
            }
        }

        if (binding.meshFilter && binding.mesh && binding.meshFilter->GetMeshReference().Get() != binding.mesh)
            binding.meshFilter->SetResolvedMeshFromReference(binding.mesh);
        if (binding.meshRenderer)
        {
            if (!binding.materialPaths.empty())
                binding.meshRenderer->SetMaterialPathHints(binding.materialPaths);
            for (auto& materialBinding : binding.materials)
            {
                for (const auto& [uniformName, _, texture] : materialBinding.textures)
                    materialBinding.material->Set<NLS::Render::Texture2D*>(uniformName, texture);
                const auto materialSlot = static_cast<uint32_t>(materialBinding.slot);
                if (binding.meshRenderer->GetMaterialAtIndex(materialSlot) != materialBinding.material)
                {
                    binding.meshRenderer->SetResolvedMaterialFromReference(
                        materialSlot,
                        *materialBinding.material);
                }
            }
            if (binding.meshRenderer->GetFrustumBehaviour() !=
                NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL)
            {
                binding.meshRenderer->SetFrustumBehaviour(
                    NLS::Engine::MeshRenderer::EFrustumBehaviour::CULL_MODEL);
            }
            if (binding.meshRenderer->IsTransientRenderingSuppressed())
                binding.meshRenderer->SetTransientRenderingSuppressed(false);
        }
    }

    result.unboundMeshTasks = meshTasks.size();
    result.unboundMaterialTasks = materialTasks.size();
    return result;
}

bool TryBindPrefabInstanceCachedRendererResources(
    const std::vector<RendererResourceResolutionTask>& meshTasks,
    const std::vector<RendererResourceResolutionTask>& materialTasks,
    const RendererResourceLiveObjectIndex& liveObjects,
    const std::string& sceneOwnerToken,
    std::string* failureReason = nullptr)
{
    if (meshTasks.empty() && materialTasks.empty())
        return false;

    auto remainingMeshTasks = meshTasks;
    auto remainingMaterialTasks = materialTasks;
    const auto result = TryBindAvailablePrefabInstanceCachedRendererResources(
        remainingMeshTasks,
        remainingMaterialTasks,
        liveObjects,
        sceneOwnerToken);
    if (!result.FullyBound())
    {
        if (failureReason != nullptr)
            *failureReason = result.firstFailureReason;
        return false;
    }
    return true;
}

bool IsMeshTaskAlreadyCached(const RendererResourceResolutionTask& task)
{
    if (task.kind != RendererResourceResolutionTaskKind::Mesh || task.modelPath.empty())
        return false;

    if (!NLS::Core::ServiceLocator::Contains<NLS::Core::MeshManager>())
        return false;

    auto& meshManager = NLS_SERVICE(NLS::Core::MeshManager);
    return FindCachedMeshByEquivalentPath(meshManager, task.modelPath) != nullptr;
}

template<typename FrameBudgetExpired>
bool RunRendererResourceResolutionTask(
    NLS::Editor::EditorActions& actions,
    const NLS::Editor::PrefabInstanceRecord& instance,
    RendererResourceResolutionTask& task,
    RendererResourceResolutionState& state,
    const std::unordered_map<NLS::Engine::ObjectId, NLS::Engine::GameObject*>& liveObjectsBySourceId,
    const std::shared_ptr<RendererResourceResolutionStats>& stats,
    const FrameBudgetExpired& frameBudgetExpired,
    const bool useBatchedGpuOnlyUpload = false)
{
    NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::Task");
    auto* object = ResolveLiveTaskObject(liveObjectsBySourceId, task);
    if (!object)
        return true;

    switch (task.kind)
    {
    case RendererResourceResolutionTaskKind::Mesh:
    {
        auto* meshFilter = object->GetComponent<NLS::Engine::MeshFilter>();
        auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>();
        if (!meshFilter || !meshRenderer)
            return true;

        std::string pendingReason;
        const bool completed = BindDeferredMeshPath(
            *meshFilter,
            *meshRenderer,
            task,
            &pendingReason,
            useBatchedGpuOnlyUpload);
        if (!completed)
        {
            state.lastMeshBindPendingPath = task.modelPath;
            state.lastMeshBindPendingReason = std::move(pendingReason);
        }
        if (completed && stats)
        {
            if (MeshFilterHasBoundMeshWithoutResolving(*meshFilter))
                ++stats->boundMeshTasks;
            else
                ++stats->failedMeshTasks;
        }
        if (completed)
            TryRevealRendererResourceResolutionObject(state, *object);
        return completed;
    }
    case RendererResourceResolutionTaskKind::Material:
    {
        auto* meshRenderer = object->GetComponent<NLS::Engine::MeshRenderer>();
        if (!meshRenderer)
            return true;

        const bool completed = BindDeferredMaterialPaths(actions, *meshRenderer, task, state, stats, frameBudgetExpired);
        TryRevealRendererResourceResolutionObject(state, *object);
        if (completed && stats)
            ++stats->completedMaterialTasks;
        return completed;
    }
    default:
        return true;
    }
}

namespace
{
    struct ForegroundMeshLoadPayload
    {
        std::function<void()> task;
        std::atomic_bool claimed{false};
    };

    void RunForegroundMeshLoad(void* userData)
    {
        auto* payload = static_cast<ForegroundMeshLoadPayload*>(userData);
        if (payload == nullptr || payload->claimed.exchange(true))
            return;
        auto task = std::move(payload->task);
        delete payload;
        task();
    }

    void CancelForegroundMeshLoad(void* userData)
    {
        auto* payload = static_cast<ForegroundMeshLoadPayload*>(userData);
        if (payload != nullptr && !payload->claimed.exchange(true))
            delete payload;
    }

    // Scene-load mesh artifacts are pure CPU/IO parse work; the foreground
    // compute pool has far more workers than the isolated background queue,
    // and its capacity (256 in-flight) is already bounded by the resolution
    // step's own scheduling caps. Ownership follows the tracker pattern:
    // on scheduling failure the caller still owns the payload.
    bool TryScheduleForegroundMeshLoad(std::function<void()> task)
    {
        auto* payload = new ForegroundMeshLoadPayload{std::move(task)};
        NLS::Base::JobScheduleDesc desc;
        desc.function = &RunForegroundMeshLoad;
        desc.userData = payload;
        desc.cancelFunction = &CancelForegroundMeshLoad;
        desc.cancelUserData = payload;
        desc.priority = NLS::Base::JobPriority::High;
        desc.debugName = "SceneLoadMeshArtifact";
        const auto handle = NLS::Base::ScheduleJob(desc);
        if (handle.id == 0u)
        {
            CancelForegroundMeshLoad(payload);
            return false;
        }
        return true;
    }
}

bool StartMeshArtifactLoad(
    NLS::Editor::EditorActions& actions,
    RendererResourceResolutionTask& task,
    RendererResourceResolutionState& resolutionState)
{
    if (task.kind != RendererResourceResolutionTaskKind::Mesh)
        return false;

    const std::string sharedPathKey = resolutionState.shareMeshArtifactLoads
        ? NormalizePreviewResourcePathKey(task.modelPath)
        : std::string {};

    if (task.meshLoad)
    {
        std::lock_guard lock(task.meshLoad->mutex);
        if (!task.meshLoad->completed)
            return false;
        if (!task.meshLoad->artifactMissing && task.meshLoad->accepted)
            return false;
        if (!MeshArtifactRetryReady(*task.meshLoad))
            return false;
    }

    {
        std::lock_guard lock(resolutionState.asyncLoadsMutex);
        const auto existingLoad = resolutionState.meshLoadsByPath.find(task.modelPath);
        if (existingLoad != resolutionState.meshLoadsByPath.end())
        {
            task.meshLoad = existingLoad->second;
            return false;
        }

        if (!task.meshLoad)
        {
            if (!sharedPathKey.empty())
                task.meshLoad = FindSharedSceneLoadMeshArtifactLoad(sharedPathKey);
        }
        if (!task.meshLoad)
        {
            if (!sharedPathKey.empty() &&
                !SharedSceneLoadMeshArtifactLoadCapacityAvailable(
                    resolutionState.streamingBudget.maxSharedSceneLoadMeshLoads))
            {
                return false;
            }
            task.meshLoad = std::make_shared<MeshArtifactLoadState>();
        }
        resolutionState.meshLoadsByPath.emplace(task.modelPath, task.meshLoad);
    }

    auto state = task.meshLoad;
    bool shouldStartBackgroundLoad = true;
    {
        std::lock_guard lock(state->mutex);
        if (state->sharedAcrossSceneLoad && !state->completed)
            shouldStartBackgroundLoad = false;
        else if (state->sharedAcrossSceneLoad && state->completed && !state->artifactMissing && state->accepted)
            shouldStartBackgroundLoad = false;
    }
    if (!shouldStartBackgroundLoad)
        return false;

    auto path = task.modelPath;
    {
        std::lock_guard lock(state->mutex);
        state->completed = false;
        state->accepted = true;
        state->failed = false;
        state->artifactMissing = false;
        if (!sharedPathKey.empty())
            state->sharedAcrossSceneLoad = true;
    }
    if (!sharedPathKey.empty())
        RegisterSharedSceneLoadMeshArtifactLoad(sharedPathKey, state);
    auto loadMeshArtifact =
        [state, path = std::move(path)]
        {
            std::optional<NLS::Render::MeshArtifactData> data;
            bool artifactExists = false;
            try
            {
                std::filesystem::path artifactPath = path;
                if (!artifactPath.is_absolute() &&
                    NLS::Core::ServiceLocator::Contains<NLS::Core::MeshManager>())
                {
                    artifactPath = NLS::Core::MeshManager::ResolveResourcePath(path);
                }

                artifactExists = NLS::Core::FilesystemQuery::IsRegularFile(artifactPath).value;
                if (artifactExists)
                    data = NLS::Render::LoadMeshArtifact(artifactPath, state->cancelled.get());
            }
            catch (const std::exception& exception)
            {
                NLS_LOG_ERROR(std::string("Renderer mesh artifact load failed: ") + path + " error=" + exception.what());
            }
            catch (...)
            {
                NLS_LOG_ERROR("Renderer mesh artifact load failed: " + path + " error=unknown");
            }

            std::lock_guard lock(state->mutex);
            if (state->cancelled && state->cancelled->load(std::memory_order_acquire))
            {
                state->data.reset();
                state->transientMesh.reset();
                state->failed = true;
            }
            else if (data.has_value())
            {
                state->data = std::make_shared<NLS::Render::MeshArtifactData>(std::move(*data));
                state->failed = false;
                state->artifactMissing = false;
                state->retryCount = 0u;
                state->firstRetryTime = {};
                state->nextRetryTime = {};
            }
            else
            {
                state->data.reset();
                if (!artifactExists)
                {
                    MarkMeshArtifactLoadMissingRetryOrFailed(*state);
                }
                else
                {
                    state->failed = true;
                    state->artifactMissing = false;
                }
            }
            state->completed = true;
        };
    bool accepted = false;
    if (resolutionState.shareSceneLoadFrameBudget)
    {
        // Scene-load mesh artifacts are opportunistic while the editor has
        // spare background capacity, but they are still required to finish
        // renderer-resource resolution. Falling back to the required queue
        // prevents a full opportunistic queue from stranding the task in
        // in-flight retry forever, which also keeps resident thumbnails from
        // remaining permanently partial. The foreground compute pool is tried
        // first: it has far more workers than the background I/O queue, and
        // these loads are CPU parse work with no render-thread affinity.
        accepted = TryScheduleForegroundMeshLoad(
            std::function<void()>(loadMeshArtifact));
        if (!accepted)
        {
            accepted = actions.TrackOpportunisticBackgroundTask(
                loadMeshArtifact,
                NLS::Base::JobPriority::High);
        }
        if (!accepted)
            accepted = actions.TrackBackgroundTask(
                std::move(loadMeshArtifact),
                NLS::Base::JobPriority::High);
    }
    else
    {
        accepted = actions.TrackBackgroundTask(
            std::move(loadMeshArtifact),
            NLS::Base::JobPriority::High);
    }
    if (!accepted)
    {
        {
            std::lock_guard loadLock(state->mutex);
            state->accepted = false;
            state->failed = false;
            state->artifactMissing = false;
            state->completed = true;
            state->nextRetryTime = ComputeNextMeshArtifactRetryTime(state->retryCount);
            ++state->retryCount;
        }
        {
            std::lock_guard loadsLock(resolutionState.asyncLoadsMutex);
            const auto found = resolutionState.meshLoadsByPath.find(task.modelPath);
            if (found != resolutionState.meshLoadsByPath.end() && found->second == state)
                resolutionState.meshLoadsByPath.erase(found);
        }
        return false;
    }
    return true;
}

	enum class RendererResourceResolutionTaskPopPreference
	{
		Fifo,
		Mesh,
		Material
	};

	std::optional<RendererResourceResolutionTask> PopNextRemainingTask(
	    std::deque<RendererResourceResolutionTask>& tasks,
	    RendererResourceResolutionTaskPopPreference preference)
	{
	    if (tasks.empty())
	        return std::nullopt;

    const auto selectAndPop = [&tasks](const auto predicate)
        -> std::optional<RendererResourceResolutionTask>
    {
        auto found = std::find_if(tasks.begin(), tasks.end(), predicate);
        if (found == tasks.end())
            return std::nullopt;

        RendererResourceResolutionTask task = std::move(*found);
        tasks.erase(found);
        return task;
    };

	    if (preference == RendererResourceResolutionTaskPopPreference::Mesh)
	    {
	        if (auto task = selectAndPop(
	            [](const RendererResourceResolutionTask& candidate)
	            {
	                return candidate.kind == RendererResourceResolutionTaskKind::Mesh;
	            }))
	        {
	            return task;
	        }
	    }

	    if (preference == RendererResourceResolutionTaskPopPreference::Material)
	    {
	        if (auto task = selectAndPop(
	            [](const RendererResourceResolutionTask& candidate)
            {
                return candidate.kind == RendererResourceResolutionTaskKind::Material;
            }))
        {
            return task;
        }
        return std::nullopt;
    }

    RendererResourceResolutionTask task = std::move(tasks.front());
    tasks.pop_front();
    return task;
}

std::string RendererResourceResolutionSourceKey(
    const RendererResourceResolutionTask& task)
{
    return task.sourceObject.IsValid()
        ? task.sourceObject.GetGuid().ToString()
        : std::string {};
}

std::deque<RendererResourceResolutionTask> BuildRendererResourceResolutionTaskQueue(
    std::vector<RendererResourceResolutionTask>& meshTasks,
    std::vector<RendererResourceResolutionTask>& materialTasks)
{
    std::vector<std::string> meshSourceKeys;
    meshSourceKeys.reserve(meshTasks.size());
    for (const auto& task : meshTasks)
        meshSourceKeys.push_back(RendererResourceResolutionSourceKey(task));

    std::vector<std::string> materialSourceKeys;
    materialSourceKeys.reserve(materialTasks.size());
    for (const auto& task : materialTasks)
        materialSourceKeys.push_back(RendererResourceResolutionSourceKey(task));

    auto plan = NLS::Editor::PlanRendererResourceResolutionQueue(
        meshSourceKeys,
        materialSourceKeys);

    std::deque<RendererResourceResolutionTask> tasks;
    for (const auto& entry : plan)
    {
        if (entry.kind == NLS::Editor::RendererResourceResolutionQueueTaskKind::Mesh)
        {
            if (entry.sourceIndex < meshTasks.size())
                tasks.push_back(std::move(meshTasks[entry.sourceIndex]));
        }
        else if (entry.sourceIndex < materialTasks.size())
        {
            tasks.push_back(std::move(materialTasks[entry.sourceIndex]));
        }
    }
    return tasks;
}

void RunRendererResourceResolutionStep(
    NLS::Editor::EditorActions& actions,
    const std::shared_ptr<RendererResourceResolutionState>& state)
{
    NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::Step");
    const auto stepStart = std::chrono::steady_clock::now();

    auto& tracker = actions.GetContext().importProgressTracker;
    state->renderContentChangedThisStep = false;
    auto scheduleNextStep = [&actions, state]
    {
        LogSceneLoadRendererResourceResolutionDiagnostics(*state, "progress");
        actions.DelayAction(
            [&actions, state]
            {
                RunRendererResourceResolutionStep(actions, state);
            },
            1);
    };

    const auto frameStart = std::chrono::steady_clock::now();
    size_t boundTasksThisFrame = 0u;
    size_t processedTasksThisFrame = 0u;
    size_t polledInFlightTasksThisFrame = 0u;
    size_t meshBindsThisFrame = 0u;
    size_t scheduledTasksThisFrame = 0u;

    // GPU uploads (mesh binds below) run on an independent 2ms / ring-buffer slice,
    // separate from the main-thread frame budget that gates task processing.
    // Bind and byte counts are metered into the resolution stats and ready log.
    const auto gpuUploadStart = std::chrono::steady_clock::now();
    size_t gpuUploadBytesThisStep = 0u;
    size_t gpuBindsThisStep = 0u;
    bool batchGpuUploadActive = false;
    struct BatchCreatedMeshRecord
    {
        NLS::Engine::MeshFilter* meshFilter = nullptr;
        std::shared_ptr<NLS::Render::Mesh> mesh;
        std::string modelPath;
    };
    std::vector<BatchCreatedMeshRecord> batchCreatedMeshes;
    auto accountMeshGpuUpload = [&state, &gpuUploadBytesThisStep, &gpuBindsThisStep,
        &batchGpuUploadActive, &batchCreatedMeshes](
        const RendererResourceResolutionTask& task)
    {
        size_t uploadBytes = 0u;
        std::shared_ptr<NLS::Render::Mesh> createdTransientMesh;
        if (task.meshLoad != nullptr)
        {
            std::lock_guard loadLock(task.meshLoad->mutex);
            if (task.meshLoad->data != nullptr)
            {
                uploadBytes = task.meshLoad->data->vertices.size() * sizeof(NLS::Render::Vertex) +
                    task.meshLoad->data->indices.size() * sizeof(uint32_t);
            }
            else if (task.meshLoad->transientMesh != nullptr)
            {
                // Binding releases the decoded payload after transient creation;
                // the resident mesh still carries the uploaded element counts.
                uploadBytes = task.meshLoad->transientMesh->GetVertexCount() * sizeof(NLS::Render::Vertex) +
                    task.meshLoad->transientMesh->GetIndexCount() * sizeof(uint32_t);
            }
            createdTransientMesh = task.meshLoad->transientMesh;
        }
        gpuUploadBytesThisStep += uploadBytes;
        ++gpuBindsThisStep;
        if (state->stats != nullptr)
        {
            ++state->stats->gpuUploadBinds;
            state->stats->gpuUploadBytes += uploadBytes;
        }
        if (batchGpuUploadActive && createdTransientMesh != nullptr)
        {
            if (const auto foundObject = state->liveObjects.objectsBySourceId.find(task.sourceObject);
                foundObject != state->liveObjects.objectsBySourceId.end() && foundObject->second != nullptr)
            {
                if (auto* meshFilter = foundObject->second->GetComponent<NLS::Engine::MeshFilter>())
                {
                    batchCreatedMeshes.push_back(
                        BatchCreatedMeshRecord{meshFilter, std::move(createdTransientMesh), task.modelPath});
                }
            }
        }
    };
    auto gpuUploadBudgetExhausted = [&actions, &state, &gpuUploadStart, &gpuUploadBytesThisStep, &gpuBindsThisStep]
    {
        if (gpuBindsThisStep == 0u)
            return false;
        // Before the editor window shows there is no rendered frame to protect;
        // the shared frame budget still bounds the step, so the 2ms upload
        // slice (sized for 60fps frames) would only throttle startup binds.
        if (!actions.GetContext().IsEditorWindowShown())
            return false;
        return NLS::Editor::IsGpuUploadBudgetExhausted(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - gpuUploadStart),
            state->streamingBudget.gpuUploadBudget,
            gpuUploadBytesThisStep,
            state->streamingBudget.gpuRingBufferBytes);
    };

    // Keep the splash label naming the item currently being resolved so long
    // bind sequences never look stalled. No-op once the splash is hidden.
    auto lastItemReportTime = std::chrono::steady_clock::time_point {};
    auto reportCurrentResolutionItem = [&actions, &state, &lastItemReportTime](
        const RendererResourceResolutionTask& task)
    {
        const auto now = std::chrono::steady_clock::now();
        if (lastItemReportTime != std::chrono::steady_clock::time_point {} &&
            now - lastItemReportTime < std::chrono::milliseconds(100))
        {
            return;
        }
        lastItemReportTime = now;

        std::string objectName;
        if (const auto found = state->liveObjects.objectsBySourceId.find(task.sourceObject);
            found != state->liveObjects.objectsBySourceId.end() && found->second != nullptr)
        {
            objectName = found->second->GetName();
        }
        const std::string counter =
            " (" + std::to_string(state->completedTasks + 1u) +
            "/" + std::to_string(state->totalTasks) + ")";
        const std::string itemDetail = task.kind == RendererResourceResolutionTaskKind::Mesh
            ? "Loading mesh " + (objectName.empty() ? std::string {"..."} : objectName) + counter
            : "Loading material " + (objectName.empty() ? std::string {"..."} : objectName) + counter;
        const float taskFraction = state->totalTasks > 0u
            ? static_cast<float>(state->completedTasks) / static_cast<float>(state->totalTasks)
            : 0.0f;
        actions.GetContext().PresentStartupProgressFrame(
            "Preparing startup scene resources",
            0.90f + 0.09f * taskFraction,
            itemDetail);
    };

    auto finishCancelled = [&actions, &tracker, &state](const bool restoreRootVisibility)
    {
        state->cancelled.store(true, std::memory_order_release);
        state->completed.store(true, std::memory_order_release);
        CancelRendererResourceMeshLoads(*state);
        CancelRendererResourceMaterialAndTextureInterests(*state);
        if (restoreRootVisibility)
            RestoreRendererResourceResolutionRootVisibility(*state);
        if (state->scene)
            state->scene->MarkRenderContentChanged();
        actions.ReleaseGameObjectDestroyedListener(state->destroyedListener);
        state->destroyedListener = InvalidListenerID;
        ReleasePrefabInstanceResourceOwnersFromLocatedRegistry(state->ownerToken);
        RefreshPrefabPendingResourcePresentation(actions, state->prefabAssetId);
        actions.ScheduleImportedResourceTrim();
        tracker.FinishJob(
            state->job,
            NLS::Editor::ImportJobTerminalStatus::Cancelled,
            {});
    };

    auto finishFailed = [&actions, &tracker, &state]
    {
        state->cancelled.store(true, std::memory_order_release);
        state->completed.store(true, std::memory_order_release);
        CancelRendererResourceMeshLoads(*state);
        CancelRendererResourceMaterialAndTextureInterests(*state);
        RollbackFailedRendererResourceResolutionRoot(actions, *state);
        if (state->scene)
            state->scene->MarkRenderContentChanged();
        actions.ReleaseGameObjectDestroyedListener(state->destroyedListener);
        state->destroyedListener = InvalidListenerID;
        ReleasePrefabInstanceResourceOwnersFromLocatedRegistry(state->ownerToken);
        RefreshPrefabPendingResourcePresentation(actions, state->prefabAssetId);
        actions.ScheduleImportedResourceTrim();
        tracker.ReportProgress(state->job, NLS::Editor::ImportPhase::Postprocess, 1.0, "Renderer resource resolution failed");
        tracker.FinishJob(
            state->job,
            NLS::Editor::ImportJobTerminalStatus::Failed,
            {});
    };

    if (state->cancelled.load(std::memory_order_acquire))
    {
        NLS_LOG_INFO("Cancelled renderer resource resolution because the prefab instance was destroyed");
        finishCancelled(true);
        return;
    }

    auto* liveInstance = ResolveLivePrefabInstance(actions, *state);
    if (!liveInstance)
    {
        NLS_LOG_INFO("Cancelled renderer resource resolution because the prefab instance is no longer live");
        finishCancelled(true);
        return;
    }

    auto publishResidentLiveResources = [&actions, &state, liveInstance]
    {
        auto& context = actions.GetContext();
        if (context.residentPrefabPreviewRegistry == nullptr)
            return;

        // Publishing the live-prefab preview walks the whole instance, so keep it off the
        // scene-load resolution path; publish once when everything is bound.
        if (state->shareSceneLoadFrameBudget &&
            state->completedTasks < state->totalTasks)
            return;

        const auto now = std::chrono::steady_clock::now();
        if (state->lastResidentLiveResourcePublishAttempt !=
                std::chrono::steady_clock::time_point {} &&
            now - state->lastResidentLiveResourcePublishAttempt < std::chrono::seconds(1))
        {
            return;
        }
        state->lastResidentLiveResourcePublishAttempt = now;
        PublishResidentPrefabPreviewFromLiveInstance(actions, *liveInstance);
    };
    publishResidentLiveResources();

    auto reportTaskProgress = [&tracker, &state]
    {
        if (state->totalTasks == 0u)
            return;
        // Publishing allocates and notifies subscribers; steps run back-to-back
        // during startup waits, so only publish on visible change or 250ms lag.
        const auto now = std::chrono::steady_clock::now();
        if (state->completedTasks == state->lastProgressReportCompletedTasks &&
            state->lastProgressReportTime != std::chrono::steady_clock::time_point {} &&
            now - state->lastProgressReportTime < std::chrono::milliseconds(250))
        {
            return;
        }
        state->lastProgressReportTime = now;
        state->lastProgressReportCompletedTasks = state->completedTasks;
        NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::ReportProgress");
        tracker.ReportProgress(
            state->job,
            NLS::Editor::ImportPhase::Postprocess,
            static_cast<double>(state->completedTasks) / static_cast<double>(state->totalTasks),
            "Resolving renderer resource " +
                std::to_string(state->completedTasks + 1u) +
                "/" +
                std::to_string(state->totalTasks));
    };

    auto markRenderContentChanged = [&state]
    {
        if (state->shareSceneLoadFrameBudget)
        {
            // Startup binding runs before the editor window is shown. Rebuilding
            // the render scene after every small batch makes the hidden startup
            // path render-bound instead of I/O-bound; publish one invalidation
            // only after the complete resource state reaches a terminal state.
            state->renderContentChangedThisStep = true;
            return;
        }
        if (!state->renderContentChangedThisStep && state->scene)
        {
            state->scene->MarkRenderContentChanged();
            state->renderContentChangedThisStep = true;
        }
    };

    auto frameBudgetExpired = [&frameStart, &state]
    {
        if (state->shareSceneLoadFrameBudget)
            return SceneLoadRendererResourceFrameBudgetExpired(state->streamingBudget);
        return std::chrono::steady_clock::now() - frameStart >= state->streamingBudget.frameBudget;
    };

    state->lastSceneLoadFrameBudgetExpiredAtEntry =
        state->shareSceneLoadFrameBudget && frameBudgetExpired();
    if (state->lastSceneLoadFrameBudgetExpiredAtEntry)
    {
        scheduleNextStep();
        return;
    }

    reportTaskProgress();

    // Start missing requests before pumping the tracked set. A handoff can
    // contain paths that were registered as interests without successfully
    // creating a manager request; pumping such a set only scans strings and
    // can consume the shared frame budget forever.
    // Meshes are the critical path for a resident preview: material and
    // texture completion pumping can consume the whole shared scene-load slice
    // before a second deferred mesh gets scheduled. Mesh artifact jobs are
    // high priority, while material/texture jobs are normal priority, so their
    // requests still overlap the mesh phase without starving it.
    const bool hasPendingMeshTasks = HasPendingMeshRendererResourceTasks(*state);
    const bool meshArtifactPhaseActive =
        hasPendingMeshTasks && state->prioritizeMeshArtifactLoadsUntilSaturated;

    // Starting material requests is cheap and lets their normal-priority
    // workers overlap the high-priority mesh phase. Completion pumping stays
    // gated until the mesh queue drains because it shares the scene-load frame
    // budget and previously consumed the entire slice before a second mesh
    // task could be scheduled.
    PrewarmRendererResourceMaterialArtifacts(*state);
    if (!meshArtifactPhaseActive)
    {
        RefreshTrackedRendererResourceMaterialPaths(*state);
        PrewarmRendererResourceMaterialTextures(*state);

        // Scene material objects can already be valid while their declared
        // texture parameters are still path-only. Pump the tracked textures
        // first so an unrelated ready material request cannot consume the
        // shared slice and starve the final binding pass.
        if (NLS::Core::ServiceLocator::Contains<NLS::Core::TextureManager>())
        {
            auto& textureManager = NLS_SERVICE(NLS::Core::TextureManager);
            NLS_PROFILE_NAMED_SCOPE("RendererResourceResolution::PumpTextureLoads");
            textureManager.PumpAsyncLoadsForPaths(
                state->textureLoadsByPath,
                state->streamingBudget.textureCompletionsPerFrame,
                frameBudgetExpired,
                true);
        }
        if (NLS::Core::ServiceLocator::Contains<NLS::Core::MaterialManager>())
        {
            auto& materialManager = NLS_SERVICE(NLS::Core::MaterialManager);
            materialManager.PumpAsyncLoadsForPaths(
                state->materialLoadsByPath,
                state->streamingBudget.materialPrewarmsPerFrame,
                frameBudgetExpired,
                true);
        }
    }

    const auto* liveObjectsBySourceId = EnsureRendererResourceLiveObjectIndex(*state, *liveInstance);

    // The scene restore path may have attached every renderer resource
    // directly to the live hierarchy while the serialized resolution tasks
    // are still queued. Once the live root is fully ready, the queue is
    // bookkeeping only: retain the live resources, refresh their owners, and
    // finish the state in one step instead of rebinding hundreds of objects.
    const auto fastPathCheckNow = std::chrono::steady_clock::now();
    const bool liveReadyCheckDue =
        state->lastLiveResourceReadyCheckTime == std::chrono::steady_clock::time_point {} ||
        fastPathCheckNow - state->lastLiveResourceReadyCheckTime >= std::chrono::milliseconds(2000);
    if (liveReadyCheckDue)
        state->lastLiveResourceReadyCheckTime = fastPathCheckNow;
    if (state->shareSceneLoadFrameBudget && liveReadyCheckDue &&
        (!state->remainingTasks.empty() || !state->inFlightTasks.empty()))
    {
        const auto liveResourceStats = CountResolvedRendererResources(*state->instanceRoot);
        const auto liveTextureReadiness =
            BuildLiveRendererResourceTextureReadinessSnapshot(state->instanceRoot);
        const bool liveResourcesReady =
            liveResourceStats.meshRenderers != 0u &&
            liveResourceStats.boundMeshes == liveResourceStats.meshRenderers &&
            liveResourceStats.boundMaterialSlotRenderers ==
                liveResourceStats.materialSlotRenderers &&
            liveTextureReadiness.loadedTextureSlots == liveTextureReadiness.textureSlots &&
            liveTextureReadiness.loadedNormalTextureSlots == liveTextureReadiness.normalTextureSlots;
        if (liveResourcesReady)
        {
            const bool hasPendingTextures = BindTrackedRendererResourceTexturesFromLiveRoot(*state) ||
                HasPendingTrackedRendererResourceTextureLoads(*state);
            if (!hasPendingTextures)
            {
                size_t pendingMeshTasks = 0u;
                size_t pendingMaterialTasks = 0u;
                const auto countPendingTasks = [&pendingMeshTasks, &pendingMaterialTasks](
                    const std::deque<RendererResourceResolutionTask>& tasks)
                {
                    for (const auto& task : tasks)
                    {
                        if (task.kind == RendererResourceResolutionTaskKind::Mesh)
                            ++pendingMeshTasks;
                        else if (task.kind == RendererResourceResolutionTaskKind::Material)
                            ++pendingMaterialTasks;
                    }
                };
                countPendingTasks(state->inFlightTasks);
                countPendingTasks(state->remainingTasks);
                if (state->stats)
                {
                    state->stats->boundMeshTasks =
                        (std::max)(state->stats->boundMeshTasks, liveResourceStats.boundMeshes);
                    state->stats->completedMaterialTasks += pendingMaterialTasks;
                }
                state->completedTasks = state->totalTasks;
                state->remainingTasks.clear();
                state->inFlightTasks.clear();
                RefreshPrefabInstanceRendererOwnersFromLiveRoot(
                    state->ownerToken,
                    *state->instanceRoot);
                markRenderContentChanged();
                publishResidentLiveResources();
                NLS_LOG_INFO(
                    "Fast-completed live renderer resource resolution: mesh=" +
                    std::to_string(liveResourceStats.boundMeshes) + "/" +
                    std::to_string(liveResourceStats.meshRenderers) +
                    " pendingTasks=" +
                    std::to_string(pendingMeshTasks + pendingMaterialTasks));
            }
        }
    }

    // Scene restore can finish decoding the shared mesh/material/texture
    // requests after the resolution queue was created. Retry the existing
    // all-cached binding path at that point so resident previews do not spend
    // one editor turn per draw item once every dependency is already ready.
    const bool cachedBindCheckDue =
        state->lastCachedRendererBindCheckTime == std::chrono::steady_clock::time_point {} ||
        fastPathCheckNow - state->lastCachedRendererBindCheckTime >= std::chrono::milliseconds(2000);
    if (cachedBindCheckDue)
        state->lastCachedRendererBindCheckTime = fastPathCheckNow;
    if (state->shareSceneLoadFrameBudget && cachedBindCheckDue &&
        (!state->remainingTasks.empty() || !state->inFlightTasks.empty()))
    {
        std::vector<RendererResourceResolutionTask> cachedMeshTasks;
        std::vector<RendererResourceResolutionTask> cachedMaterialTasks;
        cachedMeshTasks.reserve(state->remainingTasks.size() + state->inFlightTasks.size());
        cachedMaterialTasks.reserve(state->remainingTasks.size() + state->inFlightTasks.size());
        const auto collectCachedTasks = [&cachedMeshTasks, &cachedMaterialTasks](
            const std::deque<RendererResourceResolutionTask>& tasks)
        {
            for (const auto& task : tasks)
            {
                if (task.kind == RendererResourceResolutionTaskKind::Mesh)
                    cachedMeshTasks.push_back(task);
                else if (task.kind == RendererResourceResolutionTaskKind::Material)
                    cachedMaterialTasks.push_back(task);
            }
        };
        collectCachedTasks(state->inFlightTasks);
        collectCachedTasks(state->remainingTasks);
        if (TryBindPrefabInstanceCachedRendererResources(
                cachedMeshTasks,
                cachedMaterialTasks,
                state->liveObjects,
                state->ownerToken))
        {
            for (const auto& task : cachedMeshTasks)
            {
                ++boundTasksThisFrame;
                if (state->stats)
                    ++state->stats->boundMeshTasks;
            }
            if (state->stats)
                state->stats->completedMaterialTasks += cachedMaterialTasks.size();
            state->completedTasks = state->totalTasks;
            state->remainingTasks.clear();
            state->inFlightTasks.clear();
            markRenderContentChanged();
            publishResidentLiveResources();
        }
    }

    if (state->stats != nullptr)
    {
        state->stats->preBindMicros += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - stepStart).count());
    }

    // Scene-load binds submit through one initial-upload batch: per-buffer
    // fence waits and committed allocations collapse into a single submit.
    // The guard ends the batch on every step exit (including failure paths)
    // and detaches any mesh whose buffers did not upload, mirroring the
    // MeshManager pipelined-prewarm repair pattern.
    struct InitialUploadBatchGuard
    {
        std::shared_ptr<NLS::Render::RHIDevice> device;
        bool active = false;
        RendererResourceResolutionState* state = nullptr;
        std::vector<BatchCreatedMeshRecord>* createdMeshes = nullptr;

        ~InitialUploadBatchGuard()
        {
            if (!active || device == nullptr)
                return;
            const bool uploaded = device->EndInitialBufferUploadBatch();
            if (createdMeshes != nullptr)
            {
                for (auto& record : *createdMeshes)
                {
                    if (record.meshFilter == nullptr || record.mesh == nullptr)
                        continue;
                    if (!uploaded || !TransientMeshBuffersAreUploaded(*record.mesh))
                    {
                        record.meshFilter->SetResolvedTransientMeshFromReference(nullptr);
                        record.meshFilter->SetModelPathHint(record.modelPath);
                        if (state != nullptr)
                            state->failed = true;
                    }
                }
            }
            if (!uploaded)
            {
                NLS_LOG_ERROR(
                    "Batched initial mesh upload failed to submit; "
                    "affected meshes were detached for retry.");
            }
        }
    };
    InitialUploadBatchGuard uploadBatchGuard;
    std::set<std::pair<NLS::Engine::ObjectId, std::string>> batchedMeshKeys;
    if (state->shareSceneLoadFrameBudget && actions.GetContext().driver != nullptr)
    {
        // Pre-declare the placed-heap batch from meshes whose payloads are
        // already decoded, so this step's binds allocate from one heap with a
        // single submit instead of per-buffer committed allocations. Meshes
        // not collected here (loads finishing mid-step) keep the synchronous
        // upload path below.
        std::vector<uint64_t> batchBufferSizes;
        uint64_t batchBytes = 0u;
        const auto collectReadyMeshSizes = [&](const std::deque<RendererResourceResolutionTask>& tasks)
        {
            for (const auto& task : tasks)
            {
                if (task.kind != RendererResourceResolutionTaskKind::Mesh || !task.meshLoad)
                    continue;
                std::lock_guard loadLock(task.meshLoad->mutex);
                if (!task.meshLoad->completed || task.meshLoad->failed || !task.meshLoad->data)
                    continue;
                const uint64_t vertexBytes =
                    task.meshLoad->data->vertices.size() * sizeof(NLS::Render::Vertex);
                if (vertexBytes == 0u)
                    continue;
                const uint64_t indexBytes =
                    task.meshLoad->data->indices.size() * sizeof(uint32_t);
                const uint64_t meshBufferCount = indexBytes > 0u ? 2u : 1u;
                const uint64_t meshBytes = vertexBytes + indexBytes;
                if (batchBufferSizes.size() + meshBufferCount > 256u ||
                    meshBytes > (32u * 1024u * 1024u) - batchBytes)
                {
                    continue;
                }
                batchBufferSizes.push_back(vertexBytes);
                if (indexBytes > 0u)
                    batchBufferSizes.push_back(indexBytes);
                batchBytes += meshBytes;
                batchedMeshKeys.emplace(task.sourceObject, task.modelPath);
            }
        };
        collectReadyMeshSizes(state->inFlightTasks);
        collectReadyMeshSizes(state->remainingTasks);

        uploadBatchGuard.device =
            NLS::Render::DriverRendererAccess::GetExplicitDevice(*actions.GetContext().driver);
        uploadBatchGuard.state = state.get();
        uploadBatchGuard.createdMeshes = &batchCreatedMeshes;
        uploadBatchGuard.active = uploadBatchGuard.device != nullptr &&
            !batchBufferSizes.empty() &&
            uploadBatchGuard.device->BeginInitialBufferUploadBatch(batchBufferSizes);
        batchGpuUploadActive = uploadBatchGuard.active;
        if (batchGpuUploadActive && state->stats != nullptr)
        {
            ++state->stats->gpuUploadBatches;
            state->stats->gpuBatchedBuffers += batchBufferSizes.size();
        }
    }

    for (size_t index = 0u;
        index < state->inFlightTasks.size() &&
        processedTasksThisFrame < kRendererResourceResolutionBindTasksPerFrame &&
        polledInFlightTasksThisFrame < kRendererResourceResolutionInFlightPollTasksPerFrame;)
    {
        auto task = std::move(state->inFlightTasks.front());
        state->inFlightTasks.pop_front();
        if (task.kind == RendererResourceResolutionTaskKind::Mesh &&
            (!task.meshLoad || MeshArtifactLoadNeedsRetry(task.meshLoad)))
        {
            PrepareMeshArtifactLoadRetry(task, *state);
            if (StartMeshArtifactLoad(actions, task, *state))
                ++scheduledTasksThisFrame;
        }
        const auto taskRunBegin = std::chrono::steady_clock::now();
        const bool useBatchedUpload = batchGpuUploadActive &&
            batchedMeshKeys.contains({task.sourceObject, task.modelPath});
        const bool completed = RunRendererResourceResolutionTask(
            actions,
            *liveInstance,
            task,
            *state,
            *liveObjectsBySourceId,
            state->stats,
            frameBudgetExpired,
            useBatchedUpload);
        if (state->stats != nullptr)
        {
            const uint64_t taskRunMicros = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - taskRunBegin).count());
            if (task.kind == RendererResourceResolutionTaskKind::Mesh)
                state->stats->meshBindMicros += taskRunMicros;
            else
                state->stats->materialBindMicros += taskRunMicros;
        }
        ++processedTasksThisFrame;
        if (completed)
        {
            if (task.kind == RendererResourceResolutionTaskKind::Mesh)
            {
                ++meshBindsThisFrame;
                if (task.failed)
                    state->failed = true;
                else
                    accountMeshGpuUpload(task);
            }
            ++state->completedTasks;
            reportCurrentResolutionItem(task);
            ++boundTasksThisFrame;
            if (!task.failed)
                markRenderContentChanged();
        }
        else
        {
            state->inFlightTasks.push_back(std::move(task));
            ++index;
        }
        ++polledInFlightTasksThisFrame;

        if (state->failed)
        {
            LogSceneLoadRendererResourceResolutionDiagnostics(*state, "failed");
            finishFailed();
            return;
        }
        if (frameBudgetExpired())
        {
            scheduleNextStep();
            return;
        }
        if (meshBindsThisFrame >= state->streamingBudget.meshBindsPerFrame)
        {
            scheduleNextStep();
            return;
        }
        if (gpuUploadBudgetExhausted())
        {
            if (state->stats != nullptr)
                ++state->stats->gpuUploadBudgetExhaustedSteps;
            scheduleNextStep();
            return;
        }
    }

    while (!state->remainingTasks.empty() &&
        processedTasksThisFrame < kRendererResourceResolutionBindTasksPerFrame &&
        meshBindsThisFrame < state->streamingBudget.meshBindsPerFrame &&
        scheduledTasksThisFrame < kRendererResourceResolutionScheduleTasksPerFrame)
    {
	        const auto inFlightMeshTasks = CountInFlightMeshRendererResourceTasks(*state);
	        RendererResourceResolutionTaskPopPreference popPreference =
	            RendererResourceResolutionTaskPopPreference::Fifo;
        const bool prioritizeMeshLoads = state->shareSceneLoadFrameBudget &&
            (state->prioritizeMeshArtifactLoadsUntilSaturated ||
                state->revealedObjectCount.load(std::memory_order_acquire) == 0u);
        if (prioritizeMeshLoads &&
            inFlightMeshTasks < state->streamingBudget.maxInflightMeshLoads)
	        {
	            popPreference = RendererResourceResolutionTaskPopPreference::Mesh;
	        }
	        else if (inFlightMeshTasks >= state->streamingBudget.maxInflightMeshLoads)
	        {
	            popPreference = RendererResourceResolutionTaskPopPreference::Material;
	        }

	        auto nextTask = PopNextRemainingTask(state->remainingTasks, popPreference);
        if (!nextTask.has_value())
            break;

        auto task = std::move(*nextTask);

        if (task.kind == RendererResourceResolutionTaskKind::Mesh)
        {
            if (MeshArtifactLoadNeedsRetry(task.meshLoad))
                PrepareMeshArtifactLoadRetry(task, *state);
            if (!IsMeshTaskAlreadyCached(task) && StartMeshArtifactLoad(actions, task, *state))
                ++scheduledTasksThisFrame;
        }

        const auto taskRunBegin = std::chrono::steady_clock::now();
        const bool useBatchedUpload = batchGpuUploadActive &&
            batchedMeshKeys.contains({task.sourceObject, task.modelPath});
        const bool completed = RunRendererResourceResolutionTask(
            actions,
            *liveInstance,
            task,
            *state,
            *liveObjectsBySourceId,
            state->stats,
            frameBudgetExpired,
            useBatchedUpload);
        if (state->stats != nullptr)
        {
            const uint64_t taskRunMicros = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - taskRunBegin).count());
            if (task.kind == RendererResourceResolutionTaskKind::Mesh)
                state->stats->meshBindMicros += taskRunMicros;
            else
                state->stats->materialBindMicros += taskRunMicros;
        }
        ++processedTasksThisFrame;
        if (completed)
        {
            if (task.kind == RendererResourceResolutionTaskKind::Mesh)
            {
                ++meshBindsThisFrame;
                if (task.failed)
                    state->failed = true;
                else
                    accountMeshGpuUpload(task);
            }
            ++state->completedTasks;
            reportCurrentResolutionItem(task);
            ++boundTasksThisFrame;
            if (!task.failed)
                markRenderContentChanged();
        }
        else
        {
            state->inFlightTasks.push_back(std::move(task));
        }

        if (state->failed)
        {
            LogSceneLoadRendererResourceResolutionDiagnostics(*state, "failed");
            finishFailed();
            return;
        }
        if (frameBudgetExpired())
        {
            scheduleNextStep();
            return;
        }
        if (gpuUploadBudgetExhausted())
        {
            if (state->stats != nullptr)
                ++state->stats->gpuUploadBudgetExhaustedSteps;
            scheduleNextStep();
            return;
        }
    }

    if (!state->remainingTasks.empty() || !state->inFlightTasks.empty())
    {
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - stepStart);
        NLS::Core::RecordArtifactLoadTelemetry({
            NLS::Core::ArtifactLoadTelemetryStage::PrefabRendererResolutionStep,
            elapsed,
            boundTasksThisFrame +
                (scheduledTasksThisFrame << 8u) +
                ((state->remainingTasks.size() + state->inFlightTasks.size()) << 16u),
            state->prefabAssetId.ToString()});
        NLS::Core::CheckArtifactLoadBudget(
            NLS::Core::ArtifactLoadBudgetKind::PrefabRendererResolutionStep,
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed),
            state->prefabAssetId.ToString());
        if (state->failed)
        {
            LogSceneLoadRendererResourceResolutionDiagnostics(*state, "failed");
            finishFailed();
            return;
        }

        LogSceneLoadRendererResourceResolutionDiagnostics(*state, "progress");
        scheduleNextStep();
        return;
    }

    const bool hasPendingTrackedRendererResourceTextures =
        BindTrackedRendererResourceTexturesFromLiveRoot(*state);
    if (hasPendingTrackedRendererResourceTextures ||
        HasPendingTrackedRendererResourceTextureLoads(*state))
    {
        LogSceneLoadRendererResourceResolutionDiagnostics(*state, "progress");
        scheduleNextStep();
        return;
    }

    if (state->scene)
        state->scene->MarkRenderContentChanged();
    // Preview publication is deferred during scene-load resolution; publish once here.
    publishResidentLiveResources();
    LogSceneLoadRendererResourceResolutionDiagnostics(*state, "ready");
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - stepStart);
    NLS::Core::RecordArtifactLoadTelemetry({
        NLS::Core::ArtifactLoadTelemetryStage::PrefabRendererResolutionStep,
        elapsed,
        boundTasksThisFrame + (scheduledTasksThisFrame << 8u),
        state->prefabAssetId.ToString()});
    NLS::Core::CheckArtifactLoadBudget(
        NLS::Core::ArtifactLoadBudgetKind::PrefabRendererResolutionStep,
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed),
        state->prefabAssetId.ToString());
    const auto textureReadiness = BuildLiveRendererResourceTextureReadinessSnapshot(state->instanceRoot);
    std::ostringstream readyMessage;
    readyMessage
        << "Renderer resources ready for prefab instance: "
        << state->totalTasks
        << " tasks";
    if (state->stats)
    {
        readyMessage
            << " mesh="
            << state->stats->boundMeshTasks
            << "/"
            << state->stats->scheduledMeshTasks
            << " failedMesh="
            << state->stats->failedMeshTasks
            << " materialTasks="
            << state->stats->completedMaterialTasks
            << "/"
            << state->stats->scheduledMaterialTasks
            << " materialSlots="
            << state->stats->boundMaterialSlots
            << " textureSlots="
            << textureReadiness.loadedTextureSlots
            << "/"
            << textureReadiness.textureSlots
            << " normalTextureSlots="
            << textureReadiness.loadedNormalTextureSlots
            << "/"
            << textureReadiness.normalTextureSlots
            << " prewarmedMaterials="
            << state->stats->prewarmedMaterialPaths
            << " prewarmedTextures="
            << state->stats->prewarmedTexturePaths
            << " unresolvedMaterialSlots="
            << state->stats->unresolvedMaterialSlots
            << " failedMaterial="
            << state->stats->failedMaterialSlots
            << " gpuUploadBinds="
            << state->stats->gpuUploadBinds
            << " gpuUploadBytes="
            << state->stats->gpuUploadBytes
            << " gpuUploadBudgetExhaustedSteps="
            << state->stats->gpuUploadBudgetExhaustedSteps
            << " gpuUploadBatches="
            << state->stats->gpuUploadBatches
            << " gpuBatchedBuffers="
            << state->stats->gpuBatchedBuffers
            << " meshBindMs="
            << (state->stats->meshBindMicros / 1000u)
            << " materialBindMs="
            << (state->stats->materialBindMicros / 1000u)
            << " preBindMs="
            << (state->stats->preBindMicros / 1000u);
    }
    NLS_LOG_INFO(readyMessage.str());
    if (state->failed ||
        (state->stats &&
            state->stats->failedMaterialSlots > 0u))
    {
        LogSceneLoadRendererResourceResolutionDiagnostics(*state, "failed");
        finishFailed();
        return;
    }

    actions.ReleaseGameObjectDestroyedListener(state->destroyedListener);
    state->destroyedListener = InvalidListenerID;
    RestoreRendererResourceResolutionRootVisibility(*state);
    state->completed.store(true, std::memory_order_release);
    if (auto* root = state->instanceRoot; root && root->IsAlive())
        MarkRendererResourceResolutionSucceeded(actions, *root, state->prefabAssetId);
    actions.ScheduleImportedResourceTrim();
    tracker.ReportProgress(state->job, NLS::Editor::ImportPhase::Postprocess, 1.0, "Renderer resources ready");
    tracker.FinishJob(state->job, NLS::Editor::ImportJobTerminalStatus::Succeeded, {});
}
}

bool NLS::Editor::BindCachedRendererResourceMaterialTexture(
    NLS::Render::Material& material,
    const std::string& uniformName,
    const std::string& texturePath,
    NLS::Core::TextureManager& textureManager)
{
    if (texturePath.empty())
        return true;
    if (MaterialTextureParameterMatchesResourcePath(material, uniformName, texturePath, textureManager))
        return true;

    auto* texture = FindCachedTextureByEquivalentPath(textureManager, texturePath);
    if (texture == nullptr || texture->GetTextureHandle() == nullptr)
        return false;

    BindRendererResourceMaterialTextureParameter(material, uniformName, texture);
    return MaterialTextureParameterMatchesResourcePath(material, uniformName, texturePath, textureManager);
}

std::vector<NLS::Editor::RendererResourceResolutionQueuePlanEntry>
NLS::Editor::PlanRendererResourceResolutionQueue(
    const std::vector<std::string>& meshSourceKeys,
    const std::vector<std::string>& materialSourceKeys)
{
    using TaskKind = RendererResourceResolutionQueueTaskKind;

    std::unordered_map<std::string, std::queue<size_t>> materialIndicesBySource;
    materialIndicesBySource.reserve(materialSourceKeys.size());
    std::queue<size_t> unkeyedMaterialIndices;
    for (size_t index = 0u; index < materialSourceKeys.size(); ++index)
    {
        if (materialSourceKeys[index].empty())
            unkeyedMaterialIndices.push(index);
        else
            materialIndicesBySource[materialSourceKeys[index]].push(index);
    }

    std::vector<RendererResourceResolutionQueuePlanEntry> plan;
    plan.reserve(meshSourceKeys.size() + materialSourceKeys.size());
    std::vector<bool> materialQueued(materialSourceKeys.size(), false);

    auto appendMaterial = [&](const size_t materialIndex)
    {
        if (materialIndex >= materialQueued.size() || materialQueued[materialIndex])
            return;
        materialQueued[materialIndex] = true;
        plan.push_back({TaskKind::Material, materialIndex});
    };

    for (size_t meshIndex = 0u; meshIndex < meshSourceKeys.size(); ++meshIndex)
    {
        plan.push_back({TaskKind::Mesh, meshIndex});

        if (meshSourceKeys[meshIndex].empty())
        {
            if (!unkeyedMaterialIndices.empty())
            {
                const size_t materialIndex = unkeyedMaterialIndices.front();
                unkeyedMaterialIndices.pop();
                appendMaterial(materialIndex);
            }
            continue;
        }

        auto foundMaterials = materialIndicesBySource.find(meshSourceKeys[meshIndex]);
        if (foundMaterials != materialIndicesBySource.end() &&
            !foundMaterials->second.empty())
        {
            const size_t materialIndex = foundMaterials->second.front();
            foundMaterials->second.pop();
            appendMaterial(materialIndex);
        }
    }

    for (size_t materialIndex = 0u; materialIndex < materialSourceKeys.size(); ++materialIndex)
        appendMaterial(materialIndex);

    return plan;
}

NLS::Editor::PrefabInstanceAssetResolutionOptions
NLS::Editor::BuildSceneLoadPrefabResourceResolutionOptions(
    const bool prioritizeMeshArtifactLoadsUntilSaturated)
{
    PrefabInstanceAssetResolutionOptions options;
    options.hideRootUntilRendererResourcesReady = true;
    options.keepRootRenderingSuppressedOnFailure = false;
    options.allowProgressiveRevealBeforeAllResourcesReady =
        !prioritizeMeshArtifactLoadsUntilSaturated;
    options.progressTargetPlatform = kSceneLoadRendererResourceResolutionTargetPlatform;
    options.shareSceneLoadFrameBudget = true;
    options.shareMeshArtifactLoads = true;
    options.prioritizeMeshArtifactLoadsUntilSaturated = prioritizeMeshArtifactLoadsUntilSaturated;
    options.streamingBudget = GetSceneLoadPrefabRendererResourceStreamingBudget();
    return options;
}

bool NLS::Editor::ShouldRevealRendererResourceResolutionObjectBeforeAllReady(
    const bool rootRenderingSuppressedUntilRendererResourcesReady,
    const bool allowProgressiveRevealBeforeAllResourcesReady)
{
    return rootRenderingSuppressedUntilRendererResourcesReady &&
        allowProgressiveRevealBeforeAllResourcesReady;
}

namespace
{
NLS::Editor::SceneLoadRendererResourceReadinessSnapshot
BuildRendererResourceResolutionReadinessSnapshot(const bool sceneLoadOnly)
{
    NLS::Editor::SceneLoadRendererResourceReadinessSnapshot snapshot;
    std::lock_guard statesLock(g_rendererResourceResolutionStatesMutex);
    for (auto it = g_rendererResourceResolutionStates.begin(); it != g_rendererResourceResolutionStates.end();)
    {
        const auto state = it->lock();
        if (!state)
        {
            it = g_rendererResourceResolutionStates.erase(it);
            continue;
        }

        ++it;
        if ((sceneLoadOnly && !state->shareSceneLoadFrameBudget) ||
            state->completed.load(std::memory_order_acquire) ||
            state->cancelled.load(std::memory_order_acquire) ||
            state->failed)
        {
            continue;
        }

        ++snapshot.activeStateCount;
        if (!state->degradedOpen.load(std::memory_order_acquire))
            ++snapshot.blockingStateCount;
        {
            std::lock_guard stateLock(state->lifecycleMutex);
            snapshot.pendingTaskCount += state->remainingTasks.size();
            snapshot.pendingTaskCount += state->inFlightTasks.size();
        }
        snapshot.pendingTextureLoadCount += CountPendingTrackedRendererResourceTextureLoads(*state);
    }
    return snapshot;
}
}

NLS::Editor::SceneLoadRendererResourceReadinessSnapshot
NLS::Editor::GetSceneLoadRendererResourceReadinessSnapshot()
{
    return BuildRendererResourceResolutionReadinessSnapshot(true);
}

NLS::Editor::SceneLoadRendererResourceReadinessSnapshot
NLS::Editor::GetAllRendererResourceResolutionReadinessSnapshot()
{
    return BuildRendererResourceResolutionReadinessSnapshot(false);
}

void NLS::Editor::DumpRendererResourceResolutionRegistry(const char* reason)
{
    std::lock_guard statesLock(g_rendererResourceResolutionStatesMutex);
    NLS_LOG_INFO(
        "[Startup] Resolution registry dump reason=" + std::string(reason ? reason : "") +
        " entries=" + std::to_string(g_rendererResourceResolutionStates.size()));
    for (const auto& weakState : g_rendererResourceResolutionStates)
    {
        const auto state = weakState.lock();
        if (!state)
        {
            NLS_LOG_INFO("[Startup] Resolution registry entry expired");
            continue;
        }
        size_t remainingTasks = 0u;
        size_t inFlightTasks = 0u;
        {
            std::lock_guard stateLock(state->lifecycleMutex);
            remainingTasks = state->remainingTasks.size();
            inFlightTasks = state->inFlightTasks.size();
        }
        NLS_LOG_INFO(
            "[Startup] Resolution registry entry shareSceneLoad=" +
            std::string(state->shareSceneLoadFrameBudget ? "true" : "false") +
            " completed=" + (state->completed.load(std::memory_order_acquire) ? "true" : "false") +
            " cancelled=" + (state->cancelled.load(std::memory_order_acquire) ? "true" : "false") +
            " failed=" + (state->failed ? "true" : "false") +
            " remainingTasks=" + std::to_string(remainingTasks) +
            " inFlightTasks=" + std::to_string(inFlightTasks) +
            " totalTasks=" + std::to_string(state->totalTasks));
    }
}

size_t NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTaskCount()
{
    return GetSceneLoadRendererResourceReadinessSnapshot().pendingTaskCount;
}

size_t NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTextureLoadCount()
{
    return GetSceneLoadRendererResourceReadinessSnapshot().pendingTextureLoadCount;
}

size_t NLS::Editor::GetVisibleSceneLoadRendererResourceResolutionObjectCount()
{
    size_t visibleObjectCount = 0u;
    std::lock_guard statesLock(g_rendererResourceResolutionStatesMutex);
    for (auto it = g_rendererResourceResolutionStates.begin(); it != g_rendererResourceResolutionStates.end();)
    {
        const auto state = it->lock();
        if (!state)
        {
            it = g_rendererResourceResolutionStates.erase(it);
            continue;
        }

        ++it;
        if (!state->shareSceneLoadFrameBudget ||
            state->completed.load(std::memory_order_acquire) ||
            state->cancelled.load(std::memory_order_acquire) ||
            state->failed)
        {
            continue;
        }

        visibleObjectCount += state->revealedObjectCount.load(std::memory_order_acquire);
    }
    return visibleObjectCount;
}

bool NLS::Editor::HasActiveSceneLoadRendererResourceResolution()
{
    return GetSceneLoadRendererResourceReadinessSnapshot().activeStateCount != 0u;
}

bool NLS::Editor::HasBlockingSceneLoadRendererResourceResolution()
{
    return GetSceneLoadRendererResourceReadinessSnapshot().HasBlockingResources();
}

void NLS::Editor::MarkSceneLoadRendererResourceResolutionDegradedOpen()
{
    std::lock_guard statesLock(g_rendererResourceResolutionStatesMutex);
    for (auto it = g_rendererResourceResolutionStates.begin();
         it != g_rendererResourceResolutionStates.end();)
    {
        const auto state = it->lock();
        if (!state)
        {
            it = g_rendererResourceResolutionStates.erase(it);
            continue;
        }

        ++it;
        if (!state->shareSceneLoadFrameBudget ||
            state->completed.load(std::memory_order_acquire) ||
            state->cancelled.load(std::memory_order_acquire) ||
            state->failed)
        {
            continue;
        }

        state->degradedOpen.store(true, std::memory_order_release);
    }
}

void NLS::Editor::CancelSceneLoadRendererResourceResolution()
{
    std::vector<std::shared_ptr<RendererResourceResolutionState>> statesToCancel;
    {
        std::lock_guard statesLock(g_rendererResourceResolutionStatesMutex);
        for (auto it = g_rendererResourceResolutionStates.begin(); it != g_rendererResourceResolutionStates.end();)
        {
            const auto state = it->lock();
            if (!state)
            {
                it = g_rendererResourceResolutionStates.erase(it);
                continue;
            }

            ++it;
            if (!state->shareSceneLoadFrameBudget ||
                state->completed.load(std::memory_order_acquire) ||
                state->cancelled.load(std::memory_order_acquire) ||
                state->failed)
            {
                continue;
            }
            statesToCancel.push_back(state);
        }
    }

    if (statesToCancel.empty())
        return;

    for (const auto& state : statesToCancel)
    {
        state->cancelled.store(true, std::memory_order_release);
        state->completed.store(true, std::memory_order_release);
        {
            std::lock_guard stateLock(state->lifecycleMutex);
            state->remainingTasks.clear();
            state->inFlightTasks.clear();
        }
        CancelRendererResourceMeshLoads(*state, true);
        CancelRendererResourceMaterialAndTextureInterests(*state);
        RestoreRendererResourceResolutionRootVisibility(*state);
        if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
        {
            auto& actions = NLS_SERVICE(NLS::Editor::EditorActions);
            actions.ReleaseGameObjectDestroyedListener(state->destroyedListener);
            state->destroyedListener = InvalidListenerID;
            RefreshPrefabPendingResourcePresentation(actions, state->prefabAssetId);
            actions.ScheduleImportedResourceTrim();
            actions.GetContext().importProgressTracker.FinishJob(
                state->job,
                NLS::Editor::ImportJobTerminalStatus::Cancelled,
                {});
        }
        ReleasePrefabInstanceResourceOwnersFromLocatedRegistry(state->ownerToken);
    }

    NLS_LOG_INFO(
        "Cancelled scene-load renderer resource resolution for validation shutdown: states=" +
        std::to_string(statesToCancel.size()));
}

NLS::Editor::EditorActions::EditorActions(Context& p_context, PanelsManager& p_panelsManager)
    : m_context(p_context)
    , m_panelsManager(p_panelsManager)
    , m_backgroundTasks(kEditorBackgroundTaskQueueCapacity)
{
    NLS::Core::ServiceLocator::Provide<EditorActions>(*this);
    SetSceneUndoScopeResolver(this, [this](const Engine::Scene& scene)
    {
        return GetUndoScopeForScene(scene);
    });
    m_playController.SetCallbacks({
        [this](uint64_t id, std::string& error) { return EnterPlaySession(id, error); },
        [this](std::string& error) { return ExitPlaySession(error); },
        [this](bool paused) { m_runtimePlaySession.SetPaused(paused); }
    });
    m_playController.StateChanged += [this](PlaySessionState state)
    {
        switch (state)
        {
        case PlaySessionState::Edit: SetEditorMode(EEditorMode::EDIT); break;
        case PlaySessionState::Playing: SetEditorMode(EEditorMode::PLAY); break;
        case PlaySessionState::Paused: SetEditorMode(EEditorMode::PAUSE); break;
        case PlaySessionState::Faulted:
            if(!m_playActivationFrozen)
            {NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>().Freeze(NLS::Editor::UndoFreezeReason::PlayMode);m_playActivationFrozen=true;}
            SetEditorMode(EEditorMode::PAUSE);break;
        case PlaySessionState::Stepping: SetEditorMode(EEditorMode::FRAME_BY_FRAME); break;
        default: break;
        }
    };


    m_sceneSourcePathChangedListener = m_context.sceneManager.CurrentSceneSourcePathChangedEvent += [this](const std::string& p_newPath)
    {
        (void)p_newPath;
        RefreshWindowTitle();
    };

    m_sceneDirtyStateChangedListener = m_context.sceneManager.CurrentSceneDirtyStateChangedEvent += [this](bool p_dirty)
    {
        (void)p_dirty;
        RefreshWindowTitle();
    };

    // SceneLoadEvent covers every visible-scene activation, including Play
    // sandbox swaps. Transient async work must be invalidated for each swap
    // so it cannot mutate a scene that is no longer current.
    m_sceneLoadListener = m_context.sceneManager.SceneLoadEvent += [this]
    {
        ++m_mainSceneGeneration;
    };
    // Only a successful real Edit-scene replacement advances the durable
    // identity embedded in Scene Undo scopes. Entering or leaving Play uses
    // SceneLoadEvent only and therefore keeps the suspended Edit history live.
    m_sceneLoadSucceededListener = m_context.sceneManager.SceneLoadSucceededEvent += [this]
    {
        ++m_editSceneUndoGeneration;
        m_editSceneUndoDocumentKey = "edit-scene:" + std::to_string(m_editSceneUndoGeneration);
    };
    m_sceneUnloadListener = m_context.sceneManager.SceneUnloadEvent += [this]
    {
        ++m_mainSceneGeneration;
        m_context.ClearSceneResidentPrefabPreviewLeases();
        m_context.resourceLifetimeRegistry.ReleaseOwnersByKind(ResourceLifetimeOwnerKind::SceneInstance);
        ScheduleImportedResourceTrim();
    };
    m_gameObjectMarkedDestroyListener = Engine::GameObject::MarkedDestroyEvent += [this](Engine::GameObject& object)
    {
        RemoveGameObjectFromSelection(object);
        CancelRendererResourceResolutionForMarkedObject(object);
        const auto cleanup = NLS::Editor::CleanupPrefabInstanceMarkedDestroy(
            m_context.prefabInstanceRegistry,
            m_context.resourceLifetimeRegistry,
            object);
        if (cleanup.removedRootInstance)
            ScheduleImportedResourceTrim();
    };
}

NLS::Editor::EditorActions::~EditorActions()
{
    ClearSceneUndoScopeResolver(this);
    if (m_sceneSourcePathChangedListener != InvalidListenerID)
        m_context.sceneManager.CurrentSceneSourcePathChangedEvent -= m_sceneSourcePathChangedListener;
    if (m_sceneDirtyStateChangedListener != InvalidListenerID)
        m_context.sceneManager.CurrentSceneDirtyStateChangedEvent -= m_sceneDirtyStateChangedListener;
    if (m_sceneLoadListener != InvalidListenerID)
        m_context.sceneManager.SceneLoadEvent -= m_sceneLoadListener;
    if (m_sceneLoadSucceededListener != InvalidListenerID)
        m_context.sceneManager.SceneLoadSucceededEvent -= m_sceneLoadSucceededListener;
    if (m_sceneUnloadListener != InvalidListenerID)
        m_context.sceneManager.SceneUnloadEvent -= m_sceneUnloadListener;
    if (m_gameObjectMarkedDestroyListener != InvalidListenerID)
        Engine::GameObject::MarkedDestroyEvent -= m_gameObjectMarkedDestroyListener;

    StopBackgroundTasks();

    {
        std::lock_guard lock(m_delayedActionsMutex);
        m_delayedActions.clear();
    }
    ReleaseTrackedGameObjectDestroyedListeners();
}

void NLS::Editor::EditorActions::StopBackgroundTasks()
{
    DistanceFieldBuildService::CancelAll(m_context.projectPath);
    m_backgroundTasks.StopAndComplete();
}

void NLS::Editor::EditorActions::MarkOwningSceneDirty(Engine::GameObject& p_actor)
{
    auto* scene = ResolveSceneForLiveObject(m_context, p_actor);
    if (scene)
        MarkGameObjectCreationSceneDirty(m_context, *scene);
}

void NLS::Editor::EditorActions::LoadEmptyScene()
{
    if (GetCurrentEditorMode() != EEditorMode::EDIT)
        StopPlaying();

    if (!PromptSaveCurrentSceneIfDirty())
        return;

    m_context.sceneManager.LoadEmptyLightedScene();
    m_context.sceneManager.MarkCurrentSceneDirty();
    NLS_LOG_INFO("New scene created");
}

bool NLS::Editor::EditorActions::SaveCurrentSceneTo(const std::string& p_path)
{
    auto* scene = m_context.sceneManager.GetCurrentScene();
    return scene != nullptr && SaveSceneTo(*scene, p_path);
}

bool NLS::Editor::EditorActions::SaveSceneTo(Engine::Scene& scene, const std::string& p_path)
{
    if (m_playController.IsActive() || !m_context.sceneManager.IsLoadedScene(scene))
        return false;
    std::filesystem::path scenePath(p_path);
    if (scenePath.extension() != ".scene")
        scenePath += ".scene";

    const auto previousUndoScope = GetUndoScopeForScene(scene);
    auto document = NLS::Engine::ObjectGraphSerializer::SerializeScene(scene);
    NLS::Editor::PrefabUtilityFacade prefabFacade;
    prefabFacade.AnnotateSceneDocumentWithPrefabInstances(
        document, scene, m_context.prefabInstanceRegistry);
    prefabFacade.NormalizeSceneDocumentPrefabAssetReferences(
        document, m_context.prefabInstanceRegistry);
    if (!document.Validate().HasErrors() &&
        WriteTextFileAtomicallyAtPath(scenePath, NLS::Engine::ObjectGraphWriter::Write(document)))
    {
        m_context.sceneManager.MarkSceneSaved(scene, scenePath.string());
        if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
        {
            auto& undo = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
            undo.MarkSaved(previousUndoScope);
            undo.MarkSaved(GetUndoScopeForScene(scene));
        }
        DelayAction([this]
        {
            m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").Refresh();
        });
        return true;
    }

    if (!p_path.empty())
        NLS_LOG_ERROR("Failed to save scene to: " + scenePath.string());
    return false;
}

void NLS::Editor::EditorActions::SaveSceneAs(Engine::Scene& scene)
{
    if (m_playController.IsActive() || !m_context.sceneManager.IsLoadedScene(scene))
        return;
    const auto currentPath = m_context.sceneManager.GetSceneSourcePath(scene);
    std::string sceneName = "Untitled Scene";
    for (const auto& info : m_context.sceneManager.GetLoadedScenes())
        if (info.scene == &scene)
        {
            sceneName = info.name;
            break;
        }
    const auto initialPath = currentPath.empty()
        ? (std::filesystem::path(m_context.projectAssetsPath) / (sceneName + ".scene")).string()
        : currentPath;
    Dialogs::SaveFileDialog dialog("Save Scene As", initialPath, {"Nullus Scene", "*.scene"}, true);
    const auto path = dialog.Result();
    if (!path.empty() && SaveSceneTo(scene, path))
        NLS_LOG_INFO("Scene saved to: " + path);
}

bool NLS::Editor::EditorActions::RestorePrefabInstancesForCurrentSceneFromDisk(
    const bool prioritizeMeshArtifactLoadsUntilSaturated)
{
    auto* scene = m_context.sceneManager.GetCurrentScene();
    if (!scene)
        return false;
    const auto* document = m_context.sceneManager.GetLastLoadedSceneDocument(*scene);
    std::optional<NLS::Engine::ObjectGraphDocument> fallbackDocument;
    const auto scenePath = m_context.sceneManager.GetSceneSourcePath(*scene);
    if (!document)
    {
        const auto sceneText = ReadTextFileAtPath(scenePath);
        if (!sceneText)
            return false;
        try
        {
            auto parseFuture = std::async(std::launch::async, [&sceneText]() -> std::optional<NLS::Engine::ObjectGraphDocument>
            {
                try
                {
                    return NLS::Engine::ObjectGraphReader::Read(*sceneText);
                }
                catch (...)
                {
                    return std::nullopt;
                }
            });
            fallbackDocument = parseFuture.get();
        }
        catch (...)
        {
            try
            {
                fallbackDocument = NLS::Engine::ObjectGraphReader::Read(*sceneText);
            }
            catch (...)
            {
                fallbackDocument = std::nullopt;
            }
        }
        if (!fallbackDocument)
            return false;
        document = &*fallbackDocument;
    }
    return RestorePrefabInstancesForSceneFromDisk(
        *scene, *document, scenePath, true, prioritizeMeshArtifactLoadsUntilSaturated);
}

bool NLS::Editor::EditorActions::RestorePrefabInstancesForSceneFromDisk(
    Engine::Scene& targetScene,
    const NLS::Engine::ObjectGraphDocument& documentValue,
    const std::string& scenePath,
    const bool clearExistingRegistry,
    const bool prioritizeMeshArtifactLoadsUntilSaturated)
{
    const auto* document = &documentValue;
    struct ResidentSceneRestoreScope
    {
        std::shared_ptr<NLS::Editor::ResidentPrefabPreviewRegistry> registry;

        explicit ResidentSceneRestoreScope(
            std::shared_ptr<NLS::Editor::ResidentPrefabPreviewRegistry> value)
            : registry(std::move(value))
        {
            if (registry != nullptr)
                registry->SetSceneRestoreInProgress(true);
        }

        ~ResidentSceneRestoreScope()
        {
            if (registry != nullptr)
                registry->SetSceneRestoreInProgress(false);
        }
    } residentSceneRestoreScope(m_context.residentPrefabPreviewRegistry);

    const auto restoreBegin = std::chrono::steady_clock::now();
    if (clearExistingRegistry)
    {
        m_context.ClearSceneResidentPrefabPreviewLeases();
        m_context.prefabInstanceRegistry.Clear();
    }
    if (!document)
        return false;

    NLS::Editor::EditorAssetDragDropBridge prefabArtifactLoader(m_context.projectAssetsPath);
    const auto projectRoot = std::filesystem::path(m_context.projectPath);
    const auto sourcePathIndexBegin = std::chrono::steady_clock::now();
    const std::shared_ptr<const NLS::Engine::RuntimeAssetDatabase> manifestSnapshot =
        m_context.assetLoadService
            ? m_context.assetLoadService->CurrentManifestSnapshot()
            : std::shared_ptr<const NLS::Engine::RuntimeAssetDatabase> {};
    const NLS::Engine::RuntimeAssetDatabase* snapshotForIndex = manifestSnapshot
        ? manifestSnapshot.get()
        : (m_context.runtimeAssetDatabase ? m_context.runtimeAssetDatabase.get() : nullptr);
    const auto sourcePathIndex = LoadArtifactSourcePathIndex(projectRoot, snapshotForIndex);
    const auto& sourcePathByAssetId = sourcePathIndex.sourcePathByAssetId;
    NLS_LOG_INFO(
        "[Startup] RestorePrefabInstances ArtifactDB source index elapsedMs=" +
        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - sourcePathIndexBegin).count()) +
        " entries=" + std::to_string(sourcePathByAssetId.size()) +
        " cache=" + (sourcePathIndex.loadedFromCache ? "hit" : "miss"));
    const auto& sceneOwnerScope = scenePath;
    std::unordered_map<std::string, std::shared_ptr<const NLS::Engine::PrefabArtifact>> prefabArtifactCache;
    using RendererDependencyTemplates = std::vector<NLS::Editor::ImportedPrefabRendererDependencyTemplate>;
    std::unordered_map<std::string, std::shared_ptr<const RendererDependencyTemplates>> rendererTemplatesByPrefab;
    std::unordered_set<std::string> sourceMissingPrefabSources;
    std::unordered_set<std::string> sourceUnresolvedPrefabSources;
    std::vector<NLS::Editor::EditorAssetRoot> sourcePathFallbackRoots;
    bool sourcePathFallbackRefreshAttempted = false;
    bool sourcePathFallbackReady = false;
    auto resolvePrefabSourcePath =
        [&sourcePathByAssetId,
         &sourcePathFallbackRoots,
         &sourcePathFallbackRefreshAttempted,
         &sourcePathFallbackReady,
         projectRoot](
            const NLS::Core::AssetId assetId) -> std::string
    {
        const auto sourcePath = sourcePathByAssetId.find(assetId);
        if (sourcePath != sourcePathByAssetId.end() && !sourcePath->second.empty())
            return sourcePath->second;

        if (!sourcePathFallbackRefreshAttempted)
        {
            sourcePathFallbackRefreshAttempted = true;
            const auto fallbackBegin = std::chrono::steady_clock::now();
            sourcePathFallbackRoots = NLS::Editor::MakeProjectEditorAssetRoots(projectRoot);
            sourcePathFallbackReady = NLS::Editor::AssetDatabase::Refresh(sourcePathFallbackRoots);
            NLS_LOG_INFO(
                "[Startup] RestorePrefabInstances source database fallback elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - fallbackBegin).count()) + " ready=" + (sourcePathFallbackReady ? "true" : "false"));
        }

        if (!sourcePathFallbackReady)
            return {};
        return NLS::Editor::NormalizeEditorAssetPath(
            NLS::Editor::AssetDatabase::GUIDToAssetPath(assetId.ToString(), sourcePathFallbackRoots));
    };
    // Hold the shared reads until the live instances have attached to the same path keys.
    RendererResourceResolutionState startupReads;
    const bool prefetchMeshes = !m_context.IsEditorWindowShown() && m_context.IsStartupProgressivePrefabResources();
    if (prefetchMeshes)
    {
        startupReads.shareSceneLoadFrameBudget = true;
        startupReads.shareMeshArtifactLoads = true;
        startupReads.streamingBudget = GetStartupPrefabRendererResourceStreamingBudget();
    }
    size_t deferredGeneratedModelPrefabLoads = 0u;

    const auto prefabMetadataRestoreBegin = std::chrono::steady_clock::now();
    NLS::Base::PerformanceStageStats prefabRestoreStageStats;
    NLS::Editor::PrefabOperationResult restoreResult;
    {
        NLS::Base::PerformanceStageStatsCapture capture(prefabRestoreStageStats);
        restoreResult = NLS::Editor::PrefabUtilityFacade().RestorePrefabInstancesFromSceneDocument(
            *document,
            targetScene,
            {},
            m_context.prefabInstanceRegistry,
            [&prefabArtifactLoader,
             &resolvePrefabSourcePath,
             &prefabArtifactCache,
             &rendererTemplatesByPrefab,
             &startupReads,
             prefetchMeshes,
             &sourceMissingPrefabSources,
             &sourceUnresolvedPrefabSources,
             &deferredGeneratedModelPrefabLoads,
             this,
             projectRoot,
             sceneOwnerScope](
                NLS::Core::AssetId assetId,
                const std::string& subAssetKey)
                -> std::shared_ptr<const NLS::Engine::PrefabArtifact>
            {
                const auto cacheKey = assetId.ToString() + "\n" + subAssetKey;
                const auto cached = prefabArtifactCache.find(cacheKey);
                if (cached != prefabArtifactCache.end())
                    return cached->second;

                const auto assetPath = resolvePrefabSourcePath(assetId);
                if (assetPath.empty())
                {
                    sourceUnresolvedPrefabSources.insert(cacheKey);
                    prefabArtifactCache.emplace(cacheKey, nullptr);
                    return nullptr;
                }

                const auto absoluteSourcePath = (projectRoot / std::filesystem::path(assetPath)).lexically_normal();
                const bool sourceAssetExists = NLS::Core::FilesystemQuery::IsRegularFile(absoluteSourcePath).value;
                if (!sourceAssetExists)
                {
                    sourceMissingPrefabSources.insert(cacheKey);
                    prefabArtifactCache.emplace(cacheKey, nullptr);
                    return nullptr;
                }

                const bool generatedModelScene =
                    NLS::Core::InferAssetType(absoluteSourcePath) == NLS::Core::AssetType::ModelScene;
                if (generatedModelScene)
                    ++deferredGeneratedModelPrefabLoads;

                const auto artifactLoadBegin = std::chrono::steady_clock::now();
                NLS_LOG_INFO(
                    "[Startup] RestorePrefabInstances prefab artifact load begin assetPath=" +
                    assetPath +
                    " subAssetKey=" +
                    subAssetKey);
                std::string artifactLoadDiagnosticCode;
                std::string artifactLoadDiagnosticMessage;
                NLS::Editor::UnifiedPrefabLoadKey loadedPrefabKey;
                auto artifact = NLS::Editor::LoadSceneRestorePrefabArtifactReady(
                    prefabArtifactLoader,
                    projectRoot,
                    assetPath,
                    subAssetKey,
                    assetId,
                    absoluteSourcePath,
                    sceneOwnerScope,
                    false,
                    false,
                    &artifactLoadDiagnosticCode,
                    &artifactLoadDiagnosticMessage,
                    &loadedPrefabKey);
                NLS_LOG_INFO(
                    "[Startup] RestorePrefabInstances prefab artifact load end elapsedMs=" +
                    std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - artifactLoadBegin).count()) +
                    " assetPath=" +
                    assetPath +
                    " subAssetKey=" +
                    subAssetKey +
                    " loaded=" +
                    (artifact ? "true" : "false") +
                    " diagnosticCode=" +
                    artifactLoadDiagnosticCode +
                    " diagnosticMessage=" +
                    artifactLoadDiagnosticMessage);

                std::shared_ptr<const RendererDependencyTemplates> rendererTemplates;
                if (prefetchMeshes && generatedModelScene && artifact)
                {
                    rendererTemplates = NLS::Editor::TryGetImportedPrefabRendererDependencyTemplates(loadedPrefabKey);
                    if (!rendererTemplates || rendererTemplates->empty())
                        rendererTemplates = std::make_shared<const RendererDependencyTemplates>(
                            NLS::Editor::BuildImportedPrefabRendererDependencyTemplates(*artifact));
                    rendererTemplatesByPrefab.emplace(cacheKey, rendererTemplates);

                    const auto limit = startupReads.streamingBudget.meshPrewarmsPerFrame;
                    for (const auto& dependency : *rendererTemplates)
                    {
                        if (startupReads.meshLoadsByPath.size() >= limit)
                            break;
                        if (dependency.meshPath.empty() || startupReads.meshLoadsByPath.contains(dependency.meshPath))
                            continue;
                        RendererResourceResolutionTask task;
                        task.modelPath = dependency.meshPath;
                        if (!IsMeshTaskAlreadyCached(task))
                            StartMeshArtifactLoad(*this, task, startupReads);
                    }
                }
                else if (artifact && !m_context.IsStartupProgressivePrefabResources() && m_context.GetStartupResourcePrewarmMode() == StartupResourcePrewarmMode::Pipelined)
                {
                    std::vector<std::string> meshPaths;
                    meshPaths.reserve(artifact->resolvedAssets.size());
                    for (const auto& resolved : artifact->resolvedAssets)
                    {
                        if (resolved.expectedType == "Mesh" && !resolved.artifactPath.empty())
                            meshPaths.push_back(resolved.artifactPath);
                    }
                    if (!meshPaths.empty())
                    {
                        // The immutable prefab graph can be indexed while mesh artifacts are loaded and uploaded.
                        auto templatesFuture = std::async(std::launch::async, [artifact]
                        {
                            NLS_PROFILE_REGISTER_THREAD("Prefab Dependency Preparation");
                            return std::make_shared<const RendererDependencyTemplates>(
                                NLS::Editor::BuildImportedPrefabRendererDependencyTemplates(*artifact));
                        });
                        // Uploading every generated LOD at startup measured
                        // ~1.9s faster when limited to LOD0, but attaching the
                        // remaining LODs to live meshes after the window is
                        // shown reproduced a threaded-RHI submission abort.
                        // Keep the full LOD set on the startup path until the
                        // LOD attach can happen while threaded rendering is
                        // provably paused.
                        m_context.meshManager.PrewarmArtifactsPipelined(meshPaths);
                        try
                        {
                            rendererTemplates = templatesFuture.get();
                        }
                        catch (const std::exception& exception)
                        {
                            NLS_LOG_WARNING(std::string("Startup renderer dependency prewarm failed: ") +
                                exception.what());
                        }
                    }
                    if (rendererTemplates)
                        rendererTemplatesByPrefab.emplace(cacheKey, rendererTemplates);

                    // Mesh prewarm is safe here; material/texture prewarm is not. Loading materials
                    // through LoadArtifactWithoutTextures caches shaderless materials that the queue
                    // cannot repair. The progressive queue owns material/texture resolution and
                    // loads them with their shader passes intact.
                }

                if (artifact &&
                    !loadedPrefabKey.runtimeCacheIdentity.empty() &&
                    !loadedPrefabKey.prefabArtifactPath.empty() &&
                    m_context.residentPrefabPreviewRegistry != nullptr)
                {
                    if (auto sceneLease = m_context.residentPrefabPreviewRegistry->RegisterPrefabSnapshotForScene(
                            projectRoot,
                            assetId,
                            assetPath,
                            subAssetKey,
                            loadedPrefabKey.prefabArtifactPath,
                            loadedPrefabKey.runtimeCacheIdentity,
                            *artifact,
                            rendererTemplates.get());
                        sceneLease.has_value())
                    {
                        m_context.sceneResidentPrefabPreviewLeases.push_back(std::move(*sceneLease));
                    }
                }

                prefabArtifactCache.emplace(cacheKey, artifact);
                return artifact;
            },
            // The pipelined startup path already prewarms the full mesh/LOD set in the resolver
            // callback above. Running the synchronous prefab prewarm as well made it load the same
            // 456 meshes a second time (the 7s UploadGpuResources stage in Sponza startup logs).
            // Keep the synchronous pass only for the legacy startup pipeline.
            m_context.GetStartupResourcePrewarmMode() == StartupResourcePrewarmMode::Legacy);
    }
    for (const auto& stage : prefabRestoreStageStats.TopBottlenecks(
        NLS::Base::PerformanceStageDomain::Prefab,
        20u))
    {
        NLS_LOG_INFO(
            "[Startup] RestorePrefabInstances prefab stage " +
            stage.stageName +
            " totalMs=" +
            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(stage.totalDuration).count()) +
            " calls=" +
            std::to_string(stage.callCount));
        for (const auto& [counterName, counterValue] : stage.counters)
        {
            NLS_LOG_INFO(
                "[Startup] RestorePrefabInstances prefab stage counter stage=" +
                stage.stageName +
                " name=" +
                counterName +
                " value=" +
                std::to_string(counterValue));
        }
    }
    NLS_LOG_INFO(
        "[Startup] RestorePrefabInstances metadata restore elapsedMs=" +
        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - prefabMetadataRestoreBegin).count()) +
        " prefabArtifactLoads=" + std::to_string(prefabArtifactCache.size()) +
        " deferredGeneratedModelPrefabLoads=" + std::to_string(deferredGeneratedModelPrefabLoads) +
        " sourceUnresolved=" + std::to_string(sourceUnresolvedPrefabSources.size()) +
        " sourceMissing=" + std::to_string(sourceMissingPrefabSources.size()));
    const bool prefabRestoreCommitted =
        restoreResult.status == NLS::Editor::PrefabOperationStatus::Committed;
    if (!prefabRestoreCommitted)
    {
        NLS_LOG_WARNING(
            "Scene loaded with missing or unresolved prefab instance metadata: " +
            scenePath);
        for (const auto& diagnostic : restoreResult.diagnostics)
        {
            NLS_LOG_WARNING(
                "Scene prefab restore diagnostic code=" +
                diagnostic.code +
                " message=" +
                diagnostic.message);
        }
    }

    for (const auto& sourceKey : sourceMissingPrefabSources)
    {
        const auto separator = sourceKey.find('\n');
        if (separator == std::string::npos)
            continue;

        const auto prefabAssetGuid = NLS::Guid::Parse(sourceKey.substr(0u, separator));
        if (!prefabAssetGuid.IsValid())
            continue;

        m_context.prefabInstanceRegistry.MarkAssetMissing(
            NLS::Core::AssetId(prefabAssetGuid),
            sourceKey.substr(separator + 1u),
            true);
    }

    std::unordered_set<NLS::Editor::PrefabInstanceRecord*> queuedInstances;
    size_t skippedMissingInstances = 0u;
    auto FindCachedRestoredPrefabArtifact =
        [&prefabArtifactCache](const NLS::Editor::PrefabInstanceRecord& instance)
            -> const NLS::Engine::PrefabArtifact*
    {
        const auto cacheKey = instance.prefabAssetId.ToString() + "\n" + instance.prefabSubAssetKey;
        const auto cached = prefabArtifactCache.find(cacheKey);
        if (cached == prefabArtifactCache.end() || !cached->second)
            return nullptr;
        return cached->second.get();
    };
    auto queueGeneratedInstanceResources = [&](auto&& self, Engine::GameObject* object) -> void
    {
        if (!object || !object->IsAlive())
            return;

        auto* registeredInstance = m_context.prefabInstanceRegistry.FindInstance(*object);
        // Window-first startup skips the synchronous prewarm, so every restored root instance
        // needs the progressive queue. Legacy startup already bound editable instances.
        const bool queueInstanceResources = registeredInstance &&
            registeredInstance->instanceRoot == object &&
            (registeredInstance->generatedReadOnly ||
                m_context.IsStartupProgressivePrefabResources());
        if (queueInstanceResources &&
            queuedInstances.insert(registeredInstance).second)
        {
            if (m_context.prefabInstanceRegistry.IsAssetMissing(
                registeredInstance->prefabAssetId,
                registeredInstance->prefabSubAssetKey))
            {
                ++skippedMissingInstances;
                return;
            }
            auto sceneLoadResolutionOptions = BuildSceneLoadPrefabResourceResolutionOptions(
                prioritizeMeshArtifactLoadsUntilSaturated);
            if (prefetchMeshes)
                sceneLoadResolutionOptions.streamingBudget = startupReads.streamingBudget;
            const auto cacheKey = registeredInstance->prefabAssetId.ToString() +
                "\n" + registeredInstance->prefabSubAssetKey;
            if (const auto cached = rendererTemplatesByPrefab.find(cacheKey);
                cached != rendererTemplatesByPrefab.end())
            {
                sceneLoadResolutionOptions.rendererDependencyTemplates = cached->second;
            }
            QueuePrefabInstanceAssetResolution(
                registeredInstance,
                FindCachedRestoredPrefabArtifact(*registeredInstance),
                scenePath,
                {},
                sceneLoadResolutionOptions);
        }

        for (auto* child : object->GetChildren())
            self(self, child);
    };

    const auto resourceQueueBegin = std::chrono::steady_clock::now();
    for (auto* root : targetScene.GetGameObjects())
        queueGeneratedInstanceResources(queueGeneratedInstanceResources, root);
    NLS_LOG_INFO(
        "[Startup] RestorePrefabInstances resource queue elapsedMs=" +
        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - resourceQueueBegin).count()) +
        " queuedInstances=" + std::to_string(queuedInstances.size()) +
        " skippedMissingInstances=" + std::to_string(skippedMissingInstances));

    const auto hierarchyRefreshBegin = std::chrono::steady_clock::now();
    RefreshHierarchyAfterPrefabInstanceRegistration(m_panelsManager);
    NLS_LOG_INFO(
        "[Startup] RestorePrefabInstances hierarchy refresh elapsedMs=" +
        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - hierarchyRefreshBegin).count()));
    NLS_LOG_INFO(
        "[Startup] RestorePrefabInstances total elapsedMs=" +
        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - restoreBegin).count()));
    return prefabRestoreCommitted;
}

bool NLS::Editor::EditorActions::LoadSceneAdditiveFromDisk(const std::string& p_path, const bool p_absolute)
{
    if (m_playController.IsActive() ||
        !m_context.sceneManager.LoadSceneAdditive(p_path, p_absolute))
        return false;

    const auto loadedScenes = m_context.sceneManager.GetLoadedScenes();
    if (loadedScenes.empty())
        return false;
    const auto& added = loadedScenes.back();
    if (!added.scene)
        return false;
    const auto* document = m_context.sceneManager.GetLastLoadedSceneDocument(*added.scene);
    if (document && !RestorePrefabInstancesForSceneFromDisk(
        *added.scene, *document, added.sourcePath, false))
    {
        NLS_LOG_WARNING("Additive scene loaded with Prefab restore warnings: " + added.sourcePath);
    }
    return true;
}

void NLS::Editor::EditorActions::LoadSceneFromDisk(const std::string& p_path, bool p_absolute)
{
    if (m_playController.IsActive())
    {
        StopPlaying();
        PumpPlayRequests();
        if (m_playController.IsActive()) return;
    }

    if (!PromptSaveCurrentSceneIfDirty())
        return;

    struct SceneLoadProgressGuard
    {
        Context& context;
        ~SceneLoadProgressGuard()
        {
            // Explicit success/failure completion removes this key. On an
            // exception, close only this operation, including nested imports.
            try { context.CompleteTaskProgress(kSceneLoadProgressTaskKey, "Scene loading interrupted", EditorTaskState::Failed); }
            catch (...) {}
        }
    } sceneLoadProgressGuard{m_context};

    if (!m_context.sceneManager.LoadScene(
        p_path,
        p_absolute,
        [this](const Engine::SceneLoadProgress& progress)
        {
            m_context.PresentTaskProgress(
                kSceneLoadProgressTaskKey,
                progress.message,
                progress.normalizedProgress * 0.88f);
        }))
    {
        m_context.CompleteTaskProgress(kSceneLoadProgressTaskKey, "Scene loading failed", EditorTaskState::Failed);
        Dialogs::MessageBox message(
            "Scene loading failed",
            "The scene you are trying to load was not found or could not be read.",
            Dialogs::MessageBox::EMessageType::ERROR,
            Dialogs::MessageBox::EButtonLayout::OK);
        return;
    }

    m_context.PresentTaskProgress(kSceneLoadProgressTaskKey, "Restoring scene prefab instances", 0.92f);
    const bool prefabRestoreSucceeded = RestorePrefabInstancesForCurrentSceneFromDisk();
    m_context.CompleteTaskProgress(
        kSceneLoadProgressTaskKey,
        prefabRestoreSucceeded ? "Scene loaded" : "Scene loaded with prefab restore warnings");

    NLS_LOG_INFO("Scene loaded from disk: " + m_context.sceneManager.GetCurrentSceneSourcePath());
    m_panelsManager.GetPanelAs<SceneView>("Scene View").Focus();
}

bool NLS::Editor::EditorActions::IsCurrentSceneLoadedFromDisk() const
{
    return m_context.sceneManager.IsCurrentSceneLoadedFromDisk();
}

void NLS::Editor::EditorActions::SaveSceneChanges()
{
    if (SaveActivePrefabStage())
        return;

    if (IsCurrentSceneLoadedFromDisk())
    {
        const auto scenePath = m_context.sceneManager.GetCurrentSceneSourcePath();
        if (SaveCurrentSceneTo(scenePath))
            NLS_LOG_INFO("Current scene saved to: " + scenePath);
    }
    else
    {
        SaveAs();
    }
}

bool NLS::Editor::EditorActions::SaveActivePrefabStage()
{
    if(m_playController.IsActive())return false;
    if (!m_context.activePrefabStage.has_value())
        return false;

    auto& stage = *m_context.activePrefabStage;
    if (!stage.loaded)
    {
        if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
        {
            const auto scope = GetActivePrefabStageUndoScope();
            if (scope.IsValid())
            {
                NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>().InvalidateScope(
                    scope,
                    NLS::Editor::UndoInvalidationReason::ScopeClosed);
            }
        }
        ++m_prefabStageGeneration;
        m_context.activePrefabStage.reset();
        return false;
    }

    const auto projectRoot = ProjectRootFromAssetsPath(m_context.projectAssetsPath);
    const auto databaseRoots = MakeProjectEditorAssetRoots(projectRoot);
    if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots))
    {
        NLS_LOG_ERROR("Failed to refresh asset database before saving prefab stage.");
        return true;
    }

    auto assetPath = stage.prefabAssetPath;
    if (assetPath.empty())
        assetPath = NLS::Editor::AssetDatabase::GUIDToAssetPath(stage.prefabAssetId.ToString(), databaseRoots);

    auto prefab = assetPath.empty() ? std::optional<Engine::PrefabArtifact>{} : NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(assetPath, stage.prefabSubAssetKey, databaseRoots);

    if (!prefab.has_value())
    {
        NLS_LOG_ERROR("Failed to load prefab artifact for active prefab stage save.");
        return true;
    }

    auto result = PrefabUtilityFacade().SavePrefabContents(
        stage,
        *prefab,
        &m_context.prefabInstanceRegistry);
    if (result.status != PrefabOperationStatus::Committed)
    {
        for (const auto& diagnostic : result.diagnostics)
            NLS_LOG_ERROR(diagnostic.code + ": " + diagnostic.message);
        return true;
    }

    bool sourceWritten = true;
    if (!assetPath.empty() && !result.prefabSourceText.empty())
    {
        sourceWritten = RewriteTextAssetPreservingMeta(databaseRoots, projectRoot, assetPath, result.prefabSourceText);
        if (!sourceWritten)
        {
            stage.dirty = true;
            NLS_LOG_ERROR("Failed to write active prefab stage source asset: " + assetPath);
        }
    }

    if (!sourceWritten)
    {
        m_context.sceneManager.MarkCurrentSceneDirty();
        return true;
    }

    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
    {
        NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>().MarkSaved(
            GetActivePrefabStageUndoScope());
    }

    NLS_LOG_INFO("Active prefab stage saved.");

    m_context.sceneManager.MarkCurrentSceneDirty();
    return true;
}

bool NLS::Editor::EditorActions::CloseActivePrefabStage(bool saveBeforeClose)
{
    if (!m_context.activePrefabStage.has_value())
        return true;

    if (saveBeforeClose && !SaveActivePrefabStage())
        return false;

    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
    {
        const auto scope = GetActivePrefabStageUndoScope();
        if (scope.IsValid())
        {
            NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>().InvalidateScope(
                scope,
                NLS::Editor::UndoInvalidationReason::ScopeClosed);
        }
    }
    ++m_prefabStageGeneration;
    m_context.activePrefabStage.reset();
    RefreshHierarchyAfterPrefabInstanceRegistration(m_panelsManager);
    NLS_LOG_INFO("Closed prefab stage.");
    return true;
}

bool NLS::Editor::EditorActions::OpenPrefabStageFromAsset(std::string assetPath,
    std::string subAssetKey, std::string& error)
{
    if (assetPath.empty())
    {
        error = "The prefab asset path is empty.";
        return false;
    }
    auto assetsPath = std::filesystem::path(m_context.projectAssetsPath);
    if (assetsPath.filename().empty() && assetsPath.has_parent_path())
        assetsPath = assetsPath.parent_path();
    const auto projectRoot = assetsPath.parent_path();
    if (projectRoot.empty())
    {
        error = "The project asset root is unavailable.";
        return false;
    }

    const auto databaseRoots = NLS::Editor::MakeProjectEditorAssetRoots(projectRoot);
    if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots))
    {
        error = "The asset database could not be refreshed before opening the prefab.";
        return false;
    }
    if (!NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(assetPath, false, databaseRoots))
    {
        error = "The prefab artifact is stale; reimport the asset before opening it.";
        return false;
    }
    // Resolve the sub-asset key against the imported manifest: nested prefab references may carry
    // an artifact path instead of the manifest key, and a guessed key would fail to load.
    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(assetPath, databaseRoots);
    if (!manifest.has_value())
    {
        error = "The prefab artifact manifest is unavailable.";
        return false;
    }
    const auto isPrefabKey = [&manifest](const std::string& key)
    {
        return std::any_of(manifest->subAssets.begin(), manifest->subAssets.end(),
            [&key](const NLS::Core::ImportedArtifact& artifact)
            {
                return artifact.artifactType == NLS::Core::ArtifactType::Prefab &&
                    artifact.subAssetKey == key;
            });
    };
    if (!isPrefabKey(subAssetKey))
    {
        subAssetKey.clear();
        if (isPrefabKey(manifest->primarySubAssetKey))
            subAssetKey = manifest->primarySubAssetKey;
        else if (const auto prefabArtifact = std::find_if(manifest->subAssets.begin(),
                     manifest->subAssets.end(), [](const NLS::Core::ImportedArtifact& artifact)
                     {
                         return artifact.artifactType == NLS::Core::ArtifactType::Prefab;
                     });
                 prefabArtifact != manifest->subAssets.end())
            subAssetKey = prefabArtifact->subAssetKey;
    }
    if (subAssetKey.empty())
        subAssetKey = "prefab:" + std::filesystem::path(assetPath).stem().generic_string();
    auto prefab = NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(assetPath, subAssetKey, databaseRoots);
    if (!prefab.has_value())
    {
        error = "The prefab artifact could not be loaded.";
        return false;
    }

    auto stage = NLS::Editor::PrefabUtilityFacade().LoadPrefabContents({
        &*prefab,
        prefab->assetId,
        subAssetKey,
        prefab->generatedModelPrefab,
        assetPath});
    if (stage.status != NLS::Editor::PrefabOperationStatus::Committed)
    {
        error = stage.diagnostics.empty()
            ? "The prefab stage could not be created."
            : stage.diagnostics.front().message;
        return false;
    }
    if (m_context.activePrefabStage.has_value() && !CloseActivePrefabStage(false))
    {
        error = "The existing prefab stage could not be closed.";
        return false;
    }
    m_context.activePrefabStage = std::move(stage.stage);
    NotifyPrefabStageOpened();
    if (auto* hierarchy = m_panelsManager.TryGetPanelAs<NLS::Editor::Hierarchy>("Hierarchy"))
        hierarchy->InvalidateBuild();
    if (auto* sceneView = m_panelsManager.TryGetPanelAs<NLS::Editor::SceneView>("Scene View"))
        sceneView->Focus();
    NLS_LOG_INFO("Opened prefab stage: " + assetPath);
    return true;
}

bool NLS::Editor::EditorActions::PingAsset(std::string projectRelativePath)
{
    if (projectRelativePath.empty())
        return false;
    auto* browser = NLS::Editor::AssetBrowser::GetActiveInstance();
    if (browser == nullptr)
        browser = m_panelsManager.TryGetPanelAs<NLS::Editor::AssetBrowser>("Asset Browser");
    if (browser != nullptr)
    {
        browser->RevealAsset(std::move(projectRelativePath));
        return true;
    }
    return false;
}

void NLS::Editor::EditorActions::SaveAs()
{
    if (m_playController.IsActive()) { NLS_LOG_WARNING("Scene saving is disabled during Play."); return; }
    Dialogs::SaveFileDialog dialog("New Scene", m_context.projectAssetsPath + "New Scene", {"Nullus Scene", "*.scene"});

    if (!dialog.Result().empty())
    {
        if (NLS::Core::FilesystemQuery::Exists(dialog.Result()).value)
        {
            Dialogs::MessageBox message("File already exists!", "The file \"" + dialog.Result() + "\" already exists.\n\nUsing this file as the new home for your scene will erase any content stored in this file.\n\nAre you ok with that?", Dialogs::MessageBox::EMessageType::WARNING, Dialogs::MessageBox::EButtonLayout::YES_NO);
            switch (message.GetUserAction())
            {
                case Dialogs::MessageBox::EUserAction::YES:
                    break;
                case Dialogs::MessageBox::EUserAction::NO:
                    return;
            }
        }

        if (SaveCurrentSceneTo(dialog.Result()))
            NLS_LOG_INFO("Current scene saved to: " + dialog.Result());
    }
}

void NLS::Editor::EditorActions::SynchronizeEditSceneDirtyMarker()
{
    // The Inspector, Scene View undo commands and hierarchy commands all commit
    // edits through the global Undo service. Those paths record the edit against
    // the same scene scope this function reads, and none of them can call
    // MarkCurrentSceneDirty themselves: the service owns the timeline, and
    // marking there would raise the marker before the write had been accepted.
    //
    // So the marker is derived from the timeline instead: an edit raises
    // SceneManager's dirty flag, which is what PromptSaveCurrentSceneIfDirty
    // reads and what the window title and the Hierarchy root already listen to.
    //
    // The marker is only ever raised here, never lowered. A save and a scene load
    // lower it themselves; the timeline cannot be the sole authority because the
    // scene also has dirty producers that never enter it (asset rename propagation
    // clears a mesh or material reference in place).
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
        return;

    auto& undo = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
    auto& manager = m_context.sceneManager;
    for (const auto& sceneInfo : manager.GetLoadedScenes())
    {
        auto* scene = sceneInfo.scene;
        if (!scene)
            continue;
        const bool scopeDirty = IsEditSceneScopeDirty(undo, GetUndoScopeForScene(*scene));
        const bool playSandboxScene = manager.IsPlaySandboxActive() && manager.GetCurrentScene() == scene;
        if (ShouldMarkEditSceneDirty(playSandboxScene, scopeDirty, manager.HasUnsavedSceneChanges(*scene)))
            manager.MarkSceneDirty(*scene);
    }
}

bool NLS::Editor::EditorActions::PromptSaveCurrentSceneIfDirty()
{
    if(m_playController.IsActive())
    { StopPlaying();PumpPlayRequests();if(m_playController.IsActive())return false; }
    const auto& diagnostics = m_context.GetDiagnosticsSettings();
    if (!diagnostics.editorValidationSceneReadbackOutput.empty() ||
        !diagnostics.editorValidationSceneReadbackSummary.empty())
    {
        return true;
    }

    if(m_context.activePrefabStage && m_context.activePrefabStage->dirty)
    {
        Dialogs::MessageBox stagePrompt("Unsaved Prefab Stage Changes",
            "The Prefab Stage has unsaved changes.\n\nDo you want to save them before continuing?",
            Dialogs::MessageBox::EMessageType::QUESTION,Dialogs::MessageBox::EButtonLayout::YES_NO_CANCEL);
        switch(stagePrompt.GetUserAction())
        {
            case Dialogs::MessageBox::EUserAction::YES: if(!SaveActivePrefabStage())return false;break;
            case Dialogs::MessageBox::EUserAction::NO: break;
            default: return false;
        }
    }
    for (const auto& sceneInfo : m_context.sceneManager.GetLoadedScenes())
    {
        if (!sceneInfo.scene || !sceneInfo.dirty)
            continue;

        Dialogs::MessageBox message(
            "Unsaved Scene Changes",
            "Scene \"" + sceneInfo.name + "\" has unsaved changes.\n\nDo you want to save it before continuing?",
            Dialogs::MessageBox::EMessageType::QUESTION,
            Dialogs::MessageBox::EButtonLayout::YES_NO_CANCEL);
        switch (message.GetUserAction())
        {
        case Dialogs::MessageBox::EUserAction::YES:
        {
            const auto path = m_context.sceneManager.GetSceneSourcePath(*sceneInfo.scene);
            if (path.empty())
                SaveSceneAs(*sceneInfo.scene);
            else
                static_cast<void>(SaveSceneTo(*sceneInfo.scene, path));
            if (m_context.sceneManager.HasUnsavedSceneChanges(*sceneInfo.scene))
                return false;
            break;
        }
        case Dialogs::MessageBox::EUserAction::NO:
            break;
        case Dialogs::MessageBox::EUserAction::CANCEL:
        default:
            return false;
        }
    }
    return true;
}


std::optional<std::string> NLS::Editor::EditorActions::SelectBuildFolder()
{
    Dialogs::SaveFileDialog dialog("Build location", "", {"Game Build", ".."});
    if (!dialog.Result().empty())
    {
        std::string result = dialog.Result();
        result = std::string(result.data(), result.data() + result.size() - std::string("..").size()) + "\\"; // remove auto extension
        if (!NLS::Core::FilesystemQuery::Exists(result).value)
            return result;
        else
        {
            Dialogs::MessageBox message("Folder already exists!", "The folder \"" + result + "\" already exists.\n\nPlease select another location and try again", Dialogs::MessageBox::EMessageType::WARNING, Dialogs::MessageBox::EButtonLayout::OK);
            return {};
        }
    }
    else
    {
        return {};
    }
}

void NLS::Editor::EditorActions::Build(bool p_autoRun, bool p_tempFolder, const std::string& p_profileId)
{
    std::string destinationFolder;

    if (p_tempFolder)
    {
        destinationFolder = "TempBuild";
        // The try/catch became an explicit check: the facade reports through bool + diagnostics instead of
        // throwing, so the catch could never fire. The user-visible dialog and the early return are unchanged.
        {
            std::string cleanupDiagnostics;
            if (!NLS::Core::GetFileSystem().Delete(destinationFolder, /*recurse=*/true, &cleanupDiagnostics))
            {
                Dialogs::MessageBox message("Temporary build failed", "The temporary folder is currently being used by another process", Dialogs::MessageBox::EMessageType::ERROR, Dialogs::MessageBox::EButtonLayout::OK);
                return;
            }
        }
    }
    else if (auto res = SelectBuildFolder(); res.has_value())
        destinationFolder = res.value();
    else
        return; // Operation cancelled (No folder selected)

    BuildAtLocation("", destinationFolder, p_autoRun, p_profileId);
}

void NLS::Editor::EditorActions::BuildAtLocation(
    const std::string& p_configuration,
    const std::string p_buildPath,
    bool p_autoRun,
    const std::string& p_profileId)
{
    (void)p_configuration;
    const auto logBuild = [](NLS::Debug::ELogLevel level, const std::string& message)
    {
        NLS::Debug::Logger::LogWithContext(message, level, NLS::Debug::ELogMode::CONSOLE_AND_FILE,
            __FILE__, __LINE__, __func__, NLS::Debug::ELogSource::Build);
    };

    // The packaging pipeline must see saved scenes and assets: a build that
    // silently mixed an unsaved editor state with cooked content would ship
    // something the user never saw. Persist first, then hand the project to
    // NullusBuild so the editor and CI run the exact same code path.
    if (!PromptSaveCurrentSceneIfDirty())
        return;
    if (m_context.sceneManager.HasUnsavedSceneChanges())
    {
        Dialogs::MessageBox message(
            "Build cancelled",
            "The project still has unsaved changes. Save them before building.",
            Dialogs::MessageBox::EMessageType::WARNING,
            Dialogs::MessageBox::EButtonLayout::OK);
        return;
    }

    const auto nullusBuild = NLS::Platform::FindExecutable("NullusBuild.exe");
    if (!nullusBuild.has_value())
    {
        logBuild(NLS::Debug::ELogLevel::LOG_ERROR, "NullusBuild.exe was not found next to the editor. Build the NullusBuild target first.");
        Dialogs::MessageBox message(
            "Build Failure",
            "NullusBuild.exe was not found next to the editor.\n\nBuild the NullusBuild target before packaging.",
            Dialogs::MessageBox::EMessageType::ERROR,
            Dialogs::MessageBox::EButtonLayout::OK);
        return;
    }

    std::vector<std::string> arguments {
        "build",
        "--project", m_context.projectFilePath,
        "--output", p_buildPath};

    const auto profile = p_profileId.empty()
        ? m_context.projectSettings.GetOrDefault<std::string>("build_profile", std::string {})
        : p_profileId;
    if (!profile.empty())
    {
        arguments.push_back("--profile");
        arguments.push_back(profile);
    }

    // Pass the editor executable's directory as the player template search
    // root: the editor ships next to the same Game.exe it was built with.
    const auto editorDirectory = NLS::Platform::GetCurrentExecutablePath().parent_path();
    arguments.push_back("--player");
    arguments.push_back(editorDirectory.string());

    BuildEvent.Invoke();
    logBuild(NLS::Debug::ELogLevel::LOG_INFO, "Packaging with NullusBuild: " + nullusBuild->string());
    const auto launch = NLS::Platform::Launch(*nullusBuild, arguments);
    if (!launch.success)
    {
        logBuild(NLS::Debug::ELogLevel::LOG_ERROR, "NullusBuild failed to start: " + launch.errorMessage);
        Dialogs::MessageBox message(
            "Build Failure",
            "NullusBuild could not be started:\n" + launch.errorMessage,
            Dialogs::MessageBox::EMessageType::ERROR,
            Dialogs::MessageBox::EButtonLayout::OK);
        return;
    }

    logBuild(NLS::Debug::ELogLevel::LOG_INFO, "NullusBuild started; follow the build report under the output directory for results.");

    if (p_autoRun)
    {
        Dialogs::MessageBox message(
            "Build started",
            "Packaging runs in NullusBuild. Launch the game from the output directory once the build report says the build succeeded.",
            Dialogs::MessageBox::EMessageType::INFORMATION,
            Dialogs::MessageBox::EButtonLayout::OK);
    }
}

void NLS::Editor::EditorActions::DelayAction(std::function<void()> p_action, uint32_t p_frames)
{
    std::lock_guard lock(m_delayedActionsMutex);
    m_delayedActions.emplace_back(p_frames + 1, std::move(p_action));
}

void NLS::Editor::EditorActions::ScheduleImportedResourceTrim()
{
    if (m_importedResourceTrimScheduled)
        return;

    m_importedResourceTrimScheduled = true;
    DelayAction(
        [this]
        {
            m_importedResourceTrimScheduled = false;
            const auto refreshResult = NLS::Editor::RefreshPrefabInstanceResourceOwnersForTrim(
                m_context.resourceLifetimeRegistry,
                m_context.prefabInstanceRegistry);
            if (refreshResult.hasDeferredGeneratedInstances)
            {
                return;
            }

            // Shared with the standalone runtime: one slice, one lease/eviction
            // rule set, bounded per frame. The editor keeps its own cadence and
            // reschedules while work remains instead of owning a second policy.
            NLS::Core::ResourceCacheTrimBudget budget;
            budget.maxCandidatesPerSlice = kImportedResourceTrimCandidatesPerSlice;
            budget.maxBytesPerSlice = kImportedResourceTrimBytesPerSlice;
            const auto result = NLS::Core::TrimRegisteredResourceCaches(
                m_context.resourceLifetimeRegistry,
                budget);

            if (result.budgetExhausted)
                ScheduleImportedResourceTrim();
        },
        1);
}

NLS::Editor::EditorActions::SceneMutationToken NLS::Editor::EditorActions::CaptureSceneMutationToken() const
{
    return {m_mainSceneGeneration, m_prefabStageGeneration};
}

NLS::Editor::UndoScopeId NLS::Editor::EditorActions::GetUndoScopeForScene(
    const Engine::Scene& scene) const
{
    if (m_context.activePrefabStage.has_value() &&
        m_context.activePrefabStage->stageScene.get() == &scene)
    {
        return GetActivePrefabStageUndoScope();
    }

    if (m_context.sceneManager.IsPlaySandboxActive() &&
        m_context.sceneManager.GetCurrentScene() == &scene)
        return { NLS::Editor::UndoScopeKind::Scene,
            "play-scene:" + std::to_string(m_playController.GetSessionId()), m_playController.GetSessionId() };

    const auto sessionId = m_context.sceneManager.GetSceneSessionId(scene);
    if (sessionId == 0u)
        return {};
    return {
        NLS::Editor::UndoScopeKind::Scene,
        "scene-session:" + std::to_string(sessionId),
        sessionId};
}

NLS::Editor::UndoScopeId NLS::Editor::EditorActions::GetActivePrefabStageUndoScope() const
{
    if (!m_context.activePrefabStage.has_value())
        return {};

    const auto& stage = *m_context.activePrefabStage;
    auto stableKey = stage.prefabAssetPath;
    if (stableKey.empty() && stage.prefabAssetId.IsValid())
        stableKey = "asset:" + stage.prefabAssetId.ToString();
    if (stableKey.empty())
        return {};

    return {
        NLS::Editor::UndoScopeKind::PrefabStage,
        std::move(stableKey),
        m_prefabStageGeneration};
}

void NLS::Editor::EditorActions::NotifyPrefabStageOpened()
{
    ++m_prefabStageGeneration;
}

ListenerID NLS::Editor::EditorActions::TrackGameObjectDestroyedListener(
    std::function<void(Engine::GameObject&)> callback)
{
    if (!callback)
        return InvalidListenerID;

    const auto listener = Engine::GameObject::DestroyedEvent += std::move(callback);
    {
        std::lock_guard lock(m_gameObjectDestroyedListenersMutex);
        m_gameObjectDestroyedListeners.push_back(listener);
    }
    return listener;
}

void NLS::Editor::EditorActions::ReleaseGameObjectDestroyedListener(ListenerID listener)
{
    if (listener == InvalidListenerID)
        return;

    bool tracked = false;
    {
        std::lock_guard lock(m_gameObjectDestroyedListenersMutex);
        const auto found = std::find(
            m_gameObjectDestroyedListeners.begin(),
            m_gameObjectDestroyedListeners.end(),
            listener);
        if (found != m_gameObjectDestroyedListeners.end())
        {
            m_gameObjectDestroyedListeners.erase(found);
            tracked = true;
        }
    }

    if (tracked)
        Engine::GameObject::DestroyedEvent -= listener;
}

void NLS::Editor::EditorActions::ReleaseTrackedGameObjectDestroyedListeners()
{
    std::vector<ListenerID> listeners;
    {
        std::lock_guard lock(m_gameObjectDestroyedListenersMutex);
        listeners = std::move(m_gameObjectDestroyedListeners);
        m_gameObjectDestroyedListeners.clear();
    }

    for (const auto listener : listeners)
    {
        if (listener != InvalidListenerID)
            Engine::GameObject::DestroyedEvent -= listener;
    }
}

bool NLS::Editor::EditorActions::TrackBackgroundTask(
    std::function<void()> task,
    const NLS::Base::JobPriority priority)
{
    return m_backgroundTasks.Track(std::move(task), priority);
}

bool NLS::Editor::EditorActions::TrackOpportunisticBackgroundTask(
    std::function<void()> task,
    const NLS::Base::JobPriority priority)
{
    return m_backgroundTasks.TrackOpportunistic(std::move(task), priority);
}

void NLS::Editor::EditorActions::ExecuteDelayedActions()
{
    BeginSceneLoadRendererResourceBudgetFrame();

    std::vector<std::pair<uint32_t, std::function<void()>>> pendingActions;
    {
        std::lock_guard lock(m_delayedActionsMutex);
        pendingActions = std::move(m_delayedActions);
        m_delayedActions.clear();
    }

    std::vector<std::pair<uint32_t, std::function<void()>>> remainingActions;
    for (auto& action : pendingActions)
    {
        if (action.first > 0u)
            --action.first;

        if (action.first == 0u)
            action.second();
        else
            remainingActions.push_back(std::move(action));
    }

    if (!remainingActions.empty())
    {
        std::lock_guard lock(m_delayedActionsMutex);
        m_delayedActions.insert(
            m_delayedActions.end(),
            std::make_move_iterator(remainingActions.begin()),
            std::make_move_iterator(remainingActions.end()));
    }
}

NLS::Editor::Context& NLS::Editor::EditorActions::GetContext()
{
    return m_context;
}

NLS::Editor::PanelsManager& NLS::Editor::EditorActions::GetPanelsManager()
{
    return m_panelsManager;
}

void NLS::Editor::EditorActions::ResetLayout()
{
    DelayAction([this] { m_panelsManager.ResetLayout(); });
}

void NLS::Editor::EditorActions::ApplyLayoutPreset(const std::string& p_presetId)
{
    DelayAction([this, p_presetId]()
    {
        const std::filesystem::path layoutPath =
            std::filesystem::path(m_context.editorAssetsPath) / "Settings" / ("layout_" + p_presetId + ".docklayout");
        PanelsManager::Layout preset;
        if (!UI::DockLayoutPersistence::LoadFromFile(layoutPath.string(), preset) || preset.empty())
        {
            NLS_LOG_WARNING("Editor layout preset could not be loaded: " + layoutPath.string());
            return;
        }

        m_panelsManager.ResetLayout();
        m_panelsManager.RestoreLayout(preset);
        std::filesystem::path treePath = layoutPath;
        treePath.replace_extension(".docktree");
        std::ifstream treeFile(treePath, std::ios::binary);
        if (treeFile)
        {
            std::ostringstream contents;
            contents << treeFile.rdbuf();
            if (!contents.str().empty())
                m_panelsManager.SetWorkspaceLayout(contents.str());
        }
        NLS_LOG_INFO("Applied editor layout preset: " + p_presetId);
    });
}

void NLS::Editor::EditorActions::SaveCustomLayout()
{
    DelayAction([this]
    {
        if (!m_panelsManager.SaveCustomLayout("Custom"))
            NLS_LOG_WARNING("Could not save custom editor layout.");
    });
}

void NLS::Editor::EditorActions::LoadCustomLayout(const std::string& name)
{
    DelayAction([this, name]
    {
        if (!m_panelsManager.LoadCustomLayout(name))
            NLS_LOG_WARNING("Could not load custom editor layout: " + name);
    });
}

void NLS::Editor::EditorActions::DeleteCustomLayout(const std::string& name)
{
    DelayAction([this, name]
    {
        if (!m_panelsManager.DeleteCustomLayout(name))
            NLS_LOG_WARNING("Could not delete custom editor layout: " + name);
    });
}

NLS::Editor::EditorActions::EEditorMode NLS::Editor::EditorActions::GetCurrentEditorMode() const
{
    return m_editorMode;
}

void NLS::Editor::EditorActions::SetEditorMode(EEditorMode p_newEditorMode)
{
    m_editorMode = p_newEditorMode;
    EditorModeChangedEvent.Invoke(m_editorMode);
}

void NLS::Editor::EditorActions::StartPlaying() { m_playController.RequestPlay(); }
void NLS::Editor::EditorActions::PauseGame() { m_playController.RequestPause(); }
void NLS::Editor::EditorActions::StopPlaying() { m_playController.RequestStop(); }
void NLS::Editor::EditorActions::NextFrame() { m_playController.RequestStep(); }

bool NLS::Editor::EditorActions::EnterPlaySession(uint64_t sessionId, std::string& error)
{
    m_context.WaitForStartupAssets();
    if(HasBlockingSceneLoadRendererResourceResolution())
    {error="Wait for the current scene's required resources before entering Play.";return false;}
    if (m_context.managedScriptDebugSession)
    {
        auto& build = *m_context.managedScriptDebugSession;
        if (build.HasPendingBuild())
        {
            // Entering Play waits for script compilation to finish rather than rejecting the
            // request; pump the build to completion here (bounded, so a stuck build cannot hang
            // the editor).
            NLS_LOG_INFO("[Play] Waiting for script compilation to finish before entering Play.");
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
            while (build.HasPendingBuild())
            {
                build.Poll();
                if (!build.HasPendingBuild())
                    break;
                if (std::chrono::steady_clock::now() >= deadline)
                {
                    error = "Timed out waiting for script compilation before entering Play.";
                    NLS_LOG_ERROR(error);
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        if (!build.GetLastStatus().Succeeded())
        {
            error = build.GetLastStatus().message.empty()
                ? "Script compilation failed; fix the errors before entering Play."
                : build.GetLastStatus().message;
            return false;
        }
    }
    auto& undo = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
    if (undo.IsPending() || undo.IsPoisoned() || undo.IsFrozen())
    {
        error = "Cannot enter Play while editor history is unavailable.";
        NLS_LOG_WARNING(error);
        return false;
    }
    if (undo.HasActiveEditSession())
    {
        const auto cancelled = undo.RequestUndo();
        if (cancelled.state != NLS::Editor::UndoRequestState::Completed || undo.HasActiveEditSession())
        {
            error = "The active editor edit could not be cancelled: " + cancelled.message;
            return false;
        }
    }
    if (!m_context.sceneManager.GetCurrentScene()) { error = "No scene is loaded."; return false; }
    if (!m_context.scriptRuntime.IsInitialized())
    {
        const auto initialized = m_context.scriptRuntime.Initialize(m_context.scriptRuntime.GetApi());
        if (!initialized.Succeeded())
        {
            error = "Cannot enter Play: " + initialized.message;
            NLS_LOG_ERROR(error);
            return false;
        }
    }
    const auto domain = undo.BeginPlayDomain(sessionId);
    if (domain.state != NLS::Editor::UndoRequestState::Completed) { error = domain.message; return false; }
    m_playMementoValid = true;
    m_inspectorSelectionBeforePlay=NLS::Editor::EditorSelectionService::Get().GetSelection();
    // Retained Hierarchy keeps expansion by object identity and needs no legacy widget snapshot.
    const auto* focused = m_panelsManager.GetRegistry().GetFocused();
    m_focusedPanelBeforePlay = focused ? focused->GetIdentity() : std::string{};
    if (auto* selected = GetSelectedGameObject()) m_selectionBeforePlay = selected->GetInstanceID();
    else m_selectionBeforePlay = NLS::InstanceID_None;
    m_layoutBeforePlay = m_panelsManager.CaptureLayout();
    m_prefabStageBeforePlay = std::move(m_context.activePrefabStage);
    m_context.activePrefabStage.reset();
    undo.Freeze(NLS::Editor::UndoFreezeReason::PlayMode);
    m_playActivationFrozen = true;
    UnselectGameObject();
    if (!NLS::Scripting::ConfigureProjectPhysicsTiming(m_runtimePlaySession,m_context.projectSettings,error)) return false;
    const bool preloadReferences = m_context.projectSettings.GetOrDefault<bool>("play_mode_preload_references", false);
    if (!m_context.sceneManager.BeginPlaySandbox(&error, preloadReferences))
        return false;
    m_runtimePlaySession.ConfigureInput(m_context.inputManager->GetInputSystem(), &m_context.inputManager->GetPlatformBackend());
    const auto begun = m_runtimePlaySession.Begin(m_context.scriptRuntime, m_context.sceneManager, sessionId, m_context.audioDevice);
    if (!begun.Succeeded()) { error = begun.message; return false; }
    PlayEvent.Invoke();
    const auto& presentation=m_panelsManager.GetPanelAs<NLS::Editor::GameView>("Game View").GetPresentation();
    m_runtimePlaySession.ConfigureUI(std::max(1u,presentation.width),std::max(1u,presentation.height),
        m_context.window ? m_context.window->GetDpiScale() : 1.0f,
        static_cast<uint32_t>(EditorSettings::GetGameViewSettingsObject().display));
    m_context.sceneManager.GetCurrentScene()->Play();
    auto& view = m_panelsManager.GetPanelAs<NLS::Editor::GameView>("Game View");
    view.BeginPlayPreview();
    undo.Unfreeze(NLS::Editor::UndoFreezeReason::PlayMode);
    m_playActivationFrozen = false;
    NLS_LOG_INFO("Editor entered Play session " + std::to_string(sessionId));
    return true;
}

bool NLS::Editor::EditorActions::ExitPlaySession(std::string& error)
{
    auto& undo = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
    if (!m_playMementoValid && !m_context.sceneManager.IsPlaySandboxActive() && !m_runtimePlaySession.IsActive() && !undo.GetPlayDomainId()) return true;
    m_runtimePlaySession.PrepareToStop();
    if (undo.IsPending()) { error="An asynchronous editor edit must finish before Play can stop."; return false; }
    if (m_playActivationFrozen) { undo.Unfreeze(NLS::Editor::UndoFreezeReason::PlayMode); m_playActivationFrozen=false; }
    if (undo.HasActiveEditSession())
    {
        const auto cancelled=undo.RequestUndo();
        if (cancelled.state != NLS::Editor::UndoRequestState::Completed) { error=cancelled.message; return false; }
    }
    undo.Freeze(NLS::Editor::UndoFreezeReason::PlayMode);
    m_playActivationFrozen=true;
    if(m_context.driver && NLS::Render::DriverRendererAccess::IsThreadedRenderingEnabled(*m_context.driver) &&
        !NLS::Render::DriverRendererAccess::TryDrainThreadedRendering(*m_context.driver))
    {error="Rendering could not retire the Play session. The scene remains protected for Stop recovery.";return false;}
    // Retire gameplay independently of the editor's optional script host.
    // A missing assembly must not trap Stop/Close behind a frozen Undo domain.
    const auto ended=m_runtimePlaySession.End(false);
    if (!ended.Succeeded()) { error="Could not stop the Play session: "+ended.message; return false; }
    if (!m_context.scriptRuntime.IsInitialized())
    {
        const auto restored=m_context.scriptRuntime.EndPlaySession();
        if (!restored.Succeeded())
            NLS_LOG_ERROR("Play stopped; editor scripting is unavailable: " + restored.message);
    }
    if (m_context.sceneManager.IsPlaySandboxActive())
    {
        UnselectGameObject();
        if (!m_context.sceneManager.DiscardPlaySandbox(&error)) return false;
    }
    if (m_playMementoValid)
    {
        m_context.activePrefabStage = std::move(m_prefabStageBeforePlay);
        m_prefabStageBeforePlay.reset();
        m_context.sceneManager.SceneLoadEvent.Invoke();
        m_panelsManager.GetPanelAs<NLS::Editor::GameView>("Game View").EndPlayPreview();
        m_panelsManager.RestoreLayout(m_layoutBeforePlay);
        if (m_selectionBeforePlay != NLS::InstanceID_None)
        {
            auto* object = NLS::Object::IDToPointerNoThreadCheck(m_selectionBeforePlay);
            if (auto* selected = dynamic_cast<Engine::GameObject*>(object)) SelectGameObject(*selected);
        }
        NLS::Editor::EditorSelectionService::Get().SetSelection(std::move(m_inspectorSelectionBeforePlay));
        // Restored only for the panel that captured it: the core panel's expansion survives on its own, and restoring an
        // empty set into it would be meaningless.
        m_expandedBeforePlay.clear();
        m_panelsManager.GetRegistry().SetFocused(m_focusedPanelBeforePlay);
        m_focusedPanelBeforePlay.clear();
        m_playMementoValid = false;
        m_layoutBeforePlay.clear();
        m_selectionBeforePlay = NLS::InstanceID_None;
    }
    const auto restored = undo.EndPlayDomain();
    if (restored.state != NLS::Editor::UndoRequestState::Completed) { error=restored.message; return false; }
    if (m_playActivationFrozen)
    {
        NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>().Unfreeze(
            NLS::Editor::UndoFreezeReason::PlayMode);
        m_playActivationFrozen = false;
    }
    return true;
}

Engine::GameObject* NLS::Editor::EditorActions::CreateEmptyGameObject(bool p_focusOnCreation, Engine::GameObject* p_parent, const std::string& p_name)
{
    auto* creationScene = ResolveGameObjectCreationScene(m_context, p_parent);
    if (!creationScene)
    {
        NLS_LOG_ERROR("Failed to create GameObject without an editable active scene");
        return nullptr;
    }

    auto& instance = p_name.empty() ? creationScene->CreateGameObject() : creationScene->CreateGameObject(p_name);

    if (p_parent)
        instance.SetParent(*p_parent);

    if (p_focusOnCreation)
        SelectGameObject(instance);

    NLS_LOG_INFO("GameObject created");
    MarkGameObjectCreationSceneDirty(m_context, *creationScene);

    return &instance;
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectWithModel(const std::string& p_path, bool p_focusOnCreation, Engine::GameObject* p_parent, const std::string& p_name)
{
    if (const auto primitiveType = NLS::Engine::TryGetPrimitiveTypeFromMeshResourcePath(p_path))
        return CreatePrimitive(*primitiveType, p_focusOnCreation, p_parent);

    auto* instance = CreateEmptyGameObject(false, p_parent, p_name);
    if (!instance)
        return nullptr;

    auto meshFilter = instance->AddComponent<Engine::MeshFilter>();
    auto meshRenderer = instance->AddComponent<Engine::MeshRenderer>();

    meshFilter->SetMeshPath(p_path);

    const auto material = GetOrCreateEditorDefaultMaterial(m_context);
    if (material)
        meshRenderer->FillWithMaterial(*material);

    if (p_focusOnCreation)
        SelectGameObject(*instance);

    return instance;
}

Engine::GameObject* NLS::Editor::EditorActions::CreatePrimitive(
    const Engine::PrimitiveType p_type,
    const bool p_focusOnCreation,
    Engine::GameObject* p_parent)
{
    auto* instance = CreateEmptyGameObject(false, p_parent, NLS::Engine::GetPrimitiveName(p_type));
    if (!instance)
        return nullptr;

    const auto material = GetOrCreateEditorDefaultMaterial(m_context);
    NLS::Engine::ConfigurePrimitiveGameObject(*instance, p_type, material);

    if (p_focusOnCreation)
        SelectGameObject(*instance);

    return instance;
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectFromAsset(
    const std::string& path,
    bool focusOnCreation,
    Engine::GameObject* p_parent,
    std::optional<Maths::Vector3> placementOverride)
{
    auto* creationScene = ResolveGameObjectCreationScene(m_context, p_parent);
    if (!creationScene)
    {
        NLS_LOG_ERROR("Failed to create GameObject from asset without an active scene: " + path);
        return nullptr;
    }

    if (NLS::Editor::IsBuiltInResourcePath(path))
    {
        NLS_LOG_INFO("Creating built-in model GameObject: " + path);
        if (const auto primitiveType = NLS::Engine::TryGetPrimitiveTypeFromMeshResourcePath(path))
            return CreatePrimitive(*primitiveType, focusOnCreation, p_parent);
        return nullptr;
    }

    if (const auto sprite = NLS::Editor::ResolveSpriteDragPayload(path, m_context.projectAssetsPath))
        return CreateGameObjectFromAsset(*sprite, focusOnCreation, p_parent, placementOverride);

    NLS::Editor::EditorAssetDragDropBridge bridge(m_context.projectAssetsPath);
    const auto sceneToken = CaptureSceneMutationToken();
    PendingAssetDropParentGuard parentGuard;
    parentGuard.parentAddress = static_cast<const Engine::GameObject*>(p_parent);
    if (p_parent)
    {
        parentGuard.parentDestroyed = std::make_shared<bool>(false);
        const auto* watchedParent = parentGuard.parentAddress;
        parentGuard.destroyedListener = TrackGameObjectDestroyedListener(
            [destroyed = parentGuard.parentDestroyed, watchedParent](Engine::GameObject& destroyedObject)
            {
                if (&destroyedObject == watchedParent)
                    *destroyed = true;
            });
    }
    auto result = bridge.DropModelAssetIntoHierarchyAsync(
        path,
        *creationScene,
        {
            {},
            &m_context.prefabInstanceRegistry,
            p_parent,
            &m_context.importProgressTracker,
            [this, path, focusOnCreation, creationScene, sceneToken, parentGuard](NLS::Editor::EditorAssetDragDropBridgeResult importResult)
            {
                DelayAction(
                    [this, path, focusOnCreation, creationScene, sceneToken, parentGuard, importResult = std::move(importResult)]() mutable
                    {
                        CompletePendingAssetDrop(path, focusOnCreation, creationScene, sceneToken, parentGuard, std::move(importResult));
                    },
                    1);
            },
            [this](std::function<void()> task)
            {
                return TrackBackgroundTask(std::move(task));
            }
        });
    if (result.pendingImport)
    {
        NLS_LOG_INFO("Asset is not imported yet; background preimport must finish before creating GameObject: " + path);
        return nullptr;
    }
    ReleaseGameObjectDestroyedListener(parentGuard.destroyedListener);
    parentGuard.destroyedListener = InvalidListenerID;
    if (!result.handled || result.dragDrop.status != NLS::Editor::DragDropOperationStatus::Committed ||
        !result.dragDrop.instance.has_value() || !result.dragDrop.instance->instanceRoot)
    {
        NLS_LOG_ERROR("Failed to create GameObject from asset through asset pipeline: " + path);
        return nullptr;
    }

    auto& instance = *result.dragDrop.instance->instanceRoot;
    NLS_LOG_INFO("Created GameObject from asset: " + path + " root=" + instance.GetName());

    if (placementOverride.has_value())
        instance.GetTransform()->SetWorldPosition(*placementOverride);

    if (result.dragDrop.deferredAssetReferenceResolutionRequested)
    {
        QueuePrefabInstanceAssetResolution(
            result.dragDrop.instance ? &*result.dragDrop.instance : nullptr,
            result.dragDrop.sharedArtifact
                ? result.dragDrop.sharedArtifact.get()
                : (result.dragDrop.artifact ? &*result.dragDrop.artifact : nullptr),
            path,
            {},
            MakeDragDropPrefabInstanceAssetResolutionOptions(result.dragDrop));
    }
    if (focusOnCreation)
        SelectGameObject(instance);
    RefreshHierarchyAfterPrefabInstanceRegistration(m_panelsManager);
    MarkGameObjectCreationSceneDirty(m_context, *creationScene);
    return &instance;
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectFromAsset(
    const NLS::Editor::EditorAssetDragPayload& payload,
    bool focusOnCreation,
    Engine::GameObject* p_parent,
    std::optional<Maths::Vector3> placementOverride)
{
    auto* creationScene = ResolveGameObjectCreationScene(m_context, p_parent);
    const auto path = NLS::Editor::GetEditorAssetDragPayloadPath(payload);
    if (!creationScene)
    {
        NLS_LOG_ERROR("Failed to create GameObject from asset without an active scene: " + path);
        return nullptr;
    }

    if (const auto sprite = NLS::Editor::ResolveSpriteDragPayload(payload))
    {
        const auto assetId = NLS::Editor::GetEditorAssetDragPayloadAssetId(*sprite);
        const auto key = NLS::Editor::GetEditorAssetDragPayloadSubAssetKey(*sprite);
        if (!assetId.IsValid() || !key.starts_with("sprite:")) return nullptr;
        const auto identifier = Engine::ObjectIdentifier::Asset(
            Engine::AssetId(assetId.GetGuid()),
            Engine::MakeLocalIdentifierInFile(assetId.GetGuid(), key), path);
        std::string error;
        auto asset = Engine::LoadSpriteAsset(identifier, error);
        if (!asset)
        {
            NLS_LOG_ERROR("Failed to create Sprite GameObject: " + error);
            return nullptr;
        }
        auto* created = CreateEmptyGameObject(false, p_parent, asset->Capture()->name);
        if (!created) return nullptr;
        auto* renderer = created->AddComponent<Engine::SpriteRendererComponent>();
        if (!renderer)
        {
            created->MarkAsDestroy();
            creationScene->DestroyGameObject(*created);
            return nullptr;
        }
        Engine::ObjectRef<Engine::SpriteAsset> reference;
        reference.SetInstanceID(Engine::PersistentManager::Instance().ObjectIdentifierToInstanceID(identifier));
        renderer->SetSpriteReference(reference);
        (void)renderer->CaptureSprite();
        if (placementOverride) created->GetTransform()->SetWorldPosition(*placementOverride);
        if (focusOnCreation) SelectGameObject(*created);
        MarkGameObjectCreationSceneDirty(m_context, *creationScene);
        return created;
    }

    NLS::Editor::EditorAssetDragDropBridge bridge(m_context.projectAssetsPath);
    auto result = bridge.DropImportedAssetHandleIntoHierarchy(
        payload,
        *creationScene,
        {},
        &m_context.prefabInstanceRegistry,
        p_parent,
        &m_context.importProgressTracker);

    if (result.pendingImport)
    {
        if (payload.imported != 0u)
        {
            NLS_LOG_ERROR(
                "Imported asset drag handle could not resolve a committed prefab artifact without reimport: " +
                path +
                " payloadSubAssetKey=" +
                NLS::Editor::GetEditorAssetDragPayloadSubAssetKey(payload) +
                " generatedModelPrefab=" +
                std::to_string(payload.generatedModelPrefab) +
                " imported=" +
                std::to_string(payload.imported) +
                " dragDropStatus=" +
                DragDropOperationStatusLabel(result.dragDrop.status));
            for (const auto& diagnostic : result.dragDrop.diagnostics)
            {
                NLS_LOG_ERROR(
                    "Imported asset drag diagnostic code=" +
                    diagnostic.code +
                    " message=" +
                    diagnostic.message);
            }
            return nullptr;
        }

        const auto resourcePath = BuildPrefabResourcePathFromPayload(payload);
        NLS_LOG_INFO("Asset drag handle is not imported yet; scheduling background preimport before scene insertion: " + path);
        return CreateGameObjectFromAsset(resourcePath, focusOnCreation, p_parent, placementOverride);
    }

    if (!result.handled || result.dragDrop.status != NLS::Editor::DragDropOperationStatus::Committed ||
        !result.dragDrop.instance.has_value() || !result.dragDrop.instance->instanceRoot)
    {
        NLS_LOG_ERROR("Failed to create GameObject from asset drag handle: " + path);
        return nullptr;
    }

    auto& instance = *result.dragDrop.instance->instanceRoot;
    NLS_LOG_INFO("Created GameObject from asset drag handle: " + path + " root=" + instance.GetName());

    if (placementOverride.has_value())
        instance.GetTransform()->SetWorldPosition(*placementOverride);

    if (result.dragDrop.deferredAssetReferenceResolutionRequested)
    {
        QueuePrefabInstanceAssetResolution(
            result.dragDrop.instance ? &*result.dragDrop.instance : nullptr,
            result.dragDrop.sharedArtifact
                ? result.dragDrop.sharedArtifact.get()
                : (result.dragDrop.artifact ? &*result.dragDrop.artifact : nullptr),
            path,
            {},
            MakeDragDropPrefabInstanceAssetResolutionOptions(result.dragDrop));
    }
    if (focusOnCreation)
        SelectGameObject(instance);
    RefreshHierarchyAfterPrefabInstanceRegistration(m_panelsManager);
    MarkGameObjectCreationSceneDirty(m_context, *creationScene);
    return &instance;
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectFromAssetNonBlocking(
    const NLS::Editor::EditorAssetDragPayload& payload,
    bool focusOnCreation,
    Engine::GameObject* p_parent,
    std::optional<Maths::Vector3> placementOverride)
{
    if (const auto sprite = NLS::Editor::ResolveSpriteDragPayload(payload))
        return CreateGameObjectFromAsset(*sprite, focusOnCreation, p_parent, placementOverride);
    const auto resourcePath = BuildPrefabResourcePathFromPayload(payload);
    if (resourcePath.empty())
    {
        NLS_LOG_ERROR("Failed to create GameObject from empty asset drag handle path");
        return nullptr;
    }
    return CreateGameObjectFromAsset(resourcePath, focusOnCreation, p_parent, placementOverride);
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectFromAssetBlocking(
    const std::string& path,
    bool focusOnCreation,
    Engine::GameObject* p_parent,
    std::optional<Maths::Vector3> placementOverride)
{
    auto* creationScene = ResolveGameObjectCreationScene(m_context, p_parent);
    if (!creationScene)
    {
        NLS_LOG_ERROR("Failed to synchronously create GameObject from asset without an active scene: " + path);
        return nullptr;
    }

    if (NLS::Editor::IsBuiltInResourcePath(path))
        return CreateGameObjectFromAsset(path, focusOnCreation, p_parent, placementOverride);

    if (const auto sprite = NLS::Editor::ResolveSpriteDragPayload(path, m_context.projectAssetsPath))
        return CreateGameObjectFromAsset(*sprite, focusOnCreation, p_parent, placementOverride);

    NLS::Editor::EditorAssetDragDropBridge bridge(m_context.projectAssetsPath);
    auto result = bridge.DropModelAssetIntoHierarchy(
        path,
        *creationScene,
        {},
        &m_context.prefabInstanceRegistry,
        p_parent,
        &m_context.importProgressTracker);
    if (!result.handled || result.dragDrop.status != NLS::Editor::DragDropOperationStatus::Committed ||
        !result.dragDrop.instance.has_value() || !result.dragDrop.instance->instanceRoot)
    {
        auto message = "Failed to synchronously create GameObject from asset: " + path;
        if (const auto diagnostics = FormatDragDropDiagnosticsForLog(result); !diagnostics.empty())
            message += " diagnostics=[" + diagnostics + "]";
        NLS_LOG_ERROR(message);
        return nullptr;
    }

    auto& instance = *result.dragDrop.instance->instanceRoot;
    if (placementOverride.has_value())
        instance.GetTransform()->SetWorldPosition(*placementOverride);

    if (result.dragDrop.deferredAssetReferenceResolutionRequested)
    {
        QueuePrefabInstanceAssetResolution(
            result.dragDrop.instance ? &*result.dragDrop.instance : nullptr,
            result.dragDrop.sharedArtifact
                ? result.dragDrop.sharedArtifact.get()
                : (result.dragDrop.artifact ? &*result.dragDrop.artifact : nullptr),
            path,
            {},
            MakeDragDropPrefabInstanceAssetResolutionOptions(result.dragDrop));
    }
    if (focusOnCreation)
        SelectGameObject(instance);
    RefreshHierarchyAfterPrefabInstanceRegistration(m_panelsManager);
    MarkGameObjectCreationSceneDirty(m_context, *creationScene);
    return &instance;
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectFromAssetBlocking(
    const NLS::Editor::EditorAssetDragPayload& payload,
    bool focusOnCreation,
    Engine::GameObject* p_parent,
    std::optional<Maths::Vector3> placementOverride)
{
    if (const auto sprite = NLS::Editor::ResolveSpriteDragPayload(payload))
        return CreateGameObjectFromAsset(*sprite, focusOnCreation, p_parent, placementOverride);
    auto* creationScene = ResolveGameObjectCreationScene(m_context, p_parent);
    const auto path = NLS::Editor::GetEditorAssetDragPayloadPath(payload);
    if (!creationScene)
    {
        NLS_LOG_ERROR("Failed to synchronously create GameObject from asset without an active scene: " + path);
        return nullptr;
    }

    NLS::Editor::EditorAssetDragDropBridge bridge(m_context.projectAssetsPath);
    auto result = bridge.DropImportedAssetHandleIntoHierarchyBlocking(
        payload,
        *creationScene,
        {},
        &m_context.prefabInstanceRegistry,
        p_parent,
        &m_context.importProgressTracker);
    if (!result.handled || result.dragDrop.status != NLS::Editor::DragDropOperationStatus::Committed ||
        !result.dragDrop.instance.has_value() || !result.dragDrop.instance->instanceRoot)
    {
        auto message = "Failed to synchronously create GameObject from asset drag handle: " + path;
        if (const auto diagnostics = FormatDragDropDiagnosticsForLog(result); !diagnostics.empty())
            message += " diagnostics=[" + diagnostics + "]";
        NLS_LOG_ERROR(message);
        return nullptr;
    }

    auto& instance = *result.dragDrop.instance->instanceRoot;
    NLS_LOG_INFO("Synchronously created GameObject from asset drag handle: " + path + " root=" + instance.GetName());

    if (placementOverride.has_value())
        instance.GetTransform()->SetWorldPosition(*placementOverride);

    if (result.dragDrop.deferredAssetReferenceResolutionRequested)
    {
        QueuePrefabInstanceAssetResolution(
            result.dragDrop.instance ? &*result.dragDrop.instance : nullptr,
            result.dragDrop.sharedArtifact
                ? result.dragDrop.sharedArtifact.get()
                : (result.dragDrop.artifact ? &*result.dragDrop.artifact : nullptr),
            path,
            {},
            MakeDragDropPrefabInstanceAssetResolutionOptions(result.dragDrop));
    }
    if (focusOnCreation)
        SelectGameObject(instance);
    RefreshHierarchyAfterPrefabInstanceRegistration(m_panelsManager);
    MarkGameObjectCreationSceneDirty(m_context, *creationScene);
    return &instance;
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectFromImportedPrefabArtifact(
    const NLS::Editor::EditorAssetDragPayload& payload,
    NLS::Engine::PrefabArtifact& prefab,
    bool focusOnCreation,
    Engine::GameObject* p_parent,
    std::optional<Maths::Vector3> placementOverride,
    PrefabInstancePreviewResourceHandoff previewResourceHandoff)
{
    return CreateGameObjectFromImportedPrefabArtifact(
        payload,
        static_cast<const NLS::Engine::PrefabArtifact&>(prefab),
        focusOnCreation,
        p_parent,
        placementOverride,
        std::move(previewResourceHandoff));
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectFromImportedPrefabArtifact(
    const NLS::Editor::EditorAssetDragPayload& payload,
    const NLS::Engine::PrefabArtifact& prefab,
    bool focusOnCreation,
    Engine::GameObject* p_parent,
    std::optional<Maths::Vector3> placementOverride,
    PrefabInstancePreviewResourceHandoff previewResourceHandoff)
{
    PreviewResourceHandoffCancelGuard previewHandoffGuard(previewResourceHandoff);
    auto* creationScene = ResolveGameObjectCreationScene(m_context, p_parent);
    const auto path = NLS::Editor::GetEditorAssetDragPayloadPath(payload);
    if (!creationScene)
    {
        NLS_LOG_ERROR("Failed to create GameObject from cached imported prefab without an active scene: " + path);
        return nullptr;
    }

    NLS::Editor::EditorAssetDragDropBridge bridge(m_context.projectAssetsPath);
    auto result = bridge.DropImportedPrefabArtifactIntoHierarchy(
        payload,
        prefab,
        *creationScene,
        {},
        &m_context.prefabInstanceRegistry,
        p_parent,
        &m_context.importProgressTracker);

    if (!result.handled || result.dragDrop.status != NLS::Editor::DragDropOperationStatus::Committed ||
        !result.dragDrop.instance.has_value() || !result.dragDrop.instance->instanceRoot)
    {
        auto message = "Cached imported prefab drop failed; falling back to asset handle drop: " + path;
        if (const auto diagnostics = FormatDragDropDiagnosticsForLog(result); !diagnostics.empty())
            message += " diagnostics=[" + diagnostics + "]";
        NLS_LOG_WARNING(message);
        return CreateGameObjectFromAssetBlocking(payload, focusOnCreation, p_parent, placementOverride);
    }

    auto& instance = *result.dragDrop.instance->instanceRoot;
    NLS_LOG_INFO("Created GameObject from cached imported prefab: " + path + " root=" + instance.GetName());

    if (placementOverride.has_value())
        instance.GetTransform()->SetWorldPosition(*placementOverride);

    if (result.dragDrop.deferredAssetReferenceResolutionRequested)
    {
        PrefabInstanceAssetResolutionOptions resolutionOptions;
        resolutionOptions.hideRootUntilRendererResourcesReady = true;
        resolutionOptions.rendererDependencyTemplates = result.dragDrop.rendererDependencyTemplates;
        QueuePrefabInstanceAssetResolution(
            result.dragDrop.instance ? &*result.dragDrop.instance : nullptr,
            result.dragDrop.sharedArtifact
                ? result.dragDrop.sharedArtifact.get()
                : &prefab,
            path,
            std::move(previewResourceHandoff),
            resolutionOptions);
        previewHandoffGuard.Disarm();
    }
    if (focusOnCreation)
        SelectGameObject(instance);
    MarkGameObjectCreationSceneDirty(m_context, *creationScene);
    return &instance;
}

Engine::GameObject* NLS::Editor::EditorActions::CreateGameObjectFromImportedPrefabArtifact(
    const NLS::Editor::EditorAssetDragPayload& payload,
    std::shared_ptr<const NLS::Engine::PrefabArtifact> sharedPrefab,
    bool focusOnCreation,
    Engine::GameObject* p_parent,
    std::optional<Maths::Vector3> placementOverride,
    PrefabInstancePreviewResourceHandoff previewResourceHandoff)
{
    if (!sharedPrefab)
    {
        NLS_LOG_ERROR(
            "Failed to create GameObject from shared imported prefab because the shared artifact is missing: " +
            NLS::Editor::GetEditorAssetDragPayloadPath(payload));
        CancelPreviewResourceHandoff(previewResourceHandoff);
        return nullptr;
    }

    PreviewResourceHandoffCancelGuard previewHandoffGuard(previewResourceHandoff);
    auto* creationScene = ResolveGameObjectCreationScene(m_context, p_parent);
    const auto path = NLS::Editor::GetEditorAssetDragPayloadPath(payload);
    if (!creationScene)
    {
        NLS_LOG_ERROR("Failed to create GameObject from shared imported prefab without an active scene: " + path);
        return nullptr;
    }

    NLS::Editor::EditorAssetDragDropBridge bridge(m_context.projectAssetsPath);
    auto result = bridge.DropImportedPrefabArtifactIntoHierarchy(
        payload,
        *sharedPrefab,
        *creationScene,
        {},
        &m_context.prefabInstanceRegistry,
        p_parent,
        &m_context.importProgressTracker);

    if (!result.handled || result.dragDrop.status != NLS::Editor::DragDropOperationStatus::Committed ||
        !result.dragDrop.instance.has_value() || !result.dragDrop.instance->instanceRoot)
    {
        auto message = "Shared imported prefab drop failed; falling back to asset handle drop: " + path;
        if (const auto diagnostics = FormatDragDropDiagnosticsForLog(result); !diagnostics.empty())
            message += " diagnostics=[" + diagnostics + "]";
        NLS_LOG_WARNING(message);
        return CreateGameObjectFromAssetBlocking(payload, focusOnCreation, p_parent, placementOverride);
    }

    auto& instance = *result.dragDrop.instance->instanceRoot;
    NLS_LOG_INFO("Created GameObject from shared imported prefab: " + path + " root=" + instance.GetName());

    if (placementOverride.has_value())
        instance.GetTransform()->SetWorldPosition(*placementOverride);

    if (result.dragDrop.deferredAssetReferenceResolutionRequested)
    {
        PrefabInstanceAssetResolutionOptions resolutionOptions;
        resolutionOptions.hideRootUntilRendererResourcesReady = true;
        resolutionOptions.rendererDependencyTemplates = result.dragDrop.rendererDependencyTemplates;
        QueuePrefabInstanceAssetResolution(
            result.dragDrop.instance ? &*result.dragDrop.instance : nullptr,
            sharedPrefab.get(),
            path,
            std::move(previewResourceHandoff),
            resolutionOptions);
        previewHandoffGuard.Disarm();
    }
    if (focusOnCreation)
        SelectGameObject(instance);
    RefreshHierarchyAfterPrefabInstanceRegistration(m_panelsManager);
    MarkGameObjectCreationSceneDirty(m_context, *creationScene);
    return &instance;
}

void NLS::Editor::EditorActions::CompletePendingAssetDrop(
    std::string path,
    bool focusOnCreation,
    Engine::Scene* scene,
    SceneMutationToken sceneToken,
    PendingAssetDropParentGuard parentGuard,
    NLS::Editor::EditorAssetDragDropBridgeResult importResult)
{
    auto cleanupParentGuard = [this, &parentGuard]
    {
        ReleaseGameObjectDestroyedListener(parentGuard.destroyedListener);
        parentGuard.destroyedListener = InvalidListenerID;
    };

    if (!IsGameObjectCreationSceneLive(m_context, scene, sceneToken, *this))
    {
        cleanupParentGuard();
        return;
    }

    if (!importResult.importSucceeded)
    {
        cleanupParentGuard();
        NLS_LOG_ERROR("Failed to import asset before creating GameObject: " + path);
        return;
    }

    if (parentGuard.parentDestroyed && *parentGuard.parentDestroyed)
    {
        cleanupParentGuard();
        NLS_LOG_WARNING("Cancelled imported asset drop because the target parent was destroyed: " + path);
        return;
    }

    auto* liveParent = FindLiveGameObjectByAddress(*scene, parentGuard.parentAddress);
    if (parentGuard.parentAddress != nullptr && liveParent == nullptr)
    {
        cleanupParentGuard();
        NLS_LOG_WARNING("Cancelled imported asset drop because the target parent was destroyed: " + path);
        return;
    }

    NLS::Editor::EditorAssetDragDropBridge bridge(m_context.projectAssetsPath);
    auto result = bridge.DropModelAssetIntoHierarchy(
        path,
        *scene,
        {},
        &m_context.prefabInstanceRegistry,
        liveParent,
        &m_context.importProgressTracker);
    if (!result.handled || result.dragDrop.status != NLS::Editor::DragDropOperationStatus::Committed ||
        !result.dragDrop.instance.has_value() || !result.dragDrop.instance->instanceRoot)
    {
        cleanupParentGuard();
        NLS_LOG_ERROR("Failed to create GameObject from imported asset: " + path);
        return;
    }

    auto& instance = *result.dragDrop.instance->instanceRoot;
    NLS_LOG_INFO("Created GameObject from imported asset: " + path + " root=" + instance.GetName());
    if (result.dragDrop.deferredAssetReferenceResolutionRequested)
    {
        QueuePrefabInstanceAssetResolution(
            result.dragDrop.instance ? &*result.dragDrop.instance : nullptr,
            result.dragDrop.sharedArtifact
                ? result.dragDrop.sharedArtifact.get()
                : (result.dragDrop.artifact ? &*result.dragDrop.artifact : nullptr),
            path,
            {},
            MakeDragDropPrefabInstanceAssetResolutionOptions(result.dragDrop));
    }
    if (focusOnCreation)
        SelectGameObject(instance);
    RefreshHierarchyAfterPrefabInstanceRegistration(m_panelsManager);
    MarkGameObjectCreationSceneDirty(m_context, *scene);
    cleanupParentGuard();
}

void NLS::Editor::EditorActions::QueuePrefabInstanceAssetResolution(
    NLS::Editor::PrefabInstanceRecord* instance,
    const NLS::Engine::PrefabArtifact* sourcePrefab,
    std::string label,
    PrefabInstancePreviewResourceHandoff previewResourceHandoff,
    PrefabInstanceAssetResolutionOptions options)
{
    PreviewResourceHandoffCancelGuard previewHandoffGuard(previewResourceHandoff);
    if (!instance)
    {
        NLS_LOG_WARNING("Skipped renderer resource resolution: missing prefab instance for " + label);
        return;
    }

    if (!instance->instanceRoot)
    {
        NLS_LOG_WARNING("Skipped renderer resource resolution: missing instance root for " + label);
        return;
    }

    auto* registeredInstance = m_context.prefabInstanceRegistry.FindInstance(*instance->instanceRoot);
    if (!registeredInstance || registeredInstance->instanceRoot != instance->instanceRoot)
    {
        NLS_LOG_WARNING("Skipped renderer resource resolution: prefab instance is not registered for " + label);
        return;
    }
    instance = registeredInstance;

    auto* liveScene = ResolveSceneForLiveObject(m_context, *instance->instanceRoot);
    if (!liveScene)
    {
        NLS_LOG_WARNING("Skipped renderer resource resolution: prefab instance is not in a live scene for " + label);
        return;
    }

    const bool generatedModelInstance = instance->generatedReadOnly ||
        (sourcePrefab && sourcePrefab->generatedModelPrefab);
    if (!generatedModelInstance)
    {
        NLS_LOG_INFO("Skipped renderer resource resolution for non-generated prefab instance: " + label);
        return;
    }

    const bool rootRenderingSuppressedUntilReady = options.hideRootUntilRendererResourcesReady;
    if (rootRenderingSuppressedUntilReady)
        SuppressRendererResourceResolutionRootRendering(*instance->instanceRoot);
    auto restoreSuppressedRootOnFailureIfNeeded = [&]
    {
        if (rootRenderingSuppressedUntilReady && !options.keepRootRenderingSuppressedOnFailure)
            RestoreRendererResourceResolutionRootRendering(*instance->instanceRoot);
    };
    auto restoreSuppressedRootOnSuccessIfNeeded = [&]
    {
        if (rootRenderingSuppressedUntilReady)
            RestoreRendererResourceResolutionRootRendering(*instance->instanceRoot);
    };

    auto loadedSourcePrefab = sourcePrefab
        ? std::optional<NLS::Engine::PrefabArtifact> {}
        : TryLoadPrefabArtifactForRendererResourceResolution(m_context, *instance);
    const auto* prefab = sourcePrefab != nullptr
        ? sourcePrefab
        : (loadedSourcePrefab.has_value() ? &*loadedSourcePrefab : nullptr);
    if (prefab == nullptr)
    {
        NLS_LOG_WARNING(
            "Skipped renderer resource resolution: could not load prefab artifact with resolved assets for " +
            label +
            " prefabAssetId=" +
            instance->prefabAssetId.ToString() +
            " prefabSubAssetKey=" +
            instance->prefabSubAssetKey);
        restoreSuppressedRootOnFailureIfNeeded();
        return;
    }

    const auto sceneOwnerToken = NLS::Editor::BuildPrefabInstanceResourceOwnerToken(*instance);
    const auto queueOwnersBegin = std::chrono::steady_clock::now();
    AcquirePrefabInstanceResourceOwners(sceneOwnerToken, *prefab);
    PromotePrefabInstancePreviewResourceHandoffForCommit(previewResourceHandoff);
    ReleasePrefabInstanceResourceOwnersFromLocatedRegistry(previewResourceHandoff.prewarm.ownerToken);

    const auto resolvedStats = CountResolvedRendererResources(*instance->instanceRoot);
    if (options.shareSceneLoadFrameBudget &&
        (resolvedStats.boundMeshes != resolvedStats.meshRenderers ||
            resolvedStats.boundMaterialSlotRenderers != resolvedStats.materialSlotRenderers))
    {
        NLS_LOG_INFO("[Startup] Cached live renderer bindings incomplete mesh=" +
            std::to_string(resolvedStats.boundMeshes) + "/" +
            std::to_string(resolvedStats.meshRenderers) + " materials=" +
            std::to_string(resolvedStats.boundMaterialSlotRenderers) + "/" +
            std::to_string(resolvedStats.materialSlotRenderers));
    }
    if (resolvedStats.meshRenderers > 0u &&
        resolvedStats.boundMeshes == resolvedStats.meshRenderers &&
        resolvedStats.boundMaterialSlotRenderers == resolvedStats.materialSlotRenderers)
    {
        RefreshPrefabInstanceRendererOwnersFromLiveRoot(sceneOwnerToken, *instance->instanceRoot);
        NLS_LOG_INFO(
            "Renderer resources already resolved for prefab instance from cached artifact paths: " +
            label +
            " mesh=" +
            std::to_string(resolvedStats.boundMeshes) +
            "/" +
            std::to_string(resolvedStats.meshRenderers) +
            " materials=" +
            std::to_string(resolvedStats.boundMaterialSlotRenderers) +
            "/" +
            std::to_string(resolvedStats.materialSlotRenderers));
        restoreSuppressedRootOnSuccessIfNeeded();
        if (liveScene)
            liveScene->MarkRenderContentChanged();
        MarkRendererResourceResolutionSucceeded(*this, *instance->instanceRoot, instance->prefabAssetId);
        return;
    }

    std::vector<RendererResourceResolutionTask> meshTasks;
    std::vector<RendererResourceResolutionTask> materialTasks;
    auto stats = std::make_shared<RendererResourceResolutionStats>();
    size_t visitedGameObjects = 0u;
    size_t visitedMeshReferences = 0u;
    size_t visitedMaterialReferences = 0u;
    bool usedPreparedRendererDependencyTemplates = false;
    std::optional<NLS::Editor::UnifiedPrefabLoadKey> rendererDependencyTemplateKey;
    const auto queueOwnersEnd = std::chrono::steady_clock::now();
    const auto taskBuildStart = std::chrono::steady_clock::now();
    if (options.rendererDependencyTemplates && !options.rendererDependencyTemplates->empty())
    {
        usedPreparedRendererDependencyTemplates = BuildPrefabAssetResolutionTasksFromTemplates(
            *options.rendererDependencyTemplates,
            *instance,
            meshTasks,
            materialTasks,
            stats,
            visitedGameObjects,
            visitedMeshReferences,
            visitedMaterialReferences);
    }
    if (!usedPreparedRendererDependencyTemplates && sourcePrefab)
        rendererDependencyTemplateKey = NLS::Editor::TryGetImportedPrefabLoadKeyForArtifact(*sourcePrefab);

    if (rendererDependencyTemplateKey.has_value())
    {
        if (auto dependencyTemplates =
                NLS::Editor::TryGetImportedPrefabRendererDependencyTemplates(*rendererDependencyTemplateKey);
            dependencyTemplates && !dependencyTemplates->empty())
        {
            usedPreparedRendererDependencyTemplates = BuildPrefabAssetResolutionTasksFromTemplates(
                *dependencyTemplates,
                *instance,
                meshTasks,
                materialTasks,
                stats,
                visitedGameObjects,
                visitedMeshReferences,
                visitedMaterialReferences);
        }
    }
    if (!usedPreparedRendererDependencyTemplates)
    {
        CollectPrefabAssetResolutionTasks(
            *prefab,
            *instance,
            options.rendererDependencyTemplates,
            meshTasks,
            materialTasks,
            stats,
            visitedGameObjects,
            visitedMeshReferences,
            visitedMaterialReferences);
    }
    const auto taskBuildElapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - taskBuildStart);
    const auto queueLiveIndexBegin = std::chrono::steady_clock::now();
    NLS::Core::RecordArtifactLoadTelemetry({
        NLS::Core::ArtifactLoadTelemetryStage::PrefabRendererTaskBuild,
        taskBuildElapsed,
        meshTasks.size() + (materialTasks.size() << 16u),
        label});
    NLS::Core::CheckArtifactLoadBudget(
        NLS::Core::ArtifactLoadBudgetKind::PrefabRendererTaskBuild,
        std::chrono::duration_cast<std::chrono::milliseconds>(taskBuildElapsed),
        label);

    auto liveObjects = BuildRendererResourceLiveObjectIndex(*instance);
    ApplyRendererResourceMaterialPathHints(liveObjects.objectsBySourceId, materialTasks);
    const auto queueLiveIndexEnd = std::chrono::steady_clock::now();
    std::unordered_map<std::string, std::shared_ptr<MeshArtifactLoadState>> adoptedPreviewMeshLoads;
    AdoptPreviewResourceHandoff(
        liveObjects.objectsBySourceId,
        meshTasks,
        materialTasks,
        previewResourceHandoff,
        adoptedPreviewMeshLoads);

    if (options.shareSceneLoadFrameBudget &&
        m_context.GetStartupResourcePrewarmMode() == StartupResourcePrewarmMode::Pipelined)
    {
        std::unordered_set<std::string> resolvedMaterialPaths;
        std::string firstResolvedMaterialPath;
        for (const auto& resolved : prefab->resolvedAssets)
        {
            if (resolved.expectedType != "Material" || resolved.artifactPath.empty())
                continue;
            if (firstResolvedMaterialPath.empty())
                firstResolvedMaterialPath = resolved.artifactPath;
            resolvedMaterialPaths.insert(NormalizePreviewResourcePathKey(resolved.artifactPath));
        }
        std::unordered_set<std::string> seenMaterialPaths;
        std::unordered_map<std::string, std::vector<NLS::Render::Shader*>> shaderPassesBySource;
        size_t loadedMaterials = 0u;
        size_t missingMaterials = 0u;
        size_t invalidCachedMaterials = 0u;
        size_t restoredMaterialShaders = 0u;
        size_t matchedResolvedMaterialPaths = 0u;
        std::string firstInvalidMaterialPath;
        bool firstInvalidForwardResolved = false;
        std::string firstInvalidForwardPath;
        for (const auto& task : materialTasks)
        {
            for (const auto& path : task.materialPaths)
            {
                if (path.empty() || !seenMaterialPaths.insert(NormalizePreviewResourcePathKey(path)).second)
                    continue;
                if (resolvedMaterialPaths.contains(NormalizePreviewResourcePathKey(path)))
                    ++matchedResolvedMaterialPaths;

                auto* material = FindCachedMaterialByEquivalentPath(m_context.materialManager, path);
                if (material && !material->IsValid() &&
                    !material->GetShaderLabSourcePath().empty() &&
                    NLS::Core::ServiceLocator::Contains<NLS::Core::ShaderManager>())
                {
                    const auto& shaderSource = material->GetShaderLabSourcePath();
                    auto [found, inserted] = shaderPassesBySource.try_emplace(shaderSource);
                    if (inserted)
                    {
                        NLS::Render::MaterialLoader::LoadOptions options;
                        options.loadMissingTextures = false;
                        for (const auto& passPath :
                            NLS::Render::MaterialLoader::ResolveShaderLabPassArtifactPaths(
                                path, shaderSource, options))
                        {
                            if (auto* shader = NLS_SERVICE(NLS::Core::ShaderManager).GetResource(
                                    passPath, true))
                            {
                                found->second.push_back(shader);
                            }
                        }
                    }
                    for (auto* shader : found->second)
                        material->RegisterShaderLabPassShader(shader);
                    if (material->IsValid())
                        ++restoredMaterialShaders;
                }
                if (material && !material->IsValid())
                {
                    ++invalidCachedMaterials;
                    if (firstInvalidMaterialPath.empty())
                    {
                        firstInvalidMaterialPath = path;
                        if (auto* forward = material->ResolveShaderForLightMode("Forward");
                            forward != nullptr)
                        {
                            firstInvalidForwardResolved = true;
                            firstInvalidForwardPath = forward->path;
                        }
                    }
                }
                if (!material)
                {
                    // Do not call LoadArtifactWithoutTextures here: it registers a shaderless
                    // material that the queue cannot repair. Material loading stays with the
                    // asynchronous queue.
                    ++missingMaterials;
                    continue;
                }
                if (!material->IsValid())
                    continue;
            }
        }
        NLS_LOG_INFO("[Startup] Task material prewarm paths=" +
            std::to_string(seenMaterialPaths.size()) + " loaded=" +
            std::to_string(loadedMaterials) + " missing=" +
            std::to_string(missingMaterials) + " restoredShaders=" +
            std::to_string(restoredMaterialShaders) + " invalidCached=" +
            std::to_string(invalidCachedMaterials) + " resolvedPaths=" +
            std::to_string(resolvedMaterialPaths.size()) + " matchedResolved=" +
            std::to_string(matchedResolvedMaterialPaths) + " firstResolvedPath=" +
            firstResolvedMaterialPath + " firstInvalidPath=" +
            firstInvalidMaterialPath + " shaderSources=" +
            std::to_string(shaderPassesBySource.size()) + " firstInvalidForwardResolved=" +
            std::to_string(firstInvalidForwardResolved ? 1u : 0u) + " firstInvalidForwardPath=" +
            firstInvalidForwardPath + " texturePaths=0");
    }

    std::string cachedBindFailureReason;
    const auto cachedBindResult = TryBindAvailablePrefabInstanceCachedRendererResources(
        meshTasks,
        materialTasks,
        liveObjects,
        sceneOwnerToken);
    const auto queueCachedBindEnd = std::chrono::steady_clock::now();
    if (options.shareSceneLoadFrameBudget)
    {
        const auto toMs = [](std::chrono::steady_clock::duration value)
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(value).count();
        };
        NLS_LOG_INFO(
            "[Startup] Prefab queue stages ownersMs=" +
            std::to_string(toMs(queueOwnersEnd - queueOwnersBegin)) +
            " taskBuildMs=" + std::to_string(toMs(taskBuildElapsed)) +
            " liveIndexMs=" + std::to_string(toMs(queueLiveIndexEnd - queueLiveIndexBegin)) +
            " postProcessBindMs=" + std::to_string(toMs(queueCachedBindEnd - queueLiveIndexEnd)));
    }
    if (options.shareSceneLoadFrameBudget &&
        (cachedBindResult.BoundAnything() || !cachedBindResult.FullyBound()))
    {
        NLS_LOG_INFO("[Startup] Cached renderer batch binding boundMesh=" +
            std::to_string(cachedBindResult.boundMeshTasks) + " boundMaterial=" +
            std::to_string(cachedBindResult.boundMaterialTasks) + " unboundMesh=" +
            std::to_string(cachedBindResult.unboundMeshTasks) + " unboundMaterial=" +
            std::to_string(cachedBindResult.unboundMaterialTasks) + " reason=" +
            cachedBindResult.firstFailureReason);
    }
    if (cachedBindResult.FullyBound())
    {
        NLS_LOG_INFO(
            "Fast-bound cached renderer resources for prefab instance: " +
            label +
            " meshTasks=" +
            std::to_string(cachedBindResult.boundMeshTasks) +
            " materialTasks=" +
            std::to_string(cachedBindResult.boundMaterialTasks));
        restoreSuppressedRootOnSuccessIfNeeded();
        if (liveScene)
            liveScene->MarkRenderContentChanged();
        MarkRendererResourceResolutionSucceeded(*this, *instance->instanceRoot, instance->prefabAssetId);
        CancelPreviewResourceHandoff(previewResourceHandoff);
        previewHandoffGuard.Disarm();
        return;
    }

    if (meshTasks.empty() && materialTasks.empty())
    {
        NLS_LOG_WARNING(
            "Skipped renderer resource resolution: no tasks for " +
            label +
            " mappedGameObjects=" +
            std::to_string(visitedGameObjects) +
            " meshRefs=" +
            std::to_string(visitedMeshReferences) +
            " materialRefs=" +
            std::to_string(visitedMaterialReferences) +
            " resolvedAssets=" +
            std::to_string(prefab->resolvedAssets.size()));
        ReleasePrefabInstanceResourceOwnersFromLocatedRegistry(sceneOwnerToken);
        ScheduleImportedResourceTrim();
        restoreSuppressedRootOnFailureIfNeeded();
        return;
    }

    std::deque<RendererResourceResolutionTask> tasks =
        BuildRendererResourceResolutionTaskQueue(meshTasks, materialTasks);

    NLS_LOG_INFO(
        "Queued renderer resource resolution for prefab instance: " +
        label +
        " tasks=" +
        std::to_string(tasks.size()) +
        " shareSceneLoad=" +
        (options.shareSceneLoadFrameBudget ? "true" : "false") +
        " progressiveReveal=" +
        (options.allowProgressiveRevealBeforeAllResourcesReady ? "true" : "false"));

    auto& tracker = m_context.importProgressTracker;
    const auto job = tracker.BeginJob(
        instance->prefabAssetId,
        label.empty() ? std::string("Resolve model instance") : std::move(label),
        options.progressTargetPlatform.empty()
            ? std::string(kRendererResourceResolutionTargetPlatform)
            : options.progressTargetPlatform,
        tasks.size());
    tracker.ReportProgress(job, ImportPhase::Postprocess, 0.0, "Preparing renderer resources");

    auto state = std::make_shared<RendererResourceResolutionState>();
    state->job = job;
    state->ownerToken = sceneOwnerToken;
    state->scene = ResolveSceneForLiveObject(m_context, *instance->instanceRoot);
    state->sceneToken = CaptureSceneMutationToken();
    state->instanceRoot = instance->instanceRoot;
    state->prefabAssetId = instance->prefabAssetId;
    state->prefabSubAssetKey = instance->prefabSubAssetKey;
    state->remainingTasks = std::move(tasks);
    state->meshLoadsByPath = std::move(adoptedPreviewMeshLoads);
    state->materialLoadsByPath = std::move(previewResourceHandoff.prewarm.materialLoadsByPath);
    state->textureLoadsByPath = std::move(previewResourceHandoff.prewarm.textureLoadsByPath);
    InitializeRendererResourceMaterialPrewarmPaths(*state, state->remainingTasks);
    state->liveObjects = std::move(liveObjects);
    state->stats = std::move(stats);
    state->totalTasks = state->remainingTasks.size();
    state->rootRenderingSuppressedUntilRendererResourcesReady = rootRenderingSuppressedUntilReady;
    state->keepRootRenderingSuppressedOnFailure = options.keepRootRenderingSuppressedOnFailure;
    state->allowProgressiveRevealBeforeAllResourcesReady =
        options.allowProgressiveRevealBeforeAllResourcesReady;
    state->shareSceneLoadFrameBudget = options.shareSceneLoadFrameBudget;
    state->shareMeshArtifactLoads = options.shareMeshArtifactLoads;
    state->prioritizeMeshArtifactLoadsUntilSaturated = options.prioritizeMeshArtifactLoadsUntilSaturated;
    state->streamingBudget = options.streamingBudget;
    state->destroyedListener = TrackGameObjectDestroyedListener(
        [state](NLS::Engine::GameObject& destroyed)
        {
            RendererResourceResolutionTargetDestroyed(*state, destroyed);
        });
    if (auto* root = state->instanceRoot; root && root->IsAlive())
        m_context.prefabInstanceRegistry.MarkInstanceResourceFailure(*root, false);
    RegisterRendererResourceResolutionState(state);
    RefreshPrefabPendingResourcePresentation(*this, state->prefabAssetId);
    PrewarmRendererResourceMeshArtifacts(*this, *state);
    PrewarmRendererResourceMaterialArtifacts(*state);
    previewHandoffGuard.Disarm();
    DelayAction(
        [this, state]
        {
            RunRendererResourceResolutionStep(*this, state);
        },
        1);
}

bool NLS::Editor::EditorActions::DestroyGameObject(Engine::GameObject& p_actor)
{
    NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("destroying a GameObject through EditorActions");
    RemoveGameObjectFromSelection(p_actor);

    MarkOwningSceneDirty(p_actor);
    p_actor.MarkAsDestroy();
    NLS_LOG_INFO("GameObject destroyed");
    return true;
}

std::string FindDuplicatedGameObjectUniqueName(Engine::GameObject& p_duplicated, Engine::GameObject& p_newActor, Engine::Scene& p_scene)
{
    const auto parent = p_newActor.GetParent();
    const auto adjacentGameObjects = parent ? parent->GetChildren() : p_scene.GetGameObjects();

    auto availabilityChecker = [&parent, &adjacentGameObjects](std::string target) -> bool
    {
        const auto isGameObjectNameTaken = [&target, parent](auto actor)
        { return (parent || !actor->GetParent()) && actor->GetName() == target; };
        return std::find_if(adjacentGameObjects.begin(), adjacentGameObjects.end(), isGameObjectNameTaken) == adjacentGameObjects.end();
    };

    return Utils::String::GenerateUnique(p_duplicated.GetName(), availabilityChecker);
}

void NLS::Editor::EditorActions::DuplicateGameObject(Engine::GameObject& p_toDuplicate, Engine::GameObject* p_forcedParent, bool p_focus)
{
    // 	tinyxml2::XMLDocument doc;
    // 	tinyxml2::XMLNode* actorsRoot = doc.NewElement("actors");
    // 	p_toDuplicate.OnSerialize(doc, actorsRoot);
    // 	auto& newActor = CreateEmptyGameObject(false);
    // 	int64_t idToUse = newActor.GetID();
    // 	tinyxml2::XMLElement* currentActor = actorsRoot->FirstChildElement("GameObject");
    // 	newActor.OnDeserialize(doc, currentActor);
    //
    // 	newActor.SetID(idToUse);
    //
    // 	if (p_forcedParent)
    // 		newActor.SetParent(*p_forcedParent);
    // 	else
    // 	{
    //         auto currentScene = m_context.sceneManager.GetCurrentScene();
    //
    //         if (newActor.HasParent())
    //         {
    //             if (auto found = newActor.GetParent(); found)
    //             {
    //                 newActor.SetParent(*found);
    //             }
    //         }
    //
    //         const auto uniqueName = FindDuplicatedGameObjectUniqueName(p_toDuplicate, newActor, *currentScene);
    //         newActor.SetName(uniqueName);
    // 	}
    //
    // 	if (p_focus)
    // 		SelectGameObject(newActor);
    //
    // 	for (auto& child : p_toDuplicate.GetChildren())
    // 		DuplicateGameObject(*child, &newActor, false);
}

void NLS::Editor::EditorActions::SelectGameObject(Engine::GameObject& p_target)
{
    auto* previous = GetSelectedGameObject();
    if (previous == &p_target)
        return;

    if (previous != nullptr)
        GameObjectUnselectedEvent.Invoke(*previous);

    EditorSelectionService::Get().Select(
        InspectorTargetHandle::FromObject(p_target, InspectorTargetKind::GameObject));
    GameObjectSelectedEvent.Invoke(p_target);
}

void NLS::Editor::EditorActions::UnselectGameObject()
{
    if (auto* selected = GetSelectedGameObject())
        GameObjectUnselectedEvent.Invoke(*selected);
    EditorSelectionService::Get().Clear();
}

bool NLS::Editor::EditorActions::IsAnyGameObjectSelected() const
{
    return !GetSelectedGameObjects().empty();
}

void NLS::Editor::EditorActions::SelectGameObjects(
    const std::vector<Engine::GameObject*>& targets, Engine::GameObject* active)
{
    InspectorTargetSet selection;
    auto* scene = m_context.activePrefabStage && m_context.activePrefabStage->stageScene
        ? m_context.activePrefabStage->stageScene.get() : m_context.sceneManager.GetCurrentScene();
    for (auto* object : targets)
        if (object && object->GetScene() == scene && !object->IsEditorTransient())
            selection.targets.push_back(InspectorTargetHandle::FromObject(
                *object, InspectorTargetKind::GameObject));
    if (active)
        selection.activeTarget = InspectorTargetHandle::FromObject(
            *active, InspectorTargetKind::GameObject);
    EditorSelectionService::Get().SetSelection(std::move(selection));
}

std::vector<Engine::GameObject*> NLS::Editor::EditorActions::GetSelectedGameObjects() const
{
    std::vector<Engine::GameObject*> objects;
    auto* scene = m_context.activePrefabStage && m_context.activePrefabStage->stageScene
        ? m_context.activePrefabStage->stageScene.get() : m_context.sceneManager.GetCurrentScene();
    for (const auto& target : EditorSelectionService::Get().GetSelection().targets)
        if (target.kind == InspectorTargetKind::GameObject)
            if (auto* object = dynamic_cast<Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(target));
                object && object->GetScene() == scene && !object->IsEditorTransient())
                objects.push_back(object);
    return objects;
}

Engine::GameObject* NLS::Editor::EditorActions::GetActiveGameObject() const
{
    const auto* active = EditorSelectionService::Get().GetSelection().Active();
    if (!active || active->kind != InspectorTargetKind::GameObject) return nullptr;
    const auto objects = GetSelectedGameObjects();
    for (auto* object : objects)
        if (NativeReflectionAdapter::ResolveObject(*active) == object) return object;
    return nullptr;
}

bool NLS::Editor::EditorActions::IsGameObjectSelected(const Engine::GameObject& object) const
{
    const auto& selection = EditorSelectionService::Get().GetSelection();
    return std::any_of(selection.targets.begin(), selection.targets.end(), [&object](const auto& target)
    {
        return target.kind == InspectorTargetKind::GameObject && NativeReflectionAdapter::ResolveObject(target) == &object;
    });
}

void NLS::Editor::EditorActions::RemoveGameObjectFromSelection(const Engine::GameObject& object)
{
    auto& service = EditorSelectionService::Get();
    auto selection = service.GetSelection();
    std::erase_if(selection.targets, [&object](const auto& target)
    {
        if (target.kind != InspectorTargetKind::GameObject) return false;
        auto* selected = dynamic_cast<Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(target));
        return !selected || selected == &object || selected->IsDescendantOf(&object);
    });
    service.SetSelection(std::move(selection));
}

Engine::GameObject* NLS::Editor::EditorActions::GetSelectedGameObject() const
{
    const auto* target = EditorSelectionService::Get().GetSelection().Primary();
    if (target == nullptr || target->kind != InspectorTargetKind::GameObject)
        return nullptr;

    return dynamic_cast<Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(*target));
}

void NLS::Editor::EditorActions::MoveToTarget(Engine::GameObject& p_target)
{
    EDITOR_PANEL(SceneView, "Scene View").GetCameraController().MoveToTarget(p_target);
}

void NLS::Editor::EditorActions::CompileShaders()
{
    for (auto shader : m_context.shaderManager.GetResources())
        NLS::Render::ShaderLoader::Recompile(
            *shader.second,
            GetRealPath(shader.second->path),
            m_context.projectAssetsPath);
}

void NLS::Editor::EditorActions::SaveMaterials()
{
    for (auto [id, material] : m_context.materialManager.GetResources())
        NLS::Render::MaterialLoader::Save(*material, GetRealPath(material->path));
}

bool NLS::Editor::EditorActions::ImportAsset(const std::string& p_initialDestinationDirectory)
{
    using namespace Dialogs;

    std::string modelFormats = "*.fbx;*.obj;*.gltf;*.glb;";
    std::string textureFormats = "*.png;*.jpeg;*.jpg;*.tga";
    std::string shaderFormats = "*.shader;";
    std::string soundFormats = "*.mp3;*.ogg;*.wav;";

    OpenFileDialog selectAssetDialog("Select an asset to import", "", {"Any supported format", modelFormats + textureFormats + shaderFormats + soundFormats, "Model (.fbx, .obj, .gltf, .glb)", modelFormats, "Texture (.png, .jpeg, .jpg, .tga)", textureFormats, "Shader (.shader)", shaderFormats, "Sound (.mp3, .ogg, .wav)", soundFormats});

    if (!selectAssetDialog.Result().empty())
    {
        std::string source = selectAssetDialog.Result()[0];
        std::string extension = '.' + Utils::PathParser::GetExtension(source);
        std::string filename = Utils::PathParser::GetElementName(source);

        SaveFileDialog saveLocationDialog("Where to import?", p_initialDestinationDirectory + filename, {extension, extension});

        if (!saveLocationDialog.Result().empty())
        {
            std::string destination = saveLocationDialog.Result();

            if (!NLS::Core::FilesystemQuery::Exists(destination).value || MessageBox("File already exists", "The destination you have selected already exists, importing this file will erase the previous file content, are you sure about that?", MessageBox::EMessageType::WARNING, MessageBox::EButtonLayout::OK_CANCEL).GetUserAction() == MessageBox::EUserAction::OK)
            {
                // Fail-fast preserved as a dialog plus false. Both operands are already narrow strings, so this
                // crossing involves no path conversion at all.
                std::string copyDiagnostics;
                if (!NLS::Core::GetFileSystem().Copy(source, destination,
                        NLS::Core::CopyOverwritePolicy::kOverwrite, &copyDiagnostics))
                {
                    MessageBox("Asset import failed", "The asset could not be copied: " + copyDiagnostics,
                        MessageBox::EMessageType::ERROR);
                    return false;
                }
                if (!ImportCopiedAssetThroughDatabase(m_context.projectAssetsPath, destination))
                    return false;
                NLS_LOG_INFO("Asset \"" + destination + "\" imported");
                return true;
            }
        }
    }

    return false;
}

bool NLS::Editor::EditorActions::ImportAssetAtLocation(const std::string& p_destination)
{
    using namespace Dialogs;

    std::string modelFormats = "*.fbx;*.obj;*.gltf;*.glb;";
    std::string textureFormats = "*.png;*.jpeg;*.jpg;*.tga;";
    std::string shaderFormats = "*.shader;";
    std::string soundFormats = "*.mp3;*.ogg;*.wav;";

    OpenFileDialog selectAssetDialog("Select an asset to import", "", {"Any supported format", modelFormats + textureFormats + shaderFormats + soundFormats, "Model (.fbx, .obj, .gltf, .glb)", modelFormats, "Texture (.png, .jpeg, .jpg, .tga)", textureFormats, "Shader (.shader)", shaderFormats, "Sound (.mp3, .ogg, .wav)", soundFormats});

    if (!selectAssetDialog.Result().empty())
    {
        std::string source = selectAssetDialog.Result()[0];
        std::string destination = p_destination + Utils::PathParser::GetElementName(source);

        if (!NLS::Core::FilesystemQuery::Exists(destination).value || MessageBox("File already exists", "The destination you have selected already exists, importing this file will erase the previous file content, are you sure about that?", MessageBox::EMessageType::WARNING, MessageBox::EButtonLayout::OK_CANCEL).GetUserAction() == MessageBox::EUserAction::OK)
        {
            std::string copyDiagnostics;
            if (!NLS::Core::GetFileSystem().Copy(source, destination,
                    NLS::Core::CopyOverwritePolicy::kOverwrite, &copyDiagnostics))
            {
                MessageBox("Asset import failed", "The asset could not be copied: " + copyDiagnostics,
                    MessageBox::EMessageType::ERROR);
                return false;
            }
            if (!ImportCopiedAssetThroughDatabase(m_context.projectAssetsPath, destination))
                return false;
            NLS_LOG_INFO("Asset \"" + destination + "\" imported");
            return true;
        }
    }

    return false;
}

// Duplicate from AResourceManager.h
std::string NLS::Editor::EditorActions::GetRealPath(const std::string& p_path)
{
    if (p_path.empty())
        return {};

    if (std::filesystem::path(p_path).is_absolute())
        return p_path;

    std::string result;

    if (p_path[0] == ':') // The path is an engine path
    {
        result = m_context.engineAssetsPath + std::string(p_path.data() + 1, p_path.data() + p_path.size());
    }
    else // The path is a project path
    {
        result = m_context.projectAssetsPath + p_path;
    }

    return result;
}

std::string NLS::Editor::EditorActions::GetResourcePath(const std::string& p_path, bool p_isFromEngine)
{
    std::string result = p_path;

    if (Utils::String::Replace(result, p_isFromEngine ? m_context.engineAssetsPath : m_context.projectAssetsPath, ""))
    {
        if (p_isFromEngine)
            result = ':' + result;
    }

    return result;
}

void NLS::Editor::EditorActions::PropagateFolderRename(std::string p_previousName, std::string p_newName)
{
    p_previousName = Utils::PathParser::MakeNonWindowsStyle(p_previousName);
    p_newName = Utils::PathParser::MakeNonWindowsStyle(p_newName);

    for (auto& p : std::filesystem::recursive_directory_iterator(p_newName))
    {
        if (!p.is_directory())
        {
            std::string newFileName = Utils::PathParser::MakeNonWindowsStyle(p.path().string());
            std::string previousFileName;

            for (char c : newFileName)
            {
                previousFileName += c;
                if (previousFileName == p_newName)
                    previousFileName = p_previousName;
            }

            PropagateFileRename(Utils::PathParser::MakeNonWindowsStyle(previousFileName), Utils::PathParser::MakeNonWindowsStyle(newFileName));
        }
    }
}

void NLS::Editor::EditorActions::PropagateFolderDestruction(std::string p_folderPath)
{
    for (auto& p : std::filesystem::recursive_directory_iterator(p_folderPath))
    {
        if (!p.is_directory())
        {
            PropagateFileRename(Utils::PathParser::MakeNonWindowsStyle(p.path().string()), "?");
        }
    }
}

void NLS::Editor::EditorActions::PropagateScriptRename(std::string p_previousName, std::string p_newName)
{

}

void NLS::Editor::EditorActions::PropagateFileRename(std::string p_previousName, std::string p_newName)
{
     p_previousName = GetResourcePath(p_previousName);
     p_newName = GetResourcePath(p_newName);
 
     if (p_newName != "?")
     {
         /* If not a real rename is asked (Not delete) */
 
         NLS::Core::ServiceLocator::Get<NLS::Core::MeshManager>().MoveResource(p_previousName, p_newName);
 
         if (NLS::Core::ServiceLocator::Get<NLS::Core::TextureManager>().MoveResource(p_previousName, p_newName))
         {
             NLS::Render::Texture2D* resource = NLS::Core::ServiceLocator::Get<NLS::Core::TextureManager>()[p_newName];
             resource->path = p_newName;
         }
 
         if (NLS::Core::ServiceLocator::Get<NLS::Core::ShaderManager>().MoveResource(p_previousName, p_newName))
         {
             NLS::Render::Shader* resource = NLS::Core::ServiceLocator::Get<NLS::Core::ShaderManager>()[p_newName];
             resource->path = p_newName;
         }
 
         if (NLS::Core::ServiceLocator::Get<NLS::Core::MaterialManager>().MoveResource(p_previousName, p_newName))
         {
             NLS::Render::Material* resource = NLS::Core::ServiceLocator::Get<NLS::Core::MaterialManager>()[p_newName];
             resource->path = p_newName;
         }
     }
     else
     {
         if (auto texture = NLS::Core::ServiceLocator::Get<NLS::Core::TextureManager>().GetResource(p_previousName, false))
         {
            for (auto [name, instance] : NLS::Core::ServiceLocator::Get<NLS::Core::MaterialManager>().GetResources())
                 if (instance)
                 {
                     std::vector<std::string> textureUniformsToClear;
                     for (const auto& [uniformName, value] : instance->GetUniformsData())
                         if (value.has_value() && value.type() == typeid(NLS::Render::Texture2D*))
                             if (std::any_cast<NLS::Render::Texture2D*>(value) == texture)
                                 textureUniformsToClear.push_back(uniformName);

                     for (const auto& uniformName : textureUniformsToClear)
                         instance->Set<NLS::Render::Texture2D*>(uniformName, nullptr);
                 }
 
             auto& assetView = EDITOR_PANEL(AssetView, "Asset View");
             auto assetViewRes = assetView.GetResource();
             if (auto pval = std::get_if<NLS::Render::Texture2D*>(&assetViewRes); pval && *pval)
                 assetView.ClearResource();
 
             NLS::Core::ServiceLocator::Get<NLS::Core::TextureManager>().UnloadResource(p_previousName);
         }
 
		if (auto shader = NLS::Core::ServiceLocator::Get<NLS::Core::ShaderManager>().GetResource(p_previousName, false))
		{
			for (auto [name, instance] : NLS::Core::ServiceLocator::Get<NLS::Core::MaterialManager>().GetResources())
                 if (instance && instance->GetShader() == shader)
                     instance->SetShader(nullptr);
 
             NLS::Core::ServiceLocator::Get<NLS::Core::ShaderManager>().UnloadResource(p_previousName);
         }
 
         if (auto mesh = NLS::Core::ServiceLocator::Get<NLS::Core::MeshManager>().GetResource(p_previousName, false))
         {
             auto& assetView = EDITOR_PANEL(AssetView, "Asset View");
             auto assetViewRes = assetView.GetResource();
             if (auto pval = std::get_if<NLS::Render::Mesh*>(&assetViewRes); pval && *pval)
                 assetView.ClearResource();
 
            if (auto currentScene = m_context.sceneManager.GetCurrentScene())
            {
                 for (auto actor : currentScene->GetGameObjects())
                     if (auto meshFilter = actor->GetComponent<Engine::MeshFilter>(); meshFilter && meshFilter->ResolveMesh() == mesh)
                     {
                         meshFilter->SetMesh(nullptr);
                         m_context.sceneManager.MarkCurrentSceneDirty();
                     }
            }
 
             NLS::Core::ServiceLocator::Get<NLS::Core::MeshManager>().UnloadResource(p_previousName);
         }
 
		if (auto material = NLS::Core::ServiceLocator::Get<NLS::Core::MaterialManager>().GetResource(p_previousName, false))
		{
			auto& assetView = EDITOR_PANEL(AssetView, "Asset View");
             auto assetViewRes = assetView.GetResource();
             if (auto pval = std::get_if<NLS::Render::Material*>(&assetViewRes); pval && *pval)
                 assetView.ClearResource();
 
            if (auto currentScene = m_context.sceneManager.GetCurrentScene())
            {
                 for (auto actor : currentScene->GetGameObjects())
                     if (auto meshRenderer = actor->GetComponent<Engine::MeshRenderer>(); meshRenderer)
                     {
                         meshRenderer->RemoveMaterialByInstance(*material);
                         m_context.sceneManager.MarkCurrentSceneDirty();
                     }
            }
 
             NLS::Core::ServiceLocator::Get<NLS::Core::MaterialManager>().UnloadResource(p_previousName);
         }
     }
 
     switch (Utils::PathParser::GetFileType(p_previousName))
     {
         case Utils::PathParser::EFileType::MATERIAL:
             PropagateFileRenameThroughSavedFilesOfType(p_previousName, p_newName, Utils::PathParser::EFileType::SCENE);
             break;
         case Utils::PathParser::EFileType::MODEL:
             PropagateFileRenameThroughSavedFilesOfType(p_previousName, p_newName, Utils::PathParser::EFileType::SCENE);
             break;
         case Utils::PathParser::EFileType::SHADER:
             PropagateFileRenameThroughSavedFilesOfType(p_previousName, p_newName, Utils::PathParser::EFileType::MATERIAL);
             break;
         case Utils::PathParser::EFileType::TEXTURE:
             PropagateFileRenameThroughSavedFilesOfType(p_previousName, p_newName, Utils::PathParser::EFileType::MATERIAL);
             break;
         case Utils::PathParser::EFileType::SOUND:
             PropagateFileRenameThroughSavedFilesOfType(p_previousName, p_newName, Utils::PathParser::EFileType::SCENE);
             break;
     }
 
	EDITOR_PANEL(Inspector, "Inspector").Refresh();
}

void NLS::Editor::EditorActions::PropagateFileRenameThroughSavedFilesOfType(const std::string& p_previousName, const std::string& p_newName, Utils::PathParser::EFileType p_fileType)
{
    for (auto& entry : std::filesystem::recursive_directory_iterator(m_context.projectAssetsPath))
    {
        if (Utils::PathParser::GetFileType(entry.path().string()) == p_fileType)
        {
            using namespace std;

            {
                ifstream in(entry.path().string().c_str());
                ofstream out("TEMP");
                string wordToReplace(">" + p_previousName + "<");
                string wordToReplaceWith(">" + p_newName + "<");

                string line;
                size_t len = wordToReplace.length();
                while (getline(in, line))
                {
                    if (Utils::String::Replace(line, wordToReplace, wordToReplaceWith))
                        NLS_LOG_INFO("Asset retargeting: \"" + p_previousName + "\" to \"" + p_newName + "\" in \"" + entry.path().string() + "\"");
                    out << line << '\n';
                }

                out.close();
                in.close();
            }

            // Fail-fast preserved: the throwing copy_file aborted this loop; the rewrite still does.
            std::string copyDiagnostics;
            if (!NLS::Core::GetFileSystem().Copy("TEMP", entry.path().string(),
                    NLS::Core::CopyOverwritePolicy::kOverwrite, &copyDiagnostics))
                throw std::runtime_error("repository file could not be written: " +
                    entry.path().string() + " (" + copyDiagnostics + ")");
            // Cleanup: the result was ignored before, and an absent "TEMP" is not a failure worth reporting.
            (void)NLS::Core::GetFileSystem().Delete("TEMP", /*recurse=*/false);
        }
    }
}

void NLS::Editor::EditorActions::RefreshWindowTitle()
{
    const auto scenePath = m_context.sceneManager.GetCurrentSceneSourcePath();
    const std::string sceneName = scenePath.empty() ? "Untitled Scene" : GetResourcePath(scenePath);
    const std::string dirtyMarker = m_context.sceneManager.HasUnsavedSceneChanges() ? "*" : "";
    m_context.window->SetTitle(m_context.windowSettings.title + " - " + sceneName + dirtyMarker);
}
