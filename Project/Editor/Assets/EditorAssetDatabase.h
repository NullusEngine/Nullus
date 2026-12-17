#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetId.h"
#include "Assets/ImportProgressTracker.h"
#include "Core/AssetFileWatcher.h"
#include "Engine/Assets/PrefabAsset.h"
#include "Engine/Assets/RuntimeAssetDatabase.h"

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace NLS::Editor
{
enum class GeneratedPrefabEditPolicy
{
    ReadOnlyGenerated,
    EditableSource
};

struct GeneratedPrefabState
{
    NLS::Core::AssetId sourceAssetId;
    std::string subAssetKey;
    GeneratedPrefabEditPolicy editPolicy = GeneratedPrefabEditPolicy::ReadOnlyGenerated;
    bool generatedReadOnly = true;

    bool CanEditInPlace() const;
    bool CanCreateEditableVariant() const;
    bool CanUnpackToSceneObjects() const;
};

struct EditorAssetCommandDescriptor
{
    std::string commandId;
    std::string displayName;
    bool enabled = false;
};

struct EditorImportProgressStatus
{
    bool visible = false;
    std::string label;
    float normalizedProgress = 0.0f;
    bool cancellable = false;
};

struct EditorMaterialViewportBinding
{
    std::string rendererDebugName;
    uint32_t slotIndex = 0u;
    NLS::Engine::RuntimeAssetRef reference;
    std::string artifactPath;
    bool resolved = false;
};

enum class PrefabCommandSurface
{
    AssetBrowser,
    Inspector
};

enum class PrefabCommandSubject
{
    None,
    SceneSelection,
    SourcePrefabAsset,
    GeneratedModelPrefabAsset,
    PrefabInstance,
    MissingPrefabInstance
};

struct PrefabCommandSurfaceRequest
{
    PrefabCommandSurface surface = PrefabCommandSurface::AssetBrowser;
    PrefabCommandSubject subject = PrefabCommandSubject::None;
    NLS::Core::AssetId prefabAssetId;
    std::string prefabSubAssetKey;
    bool assetExists = false;
    bool generatedReadOnly = false;
    bool connectedInstance = false;
    bool editableSourceArtifactContext = false;
    size_t overrideCount = 0u;
};

enum class AssetDragDropCommandSubject
{
    Unknown,
    PrefabAssetToHierarchy,
    GeneratedModelPrefabAssetToHierarchy,
    MaterialAssetToRenderer,
    TextureAssetToRenderer,
    HierarchyObjectToAssetFolder,
    PrefabInstanceToAssetFolder,
    GeneratedModelPrefabInstanceToAssetFolder
};

struct AssetDragDropCommandSurfaceRequest
{
    AssetDragDropCommandSubject subject = AssetDragDropCommandSubject::Unknown;
    bool targetExists = false;
    bool targetReadOnly = false;
    bool rendererTarget = false;
    bool editableAssetFolder = false;
    bool generatedReadOnly = false;
};

namespace AssetDatabase
{
/// @brief Updates one generated prefab's edit policy for a set of mounts.
/// @param roots Project mounts owning the generated prefab.
/// @param state Generated source identity and policy.
void RegisterGeneratedPrefab(std::span<const EditorAssetRoot> roots, GeneratedPrefabState state);

/// @brief Finds a generated prefab in the requested project.
/// @param roots Owning mounts.
/// @param sourceAssetId Source asset identity.
/// @param subAssetKey Generated prefab key.
/// @return A copy of the policy if registered.
std::optional<GeneratedPrefabState> FindGeneratedPrefabState(
    std::span<const EditorAssetRoot> roots, NLS::Core::AssetId sourceAssetId, const std::string& subAssetKey);

/// @brief Gets available actions on a generated prefab.
/// @param roots Owning mounts.
/// @param sourceAssetId Source asset identity.
/// @param subAssetKey Generated prefab key.
/// @return Enabled and disabled commands for this prefab.
std::vector<EditorAssetCommandDescriptor> GetGeneratedPrefabCommands(
    std::span<const EditorAssetRoot> roots, NLS::Core::AssetId sourceAssetId, const std::string& subAssetKey);

/// @brief Lists authoring operations for the current selection.
/// @param request Prefab selection and editing context.
/// @return Prefab actions with their enabled states.
std::vector<EditorAssetCommandDescriptor> GetPrefabCommandSurface(const PrefabCommandSurfaceRequest& request);

/// @brief Resolves the commands available for a drop.
/// @param request Drag source and destination capabilities.
/// @return Applicable drop commands.
std::vector<EditorAssetCommandDescriptor> GetAssetDragDropCommandSurface(const AssetDragDropCommandSurfaceRequest& request);

/// @brief Resolves import status commands.
/// @param progress Batch counters and active job.
/// @return Commands for the current import status.
std::vector<EditorAssetCommandDescriptor> GetImportProgressCommandSurface(const ImportBatchProgress& progress);

/// @brief Formats visible progress for a running import.
/// @param activeEvent Active job, if any.
/// @return Status bar presentation.
EditorImportProgressStatus GetImportProgressStatus(const std::optional<ImportProgressEvent>& activeEvent);

/// @brief Resolves material slots for the editor viewport.
/// @param prefab Prefab being previewed.
/// @param runtimeAssets Published runtime assets.
/// @return Renderer slots and their resolved artifacts.
std::vector<EditorMaterialViewportBinding> GetMaterialPreviewBindings(
    const NLS::Engine::PrefabArtifact& prefab, const NLS::Engine::RuntimeAssetDatabase& runtimeAssets);

/// @brief Counts registered generated prefabs for one project.
/// @param roots Owning mounts.
/// @return Unique source and sub-asset pairs.
size_t GetGeneratedPrefabStateCount(std::span<const EditorAssetRoot> roots);
} // namespace AssetDatabase

enum class AssetRefreshReason
{
    ManualReimport,
    DependencyChanged,
    FileWatcherChanged
};

struct AssetRefreshRequest
{
    std::filesystem::path path;
    AssetRefreshReason reason = AssetRefreshReason::ManualReimport;
};

class AssetRefreshScheduler
{
public:
    void RequestRefresh(std::filesystem::path path, AssetRefreshReason reason);
    void PollWatcher(NLS::Editor::AssetFileWatcher& watcher, const std::filesystem::path& root);
    bool HasPendingRefresh() const;
    std::vector<AssetRefreshRequest> ConsumeRefreshRequests();

private:
    std::vector<AssetRefreshRequest> m_requests;
};

enum class AssetPreimportReason
{
    EditorStartup,
    FileWatcherChanged,
    AssetCopiedOrMoved
};

struct AssetPreimportPlan
{
    std::vector<std::string> assetPaths;
};

struct AssetPreimportRequest
{
    AssetPreimportRequest() = default;
    AssetPreimportRequest(
        const AssetPreimportReason requestReason,
        std::vector<std::filesystem::path> requestChangedPaths)
        : reason(requestReason)
        , changedPaths(std::move(requestChangedPaths))
    {
    }

    AssetPreimportReason reason = AssetPreimportReason::EditorStartup;
    std::vector<std::filesystem::path> changedPaths;
    std::vector<std::string> candidateAssetPaths;
    // The startup cache has already verified every referenced artifact payload.
    bool startupCacheValidatedArtifactPayloads = false;
    // Source contents, dependencies, and manifest freshness were verified by the startup cache.
    bool startupCacheValidatedManifestFreshness = false;
    // Explicit prewarm tooling may intentionally rebuild every candidate even
    // when its manifest is current.
    bool forceRebuildAll = false;
};

/// @brief Checks whether the import scheduler can compile an asset at this path.
/// @param assetPath Project asset path, including the source filename.
/// @return True if a registered shared importer accepts the source.
bool IsPreimportableAsset(const std::string& assetPath);

class AssetPreimportScheduler
{
public:
    AssetPreimportPlan BuildPlan(std::span<const NLS::Editor::EditorAssetRoot> databaseRoots) const;
    AssetPreimportPlan BuildPlan(std::span<const NLS::Editor::EditorAssetRoot> databaseRoots, AssetPreimportReason reason) const;
    AssetPreimportPlan BuildPlan(std::span<const NLS::Editor::EditorAssetRoot> databaseRoots, const AssetPreimportRequest& request) const;
    bool Run(std::span<const NLS::Editor::EditorAssetRoot> databaseRoots, ImportProgressTracker& progressTracker);
    bool Run(
        std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
        ImportProgressTracker& progressTracker,
        AssetPreimportReason reason);
    bool Run(
        std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
        ImportProgressTracker& progressTracker,
        const AssetPreimportRequest& request);
    bool RunAlreadyPlanned(
        std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
        ImportProgressTracker& progressTracker,
        const AssetPreimportRequest& request,
        const AssetPreimportPlan& plan);
    bool ShouldRunForReason(AssetPreimportReason reason) const;
};
}
