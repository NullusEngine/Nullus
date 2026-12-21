#include "Assets/EditorAssetDatabase.h"
#include "Assets/AssetImporterFacade.h"
#include "Assets/AssetPath.h"
#include "Assets/AssetTypeRegistry.h"
#include "Assets/SerializedFile.h"
#include "Cook/CookTypes.h"
#include "Engine/Serialize/PersistentManager.h"

#include "Rendering/Assets/ShaderArtifact.h"
#include "Rendering/Assets/TextureArtifact.h"
#include "Rendering/SceneRendererMaterialBinding.h"

#include <algorithm>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace NLS::Editor
{
namespace
{
void AddCommand(
    std::vector<EditorAssetCommandDescriptor>& commands,
    std::string commandId,
    std::string displayName,
    bool enabled)
{
    commands.push_back({std::move(commandId), std::move(displayName), enabled});
}

bool CanOpenPrefab(const PrefabCommandSurfaceRequest& request)
{
    return request.assetExists && request.prefabAssetId.IsValid();
}

bool CanCreateVariant(const PrefabCommandSurfaceRequest& request)
{
    return request.assetExists &&
        request.prefabAssetId.IsValid() &&
        (request.subject == PrefabCommandSubject::SourcePrefabAsset ||
            request.subject == PrefabCommandSubject::GeneratedModelPrefabAsset ||
            request.subject == PrefabCommandSubject::PrefabInstance);
}

bool CanUnpackPrefab(const PrefabCommandSurfaceRequest& request)
{
    return request.subject == PrefabCommandSubject::PrefabInstance ||
        request.subject == PrefabCommandSubject::MissingPrefabInstance ||
        request.subject == PrefabCommandSubject::GeneratedModelPrefabAsset;
}

bool CanApplyOverrides(const PrefabCommandSurfaceRequest& request)
{
    return request.subject == PrefabCommandSubject::PrefabInstance &&
        request.connectedInstance &&
        request.assetExists &&
        request.editableSourceArtifactContext &&
        request.overrideCount > 0u;
}

bool CanRevertOverrides(const PrefabCommandSurfaceRequest& request)
{
    return (request.subject == PrefabCommandSubject::PrefabInstance ||
        request.subject == PrefabCommandSubject::MissingPrefabInstance) &&
        request.overrideCount > 0u;
}

bool CanDropToMutableHierarchy(const AssetDragDropCommandSurfaceRequest& request)
{
    return request.targetExists && !request.targetReadOnly;
}

bool CanDropToEditableAssetFolder(const AssetDragDropCommandSurfaceRequest& request)
{
    return request.targetExists && !request.targetReadOnly && request.editableAssetFolder;
}
}

bool GeneratedPrefabState::CanEditInPlace() const
{
    return editPolicy == GeneratedPrefabEditPolicy::EditableSource && !generatedReadOnly;
}

bool GeneratedPrefabState::CanCreateEditableVariant() const
{
    return sourceAssetId.IsValid();
}

bool GeneratedPrefabState::CanUnpackToSceneObjects() const
{
    return sourceAssetId.IsValid();
}

std::vector<EditorAssetCommandDescriptor> AssetDatabase::GetGeneratedPrefabCommands(
    std::span<const EditorAssetRoot> roots,
    NLS::Core::AssetId sourceAssetId,
    const std::string& subAssetKey)
{
    std::vector<EditorAssetCommandDescriptor> commands;
    const auto state = FindGeneratedPrefabState(roots, sourceAssetId, subAssetKey);
    if (!state)
        return commands;

    commands.push_back({
        "prefab.create-variant",
        "Create Variant",
        state->CanCreateEditableVariant()
    });
    commands.push_back({
        "prefab.unpack",
        "Unpack",
        state->CanUnpackToSceneObjects()
    });
    return commands;
}

std::vector<EditorAssetCommandDescriptor> AssetDatabase::GetPrefabCommandSurface(
    const PrefabCommandSurfaceRequest& request)
{
    std::vector<EditorAssetCommandDescriptor> commands;
    AddCommand(
        commands,
        "prefab.create-from-selection",
        "Create Prefab",
        request.surface == PrefabCommandSurface::AssetBrowser &&
            request.subject != PrefabCommandSubject::GeneratedModelPrefabAsset);
    AddCommand(commands, "prefab.open", "Open Prefab", CanOpenPrefab(request));
    AddCommand(commands, "prefab.create-variant", "Create Variant", CanCreateVariant(request));
    AddCommand(commands, "prefab.apply-overrides", "Apply Overrides", CanApplyOverrides(request));
    AddCommand(commands, "prefab.revert-overrides", "Revert Overrides", CanRevertOverrides(request));
    AddCommand(commands, "prefab.unpack", "Unpack", CanUnpackPrefab(request));
    return commands;
}

std::vector<EditorAssetCommandDescriptor> AssetDatabase::GetAssetDragDropCommandSurface(
    const AssetDragDropCommandSurfaceRequest& request)
{
    std::vector<EditorAssetCommandDescriptor> commands;
    switch (request.subject)
    {
    case AssetDragDropCommandSubject::PrefabAssetToHierarchy:
    case AssetDragDropCommandSubject::GeneratedModelPrefabAssetToHierarchy:
        AddCommand(
            commands,
            "dragdrop.instantiate-prefab",
            "Instantiate Prefab",
            CanDropToMutableHierarchy(request));
        break;
    case AssetDragDropCommandSubject::MaterialAssetToRenderer:
        AddCommand(
            commands,
            "dragdrop.assign-material",
            "Assign Material",
            CanDropToMutableHierarchy(request) && request.rendererTarget);
        break;
    case AssetDragDropCommandSubject::TextureAssetToRenderer:
        AddCommand(
            commands,
            "dragdrop.create-material-and-assign",
            "Create Material And Assign",
            CanDropToMutableHierarchy(request) && request.rendererTarget);
        break;
    case AssetDragDropCommandSubject::HierarchyObjectToAssetFolder:
        AddCommand(
            commands,
            "dragdrop.save-as-prefab",
            "Save As Prefab",
            CanDropToEditableAssetFolder(request));
        AddCommand(commands, "dragdrop.create-variant", "Create Variant", false);
        AddCommand(commands, "dragdrop.create-unpacked-copy", "Create Unpacked Copy", false);
        break;
    case AssetDragDropCommandSubject::PrefabInstanceToAssetFolder:
        AddCommand(
            commands,
            "dragdrop.save-as-prefab",
            "Save As Prefab",
            CanDropToEditableAssetFolder(request) && !request.generatedReadOnly);
        AddCommand(
            commands,
            "dragdrop.create-variant",
            "Create Variant",
            CanDropToEditableAssetFolder(request));
        AddCommand(
            commands,
            "dragdrop.create-unpacked-copy",
            "Create Unpacked Copy",
            CanDropToEditableAssetFolder(request));
        break;
    case AssetDragDropCommandSubject::GeneratedModelPrefabInstanceToAssetFolder:
        AddCommand(commands, "dragdrop.save-as-prefab", "Save As Prefab", false);
        AddCommand(
            commands,
            "dragdrop.create-variant",
            "Create Variant",
            CanDropToEditableAssetFolder(request));
        AddCommand(
            commands,
            "dragdrop.create-unpacked-copy",
            "Create Unpacked Copy",
            CanDropToEditableAssetFolder(request));
        break;
    case AssetDragDropCommandSubject::Unknown:
    default:
        break;
    }
    return commands;
}

std::vector<EditorAssetCommandDescriptor> AssetDatabase::GetImportProgressCommandSurface(
    const ImportBatchProgress& progress)
{
    std::vector<EditorAssetCommandDescriptor> commands;
    const auto hasRunningImport = progress.activeJob.has_value();
    const auto hasVisibleStatus =
        hasRunningImport ||
        progress.completedAssets > 0u ||
        progress.failedAssets > 0u ||
        progress.cancelledAssets > 0u;

    AddCommand(commands, "assetimport.show-progress", "Show Import Progress", hasVisibleStatus);
    AddCommand(commands, "assetimport.cancel", "Cancel Import", hasRunningImport);
    return commands;
}

EditorImportProgressStatus AssetDatabase::GetImportProgressStatus(
    const std::optional<ImportProgressEvent>& activeEvent)
{
    EditorImportProgressStatus status;
    if (!activeEvent.has_value())
        return status;

    status.visible = true;
    status.normalizedProgress = static_cast<float>(activeEvent->normalizedProgress);
    status.cancellable = IsImportCancellable(*activeEvent);
    status.label = activeEvent->message.empty()
        ? "Processing assets"
        : activeEvent->message;
    if (!activeEvent->sourcePath.empty())
        status.label += " - " + activeEvent->sourcePath;
    return status;
}

std::vector<EditorMaterialViewportBinding> AssetDatabase::GetMaterialPreviewBindings(
    const NLS::Engine::PrefabArtifact& prefab,
    const NLS::Engine::RuntimeAssetDatabase& runtimeAssets)
{
    std::vector<EditorMaterialViewportBinding> bindings;
    const auto sceneBindings = NLS::Engine::ResolveSceneRendererMaterialBindings(
        prefab,
        runtimeAssets);
    bindings.reserve(sceneBindings.size());
    for (const auto& binding : sceneBindings)
    {
        bindings.push_back({
            binding.rendererDebugName,
            binding.slotIndex,
            binding.reference,
            binding.artifactPath,
            binding.resolved
        });
    }
    return bindings;
}

bool IsPreimportableAsset(const std::string& assetPath)
{
    return NLS::Cook::AssetCompiler::IsSupportedAssetType(NLS::Core::InferAssetTypeId(assetPath), assetPath);
}

namespace
{
std::string DefaultGeneratedPrefabSubAssetKey(const std::string& assetPath)
{
    return "prefab:" + std::filesystem::path(assetPath).stem().generic_string();
}

void SortPreimportableAssetPaths(std::vector<std::string>& assets)
{
    std::sort(
        assets.begin(),
        assets.end(),
        [](const std::string& lhs, const std::string& rhs)
        {
            const auto lhsPriority = NLS::Cook::AssetCompiler::GetCookPriority(NLS::Core::InferAssetTypeId(lhs), lhs);
            const auto rhsPriority = NLS::Cook::AssetCompiler::GetCookPriority(NLS::Core::InferAssetTypeId(rhs), rhs);
            if (lhsPriority != rhsPriority)
                return lhsPriority < rhsPriority;
            return lhs < rhs;
        });
}

std::vector<std::string> CollectPreimportableAssets(std::span<const NLS::Editor::EditorAssetRoot> databaseRoots)
{
    auto assets = NLS::Editor::AssetDatabase::FindAssets({}, {}, databaseRoots);
    std::erase_if(assets, [&databaseRoots](const std::string& assetPath)
                  { return !IsPreimportableAsset(assetPath) || NLS::Editor::AssetDatabase::IsReadOnlyAssetPath(assetPath, databaseRoots); });
    return assets;
}

bool IsWarmPreimportableAsset(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    const std::string& assetPath,
    const bool artifactManifestCurrent)
{
    if (!artifactManifestCurrent)
        return false;

    const auto assetType = NLS::Core::InferAssetType(assetPath);
    if (assetType == NLS::Core::AssetType::Prefab ||
        assetType == NLS::Core::AssetType::ModelScene)
    {
        return NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(
                   assetPath,
                   DefaultGeneratedPrefabSubAssetKey(assetPath),
                   databaseRoots)
            .has_value();
    }

    const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(assetPath, databaseRoots);
    const auto* mainAsset = manifest ? manifest->FindPrimaryArtifact() : nullptr;
    if (!mainAsset || mainAsset->artifactPath.empty())
        return false;

    const auto physicalArtifactPath = NLS::Editor::AssetDatabase::ResolveArtifactPathAtPath(assetPath, mainAsset->subAssetKey, databaseRoots);
    if (physicalArtifactPath.empty())
        return false;

    if (assetType == NLS::Core::AssetType::Texture)
    {
        return NLS::Render::ReadTextureArtifactHeaderPreview(
            physicalArtifactPath,
            64u * 1024u).has_value();
    }

    if (assetType == NLS::Core::AssetType::Shader)
    {
        const auto artifact = NLS::Render::LoadShaderArtifact(physicalArtifactPath);
        return artifact.has_value() &&
            // Editor imports currently compile DXIL; other targets are built
            // separately by the shared compiler for their own artifact variant.
            NLS::Render::HasUsableShaderArtifactStage(*artifact, NLS::Render::ShaderTargetPlatform::DXIL);
    }

    const auto prefix = NLS::Core::ReadSerializedFilePayloadPrefixFromFile(
        physicalArtifactPath, mainAsset->artifactType,
        NLS::Core::ArtifactSchemaVersion(mainAsset->artifactType), 0u, 512u * 1024u);
    return prefix && prefix->metadata.sourceAssetId == mainAsset->sourceAssetId &&
        prefix->metadata.subAssetKey == mainAsset->subAssetKey;
}

bool ShouldForcePreimport(const AssetPreimportReason reason)
{
    return reason == AssetPreimportReason::FileWatcherChanged ||
        reason == AssetPreimportReason::AssetCopiedOrMoved;
}

class ChangedPathIndex
{
    using Paths = std::unordered_set<std::filesystem::path>;

    static std::filesystem::path Normalize(const std::filesystem::path& path)
    {
        auto result = path.lexically_normal();
        if (!result.has_filename() && result.has_relative_path())
            result = result.parent_path();
        return result;
    }

    static bool Contains(const Paths& changes, std::filesystem::path path)
    {
        if (changes.contains({}) || (path.is_relative() && changes.contains(".") && !path.empty() && *path.begin() != ".."))
            return true;
        while (!path.empty())
        {
            if (changes.contains(path))
                return true;
            if (path == path.root_path() || path.filename() == "..")
                break;
            path = path.parent_path();
        }
        return false;
    }

public:
    ChangedPathIndex(std::span<const EditorAssetRoot> roots, std::span<const std::filesystem::path> changes)
        : m_roots(roots), m_changes(changes)
    {
        m_global.reserve(changes.size());
        for (const auto& path : changes)
        {
            if (!m_global.insert(Normalize(path)).second)
                continue;
            if (const auto editorPath = AssetDatabase::TryGetEditorAssetPath(path, roots))
                m_global.insert(Normalize(*editorPath));
        }
    }

    bool MatchesAsset(const std::string& assetPath) const
    {
        return m_changes.empty() || Contains(m_global, Normalize(assetPath)) || Contains(m_global, Normalize(assetPath + ".meta"));
    }

    bool MatchesManifest(const std::string& owner, const Core::ArtifactManifest& manifest)
    {
        const Paths* local = nullptr;
        for (const auto& dependency : manifest.dependencies)
        {
            if (dependency.kind != Core::AssetDependencyKind::SourceFileHash && dependency.kind != Core::AssetDependencyKind::PathToGuidMapping)
                continue;
            const auto path = Normalize(dependency.value);
            if (Contains(m_global, path))
                return true;
            if (!local)
                local = &MountChanges(owner);
            if (Contains(*local, path))
                return true;
        }
        return false;
    }

private:
    const Paths& MountChanges(const std::string& owner)
    {
        // Only the owning mount affects the relative spelling of a dependency.
        // Resolve each change once per mount, even for manifests with many dependencies.
        if (!m_catalog)
            m_catalog = AssetDatabase::GetPublishedState(m_roots);
        if (!m_catalog || !m_catalog->sourceAliases)
            return m_global;
        const auto alias = m_catalog->sourceAliases->find(NormalizeEditorAssetPath(owner));
        if (alias == m_catalog->sourceAliases->end())
            return m_global;
        const auto* root = FindEditorAssetRootForAbsolutePath(m_catalog->roots, alias->second);
        if (!root)
            return m_global;
        auto [entry, inserted] = m_byRoot.try_emplace(root);
        if (inserted)
        {
            auto& local = entry->second;
            local.reserve(m_changes.size());
            for (const auto& change : m_changes)
            {
                if (const auto relative = AssetDatabase::TryGetRootRelativeAssetPath(owner, change, m_roots))
                {
                    local.insert(Normalize(*relative));
                    local.insert(Normalize(root->path.filename() / *relative));
                }
            }
        }
        return entry->second;
    }

    std::span<const EditorAssetRoot> m_roots;
    std::span<const std::filesystem::path> m_changes;
    Paths m_global;
    std::shared_ptr<const AssetDatabasePublishedState> m_catalog;
    std::unordered_map<const EditorAssetRoot*, Paths> m_byRoot;
};

std::vector<std::filesystem::path> ChangedPrefabSources(
    std::span<const EditorAssetRoot> roots,
    const AssetPreimportRequest& request)
{
    if (request.reason != AssetPreimportReason::AssetCopiedOrMoved || request.forceRebuildAll || request.changedPaths.empty())
        return {};

    const std::vector<EditorAssetRoot> mounts(roots.begin(), roots.end());
    std::vector<std::filesystem::path> paths;
    for (auto path : request.changedPaths)
    {
        if (NLS::Core::IsMetaFilePath(path))
            path.replace_extension();
        if (NLS::Core::InferAssetType(path) != NLS::Core::AssetType::Prefab)
            return {};
        const auto absolute = ResolveEditorAssetPath(mounts, path.generic_string());
        if (absolute.empty())
            return {};
        if (std::find(paths.begin(), paths.end(), absolute) == paths.end())
            paths.push_back(absolute);
    }
    return paths;
}

AssetPreimportPlan PlanChangedPrefabs(
    const AssetPreimportScheduler& scheduler,
    std::span<const EditorAssetRoot> roots,
    AssetPreimportRequest request,
    std::span<const std::filesystem::path> paths)
{
    const auto state = AssetDatabase::GetPublishedState(roots);
    if (!state || !state->sources)
        return {};

    request.candidateAssetPaths.clear();
    for (const auto& path : paths)
    {
        const auto* record = state->sources->FindByPath(path);
        if (record)
            request.candidateAssetPaths.push_back(AssetDatabase::GUIDToAssetPath(*state, record->id.ToString()));
    }
    if (state->importedAssets)
    {
        ChangedPathIndex changes(roots, request.changedPaths);
        for (const auto& [id, source] : *state->importedAssets)
        {
            if (source.manifest.dependencies.empty())
                continue;
            const auto owner = AssetDatabase::GUIDToAssetPath(*state, id.ToString());
            if (!owner.empty() && changes.MatchesManifest(owner, source.manifest))
                request.candidateAssetPaths.push_back(owner);
        }
    }
    if (request.candidateAssetPaths.empty())
        return {};
    return scheduler.BuildPlan(roots, request);
}

bool ImportCurrentPlan(
    std::span<const EditorAssetRoot> databaseRoots,
    ImportProgressTracker& progressTracker,
    const AssetPreimportRequest& request,
    const AssetPreimportPlan& plan)
{
    const bool forcePreimport = ShouldForcePreimport(request.reason) || request.forceRebuildAll;
    // A startup plan can contain a current manifest whose artifact is corrupt.
    // Rebuild planned entries so the compiler cannot reuse that broken blob.
    const bool rebuildPlannedAssets = forcePreimport || request.reason == AssetPreimportReason::EditorStartup;
    std::vector<std::string> pendingAssetPaths;
    pendingAssetPaths.reserve(plan.assetPaths.size());
    for (const auto& assetPath : plan.assetPaths)
    {
        if (request.reason == AssetPreimportReason::FileWatcherChanged && AssetImporterFacade::IsReimportInProgress(assetPath))
        {
            continue;
        }
        if (forcePreimport && !request.forceRebuildAll)
        {
            const bool manifestCurrent = NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(assetPath, false, databaseRoots);
            if (IsWarmPreimportableAsset(databaseRoots, assetPath, manifestCurrent))
                continue;
        }
        pendingAssetPaths.push_back(assetPath);
    }

    return NLS::Editor::AssetDatabase::ImportAssetsFromCurrentDatabase(
        pendingAssetPaths, progressTracker, rebuildPlannedAssets, std::max<size_t>(pendingAssetPaths.size(), 1u), databaseRoots);
}
}

AssetPreimportPlan AssetPreimportScheduler::BuildPlan(std::span<const NLS::Editor::EditorAssetRoot> databaseRoots) const
{
    return BuildPlan(databaseRoots, AssetPreimportReason::EditorStartup);
}

AssetPreimportPlan AssetPreimportScheduler::BuildPlan(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    const AssetPreimportReason reason) const
{
    return BuildPlan(databaseRoots, {reason, {}});
}

AssetPreimportPlan AssetPreimportScheduler::BuildPlan(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    const AssetPreimportRequest& request) const
{
    AssetPreimportPlan plan;
    if (!request.forceRebuildAll && request.startupCacheValidatedManifestFreshness)
        return plan;
    const auto paths = request.forceRebuildAll ? std::span<const std::filesystem::path>{} : std::span(request.changedPaths);
    ChangedPathIndex changes(databaseRoots, paths);
    auto assets = request.candidateAssetPaths.empty() ? CollectPreimportableAssets(databaseRoots) : request.candidateAssetPaths;
    if (!request.forceRebuildAll && AssetDatabase::GetImportMode(databaseRoots) == AssetDatabase::ImportMode::OnDemand)
    {
        std::unordered_set<std::string> loaded;
        for (const auto& guid : NLS::Engine::PersistentManager::Acquire()->LoadedAssetGuids())
            loaded.insert(guid.ToString());
        std::erase_if(assets, [&](const auto& path)
                      { return !loaded.contains(AssetDatabase::AssetPathToGUID(path, databaseRoots)); });
    }
    SortPreimportableAssetPaths(assets);
    assets.erase(std::unique(assets.begin(), assets.end()), assets.end());
    for (const auto& assetPath : assets)
    {
        if (!IsPreimportableAsset(assetPath))
            continue;
        if (NLS::Editor::AssetDatabase::IsReadOnlyAssetPath(assetPath, databaseRoots))
            continue;

        if (request.reason == AssetPreimportReason::FileWatcherChanged &&
            AssetImporterFacade::IsReimportInProgress(assetPath))
        {
            continue;
        }

        if (!changes.MatchesAsset(assetPath))
        {
            const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(assetPath, databaseRoots);
            if (!manifest.has_value() || !changes.MatchesManifest(assetPath, *manifest))
            {
                continue;
            }
        }

        const bool artifactManifestCurrent = request.forceRebuildAll ? false : NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(assetPath, request.startupCacheValidatedArtifactPayloads, databaseRoots);
        if (!request.forceRebuildAll &&
            request.startupCacheValidatedArtifactPayloads &&
            artifactManifestCurrent)
            continue;
        if (!request.forceRebuildAll && IsWarmPreimportableAsset(databaseRoots, assetPath, artifactManifestCurrent))
        {
            continue;
        }

        plan.assetPaths.push_back(assetPath);
    }
    return plan;
}

bool AssetPreimportScheduler::Run(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    ImportProgressTracker& progressTracker)
{
    return Run(databaseRoots, progressTracker, AssetPreimportReason::EditorStartup);
}

bool AssetPreimportScheduler::Run(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    ImportProgressTracker& progressTracker,
    const AssetPreimportReason reason)
{
    return Run(databaseRoots, progressTracker, {reason, {}});
}

bool AssetPreimportScheduler::Run(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    ImportProgressTracker& progressTracker,
    const AssetPreimportRequest& request)
{
    auto attemptRequest = request;
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        const auto paths = ChangedPrefabSources(databaseRoots, attemptRequest);
        const bool refreshed = paths.empty() ? AssetDatabase::Refresh(databaseRoots) : AssetDatabase::RefreshKnownSourceAssets(paths, databaseRoots);
        if (!refreshed)
            return false;
        const auto plan = paths.empty() ? BuildPlan(databaseRoots, attemptRequest) : PlanChangedPrefabs(*this, databaseRoots, attemptRequest, paths);
        if (ImportCurrentPlan(databaseRoots, progressTracker, attemptRequest, plan))
            return true;

        bool retryable = false;
        for (const auto& diagnostic : NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots))
        {
            if (diagnostic.severity != NLS::Core::AssetDiagnosticSeverity::Error)
                continue;
            if (diagnostic.code != "assetdatabase-artifactdb-conflict" &&
                diagnostic.code != "assetdatabase-import-stale" &&
                diagnostic.code != "assetdatabase-import-snapshot-changed")
                return false;
            retryable = true;
        }
        if (!retryable || attempt != 0)
            return false;
        attemptRequest.startupCacheValidatedArtifactPayloads = false;
        attemptRequest.startupCacheValidatedManifestFreshness = false;
    }
    return false;
}

bool AssetPreimportScheduler::RunAlreadyPlanned(
    std::span<const NLS::Editor::EditorAssetRoot> databaseRoots,
    ImportProgressTracker& progressTracker,
    const AssetPreimportRequest& request,
    const AssetPreimportPlan& plan)
{
    if ((ShouldForcePreimport(request.reason) || request.forceRebuildAll) && !AssetDatabase::Refresh(databaseRoots))
        return false;
    return ImportCurrentPlan(databaseRoots, progressTracker, request, plan);
}

bool AssetPreimportScheduler::ShouldRunForReason(const AssetPreimportReason reason) const
{
    switch (reason)
    {
    case AssetPreimportReason::EditorStartup:
    case AssetPreimportReason::FileWatcherChanged:
    case AssetPreimportReason::AssetCopiedOrMoved:
        return true;
    default:
        return false;
    }
}
}
