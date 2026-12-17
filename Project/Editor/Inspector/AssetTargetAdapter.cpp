#include "Inspector/AssetTargetAdapter.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "Inspector/AssetImporterEditing.h"
#include "Inspector/ImporterDraftStore.h"

#include <algorithm>
#include <any>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <Assets/AssetImporterFacade.h>
#include <Assets/AssetImporterSettings.h>
#include <Assets/AssetMeta.h>
#include "Assets/AssetImporterRegistry.h"
#include "Assets/ImporterConfigCodec.h"
#include "Assets/ImporterConfigSettings.h"
#include "Project/Editor/Assets/DistanceFieldBuildService.h"
#include "Panels/AssetBrowser.h"
#include <Components/Component.h>
#include <Math/Vector2.h>
#include <Math/Vector3.h>
#include <Math/Vector4.h>
#include <Rendering/Resources/Loaders/MaterialLoader.h>
#include <Rendering/Resources/Material.h>
#include <Rendering/Resources/Shader.h>
#include <Rendering/Resources/Texture2D.h>
#include <ServiceLocator.h>
#include <Reflection/Enum.h>
#include "Debug/Logger.h"

#include "Core/Context.h"
#include "Core/EditorActions.h"
#include "Inspector/InspectorUndo.h"
#include "Inspector/PropertyTypeTraits.h"
#include "Inspector/ModelImporterSupport.h"
#include "Profiling/Profiler.h"
#include "Serialization/ImporterDraftSerializedBackend.h"
#include "Panels/AssetView.h"
#include "Undo/EditorUndoMutationContext.h"
#include "Undo/EditorUndoService.h"
#include "Materials/MaterialEditingService.h"

namespace
{
std::string LowerAscii(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](const unsigned char character)
    {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}
}

namespace NLS::Editor
{
namespace
{
struct ImporterDraft
{
    // Persisted key=value map. This remains the Apply/Undo/import-facing shape,
    // and unknown extension keys survive round trips here.
    std::map<std::string, std::string> settings;
    // Reflected configuration decoded from settings. Sole source of field
    // types, C++ defaults and Inspector presentation metadata.
    meta::Type configType;
    // Stable identity of the asset in AssetImporterRegistry. The registry is the single owner of
    // the live importer instance AND the only place the reflected configuration lives. The draft
    // deliberately keeps no copy: importers are plain value types, so a Variant copy would own
    // a detached duplicate and edits would never reach the live instance.
    std::string importerKey;
    bool initialized = false;
    bool dirty = false;
    bool available = false;
    bool reimportQueued = false;
    // Reimport operation token. Asynchronous completions compare it to reject
    // stale work; it is unrelated to Inspector structure/value revisions.
    uint64_t revision = 0u;
    // structureRevision changes only when the reflected field layout changes.
    // valueRevision changes on every value edit so draws refresh without
    // rebuilding the TypeTree or the property projection.
    uint64_t structureRevision = 0u;
    uint64_t valueRevision = 0u;
    uint64_t cachedSchema = 0u;
    uint64_t schemaValueRevision = 0u;
    uint64_t schemaDraftRevision = 0u;
    // On-disk .meta fingerprint observed when the draft was loaded. An external
    // change with local edits must not silently overwrite the draft.
    std::string persistedFingerprint;
    bool externallyModified = false;
    std::string lastError;
    // Diagnostics: report a failed initialization once per draft instead of once
    // per frame, because an unavailable draft is retried on every query.
    bool initializationFailureLogged = false;
};

using ReimportCompletion = std::function<void(bool, std::string)>;

std::mutex g_importerDraftMutex;
std::unordered_map<std::string, ImporterDraft> g_importerDrafts;
#if defined(NLS_ENABLE_TEST_HOOKS)
// The regular liveness check deliberately requires a real project asset. Unit
// tests can opt into an explicit in-memory target without manufacturing an
// Context (which would start graphics and filesystem services).
// Tests execute this fixture only on the test thread; production never reads
// this set.
std::unordered_set<std::string> g_importerDraftTestTargets;
#endif

std::string NormalizeAssetRelativePath(std::string path)
{
    const auto separator = path.find('#');
    if (separator != std::string::npos)
        path.erase(separator);
    std::replace(path.begin(), path.end(), '\\', '/');
    while (!path.empty() && path.front() == '/')
        path.erase(path.begin());
    if (path == "Assets")
        return {};
    constexpr std::string_view prefix = "Assets/";
    if (path.rfind(prefix, 0u) == 0u)
        path.erase(0u, prefix.size());
    return path;
}

std::filesystem::path ResolveAssetSourcePath(const InspectorTargetHandle& handle)
{
    if (!NLS::Core::ServiceLocator::Contains<Context>())
        return {};

    const auto& context = NLS::Core::ServiceLocator::Get<Context>();
    const auto relativePath = NormalizeAssetRelativePath(handle.resourcePath);
    if (relativePath.empty())
        return {};
    return (std::filesystem::path(context.projectAssetsPath) / relativePath).lexically_normal();
}

std::string ToEditorAssetPath(const InspectorTargetHandle& handle)
{
    const auto relativePath = NormalizeAssetRelativePath(handle.resourcePath);
    return relativePath.empty() ? std::string {} : "Assets/" + relativePath;
}

std::string DraftKey(const InspectorTargetHandle& handle)
{
    if (!handle.assetId.empty())
        return handle.assetId;
    return NormalizeAssetRelativePath(handle.resourcePath);
}

// Live reflected configuration for a draft. Importers are plain value types
// owned by AssetImporterRegistry, so there is exactly one copy and it lives in
// the registry; the draft must never cache a Variant copy of it.
meta::Variant* DraftConfig(ImporterDraft& draft)
{
    if (draft.importerKey.empty())
        return nullptr;
    return AssetImporterRegistry::Get().FindMutableValue(draft.importerKey);
}

const meta::Variant* DraftConfig(const ImporterDraft& draft)
{
    if (draft.importerKey.empty())
        return nullptr;
    return AssetImporterRegistry::Get().FindValue(draft.importerKey);
}

// Loads (or reloads) the reflected importer for `draft` from `settings` through
// the AssetImporterRegistry, which owns the live instance for this asset.
// draft.config becomes a non-owning view over that instance. `draft.importerKey`
// is the registry key, so every reader of the same asset edits the same object instead of a
// private copy.
bool LoadImporterInstance(
    ImporterDraft& draft,
    const std::string& assetKey,
    const std::map<std::string, std::string>& settings,
    std::string* error)
{
    auto& registry = AssetImporterRegistry::Get();
    std::string loadError;
    if (!registry.LoadSettings(assetKey, draft.configType, settings, &loadError))
    {
        if (error != nullptr)
            *error = loadError.empty()
                ? "The importer configuration type has no default constructor."
                : std::move(loadError);
        return false;
    }
    // The registry owns the concrete importer Variant; the draft borrows it so
    // field reads and writes address the live instance.
    const auto* value = registry.FindValue(assetKey);
    if (value == nullptr || !value->IsValid())
    {
        if (error != nullptr)
            *error = "The importer instance could not be created.";
        return false;
    }
    draft.importerKey = assetKey;
    return true;
}

[[nodiscard]] InspectorTargetHandle MakeDurableAssetUndoTarget(InspectorTargetHandle handle)
{
    // Asset undo resolves from its GUID/path. An Inspector handle's instance ID
    // is only a frame-local cache and must not cross an asynchronous operation.
    handle.instanceId = InstanceID_None;
    return handle;
}

std::optional<NLS::Core::AssetMeta> LoadImporterMeta(const InspectorTargetHandle& handle)
{
    auto sourcePath = ResolveAssetSourcePath(handle);
#if defined(NLS_ENABLE_TEST_HOOKS)
    if (g_importerDraftTestTargets.contains(DraftKey(handle)) && std::filesystem::path(handle.resourcePath).is_absolute())
        sourcePath = handle.resourcePath;
#endif
    if (sourcePath.empty())
        return std::nullopt;
    return NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(sourcePath));
}

bool IsModelImporterMeta(const NLS::Core::AssetMeta& meta)
{
    return meta.assetType == NLS::Core::AssetType::ModelScene;
}

// Stable content fingerprint of the persisted importer settings. Used to detect
// an external .meta rewrite without relying on file timestamps alone.
std::string MetaContentFingerprint(const std::map<std::string, std::string>& settings)
{
    std::string text;
    for (const auto& [key, value] : settings)
    {
        text += key;
        text.push_back('=');
        text += value;
        text.push_back('\n');
    }
    std::uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char character : text)
    {
        hash ^= character;
        hash *= 1099511628211ULL;
    }
    return std::to_string(hash);
}

// Keeps the draft map a *minimal override set*: refresh values only for keys the
// map already declares, and preserve unknown extension keys the codec cannot
// describe. Without this, EncodeImporterConfig(omitDefaults = false) would
// materialize every reflected field into the draft, so a key such as
// SPRITE_BORDER_LEFT would acquire a floating default spelling that the importer's
// integer parser rejects.
std::map<std::string, std::string> PreserveExistingKeys(
    const std::map<std::string, std::string>& original,
    std::map<std::string, std::string> refreshed)
{
    for (auto it = refreshed.begin(); it != refreshed.end();)
    {
        if (original.contains(it->first))
            ++it;
        else
            it = refreshed.erase(it);
    }
    // Unknown extension keys must survive even though the codec never re-emits
    // them: they are not reflected fields, so encoding cannot describe them.
    for (const auto& [key, value] : original)
        if (!refreshed.contains(key))
            refreshed[key] = value;
    return refreshed;
}

void AssignDraftConfig(
    ImporterDraft& draft,
    const std::map<std::string, std::string>& settings,
    const std::optional<std::string>& persistedFingerprint = std::nullopt)
{
    draft.settings = settings;
    std::string loadError;
    if (!LoadImporterInstance(draft, draft.importerKey, settings, &loadError) &&
        !loadError.empty())
        draft.lastError = std::move(loadError);
    // Refresh only keys the map already describes. EncodeImporterConfig with
    // omitDefaults = false would otherwise invent keys for every reflected
    // field, writing C++ defaults into .meta and feeding integer-only consumers
    // (for example SPRITE_BORDER_LEFT) a floating spelling they reject.
    std::map<std::string, std::string> materialized = settings;
    std::string encodeError;
    if (const auto* config = DraftConfig(draft);
        config != nullptr &&
        EncodeImporterConfig(draft.configType, *config, materialized, &encodeError, false))
        draft.settings = PreserveExistingKeys(settings, materialized);
    draft.externallyModified = false;
    if (persistedFingerprint.has_value())
        draft.persistedFingerprint = *persistedFingerprint;
    ++draft.valueRevision;
}

// Applies a persisted settings map to an existing draft and rebuilds the
// reflected configuration from it. Unknown keys stay untouched, and structural
// metadata is preserved so only values change.
void ApplyDraftSettings(
    ImporterDraft& draft,
    std::map<std::string, std::string> settings,
    const NLS::Core::AssetMeta& meta)
{
    // Model assets have importer-owned defaults (texture remaps, LOD presets)
    // produced by the pipeline rather than the schema. Materialize them first
    // so the reflected decode sees the same effective values the importer reads.
    if (IsModelImporterMeta(meta))
    {
        auto normalizedMeta = meta;
        normalizedMeta.settings = settings;
        StoreModelLODInspectorSettings(normalizedMeta.settings,
            BuildModelLODInspectorView(normalizedMeta.settings));
        StoreModelTextureResolutionSettings(normalizedMeta,
            LoadModelTextureResolutionSettings(normalizedMeta));
        settings = std::move(normalizedMeta.settings);
    }
    else if (meta.assetType == NLS::Core::AssetType::Texture)
    {
        const auto spriteId = settings.find("SPRITE_ID");
        if (spriteId == settings.end())
            settings["SPRITE_ID"] =
                NLS::Guid::NewDeterministic(meta.id.ToString() + ":sprite:single").ToString();
    }

    draft.settings = std::move(settings);
    std::string loadError;
    if (!LoadImporterInstance(draft, draft.importerKey, draft.settings, &loadError) &&
        !loadError.empty())
        draft.lastError = std::move(loadError);
    else
        draft.lastError.clear();
    // Refresh values for keys the map already declares. Newly encoded keys are
    // C++ defaults, and writing them into the draft would make .meta a
    // materialized copy instead of a minimal override set.
    const auto diskFingerprint = MetaContentFingerprint(meta.settings);
    std::map<std::string, std::string> materialized = draft.settings;
    std::string encodeError;
    if (const auto* config = DraftConfig(draft);
        config != nullptr &&
        EncodeImporterConfig(draft.configType, *config, materialized, &encodeError, false))
        draft.settings = PreserveExistingKeys(draft.settings, std::move(materialized));
    draft.persistedFingerprint = diskFingerprint;
    draft.externallyModified = false;
    ++draft.valueRevision;
}

ImporterDraft& EnsureImporterDraftLocked(const InspectorTargetHandle& handle)
{
    NLS_PROFILE_NAMED_SCOPE("AssetTargetAdapter::EnsureImporterDraft");
    auto& draft = g_importerDrafts[DraftKey(handle)];
    if (draft.initialized)
        return draft;

    // Never latch initialization on a transient failure. The .meta may be
    // absent for a frame (the asset is still importing, the file is being
    // rewritten, or Context is not provided yet during startup) and the
    // reflected importer type may not be registered yet while the editor
    // assemblies are still loading. Marking the draft initialized then would
    // leave the Inspector permanently empty for that asset, because every
    // later frame takes the fast path above. Retry on the next frame instead.
    draft.importerKey = DraftKey(handle);
    const auto reportInitializationFailure = [&draft, &handle](const char* reason)
    {
        draft.lastError = reason;
        if (draft.initializationFailureLogged)
            return;
        draft.initializationFailureLogged = true;
        NLS_LOG_WARNING(std::string("Importer draft could not initialize for '") +
            handle.resourcePath + "': " + reason);
    };
    const auto meta = LoadImporterMeta(handle);
    if (!meta.has_value())
    {
        reportInitializationFailure("the asset metadata is not available yet");
        return draft;
    }

    // Resolve the reflected configuration from the persisted importer id. The
    // C++ struct is the only source of defaults; .meta merely overrides them.
    draft.configType = ResolveImporterConfigType(
        ResolveImporterIdForAsset(meta->importerId, ResolveAssetSourcePath(handle), meta->assetType));
    if (!draft.configType.IsValid())
    {
        reportInitializationFailure("the importer configuration type is not registered yet");
        return draft;
    }

    draft.lastError.clear();
    draft.initialized = true;
    ApplyDraftSettings(draft, meta->settings, *meta);

    draft.structureRevision = 1u;
    if (draft.valueRevision == 0u)
        draft.valueRevision = 1u;
    draft.available = true;
    return draft;
}

bool IsImporterTargetAlive(const InspectorTargetHandle& handle)
{
#if defined(NLS_ENABLE_TEST_HOOKS)
    if (g_importerDraftTestTargets.contains(DraftKey(handle)))
        return true;
#endif
    return NLS::Core::FilesystemQuery::IsRegularFile(ResolveAssetSourcePath(handle)).value;
}

meta::Type ImporterSettingType(const std::string& name, const std::string& value)
{
    if (name == "DISTANCE_FIELD_RESOLUTION_SCALE") return NLS_TYPEOF(double);
    if (name == "DISTANCE_FIELD_TWO_SIDED") return NLS_TYPEOF(bool);
    const auto declared = GetImporterSettingType(name);
    if (declared.IsValid()) return declared;
    // Unknown keys fall back to a display-only string. They are never parsed
    // back into a typed setting because value spelling is not a type system.
    static_cast<void>(value);
    return NLS_TYPEOF(std::string);
}

NLS::Core::AssetMeta BuildImporterMetaForApply(
    const NLS::Core::AssetMeta& original,
    const std::map<std::string, std::string>& settings)
{
    auto updated = original;
    updated.settings = original.settings;
    const auto configType = ResolveImporterConfigType(
        ResolveImporterIdForAsset(original.importerId, {}, original.assetType));
    auto configInstance = MakeImporterConfigInstance(configType);
    if (configInstance.IsValid() &&
        DecodeImporterConfig(configType, settings, configInstance.view, nullptr))
    {
        std::map<std::string, std::string> encoded = original.settings;
        // Default omission drops only keys that a field value has returned to
        // its C++ default. Pre-existing keys are then re-merged so an unrelated
        // edit cannot change an existing .meta line (and therefore the
        // model-import fingerprint).
        EncodeImporterConfig(configType, configInstance.view, encoded, nullptr);
        for (const auto& [key, value] : original.settings)
            if (!encoded.contains(key))
                encoded[key] = value;
        updated.settings = std::move(encoded);
    }
    return updated;
}

NLS::Render::Material* ResolveMaterial(const InspectorTargetHandle& handle)
{
    if (!NLS::Core::ServiceLocator::Contains<Context>())
        return nullptr;

    auto& context = NLS::Core::ServiceLocator::Get<Context>();
    return context.materialManager[NormalizeAssetRelativePath(handle.resourcePath)];
}

NLS::Render::Material* FindRegisteredMaterial(const InspectorTargetHandle& handle)
{
    // Per-frame Inspector queries must never start a material load. The
    // serialized backend owns the one-time load; actions only operate on a
    // material that is already registered.
    if (!NLS::Core::ServiceLocator::Contains<Context>())
        return nullptr;

    auto& context = NLS::Core::ServiceLocator::Get<Context>();
    return context.materialManager.FindRegisteredMaterialByEquivalentArtifactPath(
        NormalizeAssetRelativePath(handle.resourcePath));
}

bool IsMaterialTargetAlive(const InspectorTargetHandle& handle)
{
    return FindRegisteredMaterial(handle) != nullptr;
}

void MarkMaterialUndoScopeSaved(const InspectorTargetHandle& handle)
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
        return;

    NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>()
        .MarkSaved(MakeInspectorUndoScope(handle));
}

void ResetMaterialUndoScopeAfterReload(const InspectorTargetHandle& handle)
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
        return;

    auto& undo = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
    const auto scope = MakeInspectorUndoScope(handle);
    undo.InvalidateScope(scope, NLS::Editor::UndoInvalidationReason::Reloaded);
    undo.MarkSaved(scope);
}

void ResetImporterUndoScopeAfterReimport(const InspectorTargetHandle& handle)
{
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
        return;

    auto& undo = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
    const auto scope = MakeInspectorUndoScope(handle);
    if (!scope.IsValid())
        return;

    // A manual reimport replaces generated data outside a command's before/
    // after snapshot. It must invalidate this durable asset scope, not the
    // currently selected Inspector target.
    undo.InvalidateScope(scope, NLS::Editor::UndoInvalidationReason::AssetReimported);
    undo.MarkSaved(scope);
}

std::filesystem::path ResolveMaterialFilePath(const InspectorTargetHandle& handle)
{
    return ResolveAssetSourcePath(handle);
}

uint64_t HashText(const std::string& value)
{
    return static_cast<uint64_t>(std::hash<std::string> {}(value));
}

bool QueueReimportAsset(
    const InspectorTargetHandle& handle,
    ReimportCompletion completion,
    std::string& error)
{
    const auto sourcePath = ResolveAssetSourcePath(handle);
    const auto editorAssetPath = ToEditorAssetPath(handle);
    if (sourcePath.empty() || editorAssetPath.empty())
    {
        error = "The asset path is no longer valid.";
        return false;
    }

    const auto importSynchronously = [&]()
    {
        if (!NLS::Core::ServiceLocator::Contains<Context>())
            return false;
        const auto projectRoot = std::filesystem::path(
            NLS::Core::ServiceLocator::Get<Context>().projectPath);
        NLS::Editor::AssetImporterFacade importer(
            NLS::Editor::MakeProjectEditorAssetRoots(projectRoot));
        return importer.SaveAndReimport(editorAssetPath);
    };

    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
    {
        bool imported = false;
        std::string completionError;
        try
        {
            imported = importSynchronously();
        }
        catch (const std::exception& exception)
        {
            completionError = std::string("Reimport failed: ") + exception.what();
        }
        catch (...)
        {
            completionError = "Reimport failed with an unknown error.";
        }
        if (!imported && completionError.empty())
            completionError = "Reimport failed. The importer settings draft is still available.";
        if (completion)
            completion(imported, completionError);
        // A synchronous importer failure was still dispatched to its
        // completion. Returning success here makes the caller use the same
        // Pending/completion state machine as the background path instead of
        // attempting a second rollback after the completion has run.
        return true;
    }

    // Context already owns the project root. projectAssetsPath ends in a
    // separator, so parent_path() on it still names Assets rather than its parent.
    const auto projectRoot = std::filesystem::path(EDITOR_EXEC(GetContext()).projectPath);
    if (projectRoot.empty())
    {
        error = "The project root is no longer available.";
        return false;
    }

    auto residentPrefabPreviewRegistry = EDITOR_EXEC(GetContext()).residentPrefabPreviewRegistry;
    const auto queued = EDITOR_EXEC(TrackBackgroundTask([
        projectRoot,
        editorAssetPath,
        residentPrefabPreviewRegistry = std::move(residentPrefabPreviewRegistry),
        completion]() mutable
    {
        bool imported = false;
        std::string completionError;
        try
        {
            NLS::Editor::AssetImporterFacade importer(
                NLS::Editor::MakeProjectEditorAssetRoots(projectRoot));
            importer.SetResidentPrefabPreviewRegistry(residentPrefabPreviewRegistry);
            // The task must not retain Context-owned objects (in particular
            // ImportProgressTracker) across frames. Inspector state already
            // exposes the pending operation; the durable command completion
            // is the authoritative progress boundary.
            imported = importer.SaveAndReimport(editorAssetPath);
            if (!imported)
                for (const auto& diagnostic : importer.GetDiagnostics())
                    if (diagnostic.severity == NLS::Core::AssetDiagnosticSeverity::Error)
                        completionError += diagnostic.code + ": " + diagnostic.message + "\n";
        }
        catch (const std::exception& exception)
        {
            completionError = std::string("Reimport failed: ") + exception.what();
        }
        catch (...)
        {
            completionError = "Reimport failed with an unknown error.";
        }
        if (!imported && completionError.empty())
            completionError = "Reimport failed. The importer settings draft is still available.";
        // EditorActions owns and drains tracked background work before it is
        // destroyed. Resolve it only at dispatch time so this task captures no
        // raw EditorActions/Context pointer.
        if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
        {
            NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().DelayAction([
                completion = std::move(completion),
                imported,
                completionError = std::move(completionError)]() mutable
            {
                if (completion)
                    completion(imported, std::move(completionError));
            });
        }
    }));
    if (!queued)
        error = "The editor background task queue is full; the importer draft was kept.";
    return queued;
}

void CompleteImporterReimport(
    const InspectorTargetHandle& handle,
    const uint64_t operationRevision,
    const std::optional<NLS::Core::AssetMeta>& rollbackMeta,
    const std::filesystem::path& rollbackMetaPath,
    const std::optional<std::map<std::string, std::string>>& appliedSettings,
    const bool imported,
    std::string error)
{
    // A delayed completion can arrive after a target was invalidated or after a
    // rejected queue attempt already cleared this operation. Do not let it
    // overwrite a newer draft.
    {
        std::lock_guard lock(g_importerDraftMutex);
        const auto found = g_importerDrafts.find(DraftKey(handle));
        if (found == g_importerDrafts.end() ||
            !found->second.reimportQueued ||
            found->second.revision != operationRevision)
        {
            return;
        }
    }

    bool rollbackSucceeded = true;
    if (!imported && rollbackMeta.has_value())
        rollbackSucceeded = rollbackMeta->Save(rollbackMetaPath);

    bool reimportSucceeded = false;
    {
        std::lock_guard lock(g_importerDraftMutex);
        const auto found = g_importerDrafts.find(DraftKey(handle));
        if (found == g_importerDrafts.end() ||
            !found->second.reimportQueued ||
            found->second.revision != operationRevision)
        {
            return;
        }

        auto& draft = found->second;
        draft.reimportQueued = false;
        ++draft.revision;
        if (appliedSettings.has_value())
        {
            draft.settings = *appliedSettings;
            AssignDraftConfig(draft, draft.settings);
            draft.dirty = !imported;
            draft.available = true;
        }

        if (imported)
        {
            draft.lastError.clear();
            reimportSucceeded = true;
        }
        else
        {
            if (error.empty())
                error = "Reimport failed. The importer settings draft is still available.";
            if (!rollbackSucceeded)
                error += " The original importer metadata could not be restored.";
            draft.lastError = std::move(error);
        }
    }

    if (reimportSucceeded)
        ResetImporterUndoScopeAfterReimport(handle);
}

struct ImporterApplyUndoState
{
    InspectorTargetHandle handle;
    NLS::Core::AssetMeta before;
    NLS::Core::AssetMeta after;
    // This is updated from disk after every successful import because an
    // importer may normalize its metadata while writing the artifact.
    NLS::Core::AssetMeta expectedCurrent;
    struct SourceFingerprint
    {
        uintmax_t size = 0u;
        std::filesystem::file_time_type writeTime {};

        [[nodiscard]] bool operator==(const SourceFingerprint& other) const noexcept
        {
            return size == other.size && writeTime == other.writeTime;
        }
    };
    std::optional<SourceFingerprint> sourceFingerprint;
    uint64_t operationGeneration = 0u;
    uint64_t activeOperationGeneration = 0u;
    NLS::Editor::UndoPendingToken activePendingToken = 0u;
    uint64_t activeDraftRevision = 0u;
    bool operationActive = false;
};

std::optional<ImporterApplyUndoState::SourceFingerprint> ReadImporterSourceFingerprint(
    const InspectorTargetHandle& handle)
{
    std::error_code error;
    const auto sourcePath = ResolveAssetSourcePath(handle);
    // The trailing `|| error` restates what `.value` already says for a failed query.
    if (sourcePath.empty() || !NLS::Core::FilesystemQuery::IsRegularFile(sourcePath).value)
        return std::nullopt;

    const auto size = std::filesystem::file_size(sourcePath, error);
    if (error)
        return std::nullopt;
    const auto writeTime = std::filesystem::last_write_time(sourcePath, error);
    if (error)
        return std::nullopt;
    return ImporterApplyUndoState::SourceFingerprint {size, writeTime};
}

void ClearImporterApplyOperation(
    const std::shared_ptr<ImporterApplyUndoState>& state,
    const uint64_t operationGeneration,
    const NLS::Editor::UndoPendingToken pendingToken,
    const uint64_t draftRevision)
{
    if (state == nullptr || state->activeOperationGeneration != operationGeneration ||
        state->activePendingToken != pendingToken || state->activeDraftRevision != draftRevision)
    {
        return;
    }
    state->operationActive = false;
    state->activePendingToken = 0u;
    state->activeDraftRevision = 0u;
}

bool IsImporterApplyOperationCurrent(
    const std::shared_ptr<ImporterApplyUndoState>& state,
    const uint64_t operationGeneration,
    const NLS::Editor::UndoPendingToken pendingToken,
    const uint64_t draftRevision)
{
    if (state == nullptr || !state->operationActive ||
        state->activeOperationGeneration != operationGeneration ||
        state->activePendingToken != pendingToken ||
        state->activeDraftRevision != draftRevision)
    {
        return false;
    }

    std::lock_guard lock(g_importerDraftMutex);
    const auto found = g_importerDrafts.find(DraftKey(state->handle));
    return found != g_importerDrafts.end() &&
        found->second.reimportQueued &&
        found->second.revision == draftRevision;
}

void AbandonInvalidatedImporterApplyOperation(
    const std::shared_ptr<ImporterApplyUndoState>& state,
    const uint64_t operationGeneration,
    const NLS::Editor::UndoPendingToken pendingToken,
    const uint64_t draftRevision)
{
    if (state == nullptr || state->activeOperationGeneration != operationGeneration ||
        state->activePendingToken != pendingToken || state->activeDraftRevision != draftRevision)
    {
        return;
    }

    // Scope invalidation wins over an old asynchronous import. Do not restore
    // a snapshot here: the asset may already have been reloaded or replaced by
    // a newer operation. Only release the transient draft lock.
    {
        std::lock_guard lock(g_importerDraftMutex);
        const auto found = g_importerDrafts.find(DraftKey(state->handle));
        if (found != g_importerDrafts.end() && found->second.reimportQueued &&
            found->second.revision == draftRevision)
        {
            auto& draft = found->second;
            draft.reimportQueued = false;
            ++draft.revision;
            draft.available = true;
            draft.dirty = false;
            draft.lastError = "The importer operation was invalidated before completion.";
        }
    }

    ClearImporterApplyOperation(state, operationGeneration, pendingToken, draftRevision);
}

void FinishImporterApplyDraftFailure(
    const std::shared_ptr<ImporterApplyUndoState>& state,
    const uint64_t operationGeneration,
    const NLS::Editor::UndoPendingToken pendingToken,
    const uint64_t draftRevision,
    const NLS::Editor::UndoDirection direction,
    const NLS::Core::AssetMeta& attempted,
    const NLS::Core::AssetMeta& restored,
    std::string error)
{
    if (state == nullptr || state->activeOperationGeneration != operationGeneration ||
        state->activePendingToken != pendingToken || state->activeDraftRevision != draftRevision)
    {
        return;
    }

    {
        std::lock_guard lock(g_importerDraftMutex);
        const auto found = g_importerDrafts.find(DraftKey(state->handle));
        if (found != g_importerDrafts.end() && found->second.reimportQueued &&
            found->second.revision == draftRevision)
        {
            auto& draft = found->second;
            draft.reimportQueued = false;
            ++draft.revision;
            draft.available = true;

            if (direction == NLS::Editor::UndoDirection::Redo)
            {
                // The command was not recorded (or Redo did not advance), so
                // keep the requested after-state as a retryable Inspector
                // draft.
                draft.settings = attempted.settings;
                AssignDraftConfig(draft, attempted.settings);
                draft.dirty = true;
            }
            else
            {
                // Undo failed and the history cursor remains on the
                // after-state. Do not present a second conflicting edit; leave
                // the restored committed state visible so the same Undo
                // operation can retry.
                draft.settings = restored.settings;
                AssignDraftConfig(draft, restored.settings);
                draft.dirty = false;
            }

            if (error.empty())
                error = "Reimport failed. The importer settings draft is still available.";
            draft.lastError = std::move(error);
        }
    }

    ClearImporterApplyOperation(state, operationGeneration, pendingToken, draftRevision);
}

void CompleteImporterApplyUndo(
    const std::shared_ptr<ImporterApplyUndoState>& state,
    const NLS::Editor::UndoExecutionContext& context,
    const uint64_t operationGeneration,
    const NLS::Editor::UndoPendingToken pendingToken,
    const uint64_t draftRevision,
    const NLS::Editor::UndoDirection direction,
    const NLS::Core::AssetMeta& attempted,
    const NLS::Core::AssetMeta& restored,
    const std::filesystem::path& metaPath,
    const bool imported,
    std::string error,
    NLS::Editor::UndoCompletion completion)
{
    // Reimport completes after the command's initial Apply scope has returned.
    // Establish the original mutation context and retain the service-owned
    // validity lease for every delayed metadata/draft mutation. Scope
    // invalidation closes the lease gate before it returns, so a stale worker
    // completion cannot overwrite a newly reloaded asset.
    const NLS::Editor::ScopedEditorUndoMutationContext mutationContext(context);
    auto mutationLease = context.TryAcquireOperationMutation();
    if (!mutationLease)
    {
        NLS_LOG_ERROR("Importer Apply completion invalidated: " + metaPath.generic_string());
        AbandonInvalidatedImporterApplyOperation(state, operationGeneration, pendingToken, draftRevision);
        if (completion)
        {
            completion(NLS::Editor::UndoCompletionResult::Failed(
                "The importer reimport completion was invalidated."));
        }
        return;
    }
    if (!IsImporterApplyOperationCurrent(state, operationGeneration, pendingToken, draftRevision))
    {
        NLS_LOG_ERROR("Importer Apply completion stale: " + metaPath.generic_string());
        ClearImporterApplyOperation(state, operationGeneration, pendingToken, draftRevision);
        mutationLease.Release();
        if (completion)
        {
            completion(NLS::Editor::UndoCompletionResult::Failed(
                "The importer reimport completion is stale."));
        }
        return;
    }

    bool completed = imported;
    bool rollbackSucceeded = true;
    std::optional<NLS::Core::AssetMeta> persisted;
    if (completed)
    {
        persisted = NLS::Core::AssetMeta::Load(metaPath);
        if (!persisted.has_value() || persisted->id != restored.id)
        {
            completed = false;
            error = "The reimport completed without valid importer metadata.";
        }
    }

    if (!completed)
    {
        // AssetImporterFacade restores the metadata it read immediately before
        // import. Restore the opposite command snapshot explicitly so a failed
        // initial Apply/Redo never leaves a half-committed meta file behind.
        if (!context.IsOperationCurrent())
        {
            mutationLease.Release();
            AbandonInvalidatedImporterApplyOperation(state, operationGeneration, pendingToken, draftRevision);
            if (completion)
            {
                completion(NLS::Editor::UndoCompletionResult::Failed(
                    "The importer reimport completion was invalidated."));
            }
            return;
        }
        rollbackSucceeded = restored.Save(metaPath);
        if (error.empty())
            error = "Reimport failed. The importer settings draft is still available.";
        NLS_LOG_ERROR("Importer Apply failed: " + metaPath.generic_string() + ": " + error);
        if (!rollbackSucceeded)
            error += " The previous importer metadata could not be restored.";

        FinishImporterApplyDraftFailure(
            state,
            operationGeneration,
            pendingToken,
            draftRevision,
            direction,
            attempted,
            restored,
            error);
        mutationLease.Release();
        if (completion)
            completion(NLS::Editor::UndoCompletionResult::Failed(std::move(error), !rollbackSucceeded));
        return;
    }

    bool superseded = false;
    {
        std::lock_guard lock(g_importerDraftMutex);
        const auto found = g_importerDrafts.find(DraftKey(state->handle));
        if (found == g_importerDrafts.end() || !found->second.reimportQueued ||
            found->second.revision != draftRevision || !state->operationActive ||
            state->activeOperationGeneration != operationGeneration ||
            state->activePendingToken != pendingToken)
        {
            superseded = true;
        }
        else
        {
            auto& draft = found->second;
            draft.reimportQueued = false;
            ++draft.revision;
            draft.available = true;
            draft.settings = persisted->settings;
            AssignDraftConfig(draft, persisted->settings);
            draft.dirty = false;
            draft.lastError.clear();

            if (direction == NLS::Editor::UndoDirection::Redo)
                state->after = *persisted;
            else
                state->before = *persisted;
            state->expectedCurrent = *persisted;
            ClearImporterApplyOperation(state, operationGeneration, pendingToken, draftRevision);
        }
    }

    if (superseded)
    {
        ClearImporterApplyOperation(state, operationGeneration, pendingToken, draftRevision);
        mutationLease.Release();
        if (completion)
        {
            completion(NLS::Editor::UndoCompletionResult::Failed(
                "The importer reimport completion was superseded."));
        }
        return;
    }

    mutationLease.Release();
    if (completion)
        completion(NLS::Editor::UndoCompletionResult::Succeeded());
}

class ImporterApplyUndoCommand final : public NLS::Editor::IEditorUndoCommand
{
public:
    ImporterApplyUndoCommand(
        NLS::Editor::UndoCommandInfo info,
        InspectorTargetHandle handle,
        NLS::Core::AssetMeta before,
        NLS::Core::AssetMeta after)
        : m_info(std::move(info))
        , m_state(std::make_shared<ImporterApplyUndoState>())
    {
        m_state->handle = MakeDurableAssetUndoTarget(std::move(handle));
        m_state->before = std::move(before);
        m_state->after = std::move(after);
        // Establish the durable initial pre-Apply snapshot here. Successful
        // import completions replace it with the importer-normalized version.
        m_state->expectedCurrent = m_state->before;
        m_state->sourceFingerprint = ReadImporterSourceFingerprint(m_state->handle);
    }

    [[nodiscard]] NLS::Editor::UndoCommandInfo GetInfo() const override
    {
        return m_info;
    }

    [[nodiscard]] bool MayCompleteAsynchronously() const override
    {
        return true;
    }

    [[nodiscard]] NLS::Editor::UndoValidationResult Validate(
        NLS::Editor::UndoDirection,
        const NLS::Editor::UndoExecutionContext&) const override
    {
        if (m_state == nullptr || m_state->operationActive)
        {
            return NLS::Editor::UndoValidationResult::Conflict(
                "The importer command is already reimporting this asset.");
        }
        if (!IsImporterTargetAlive(m_state->handle))
        {
            return NLS::Editor::UndoValidationResult::Stale(
                "The importer source asset no longer exists.");
        }

        const auto sourceFingerprint = ReadImporterSourceFingerprint(m_state->handle);
        if (!m_state->sourceFingerprint.has_value() || !sourceFingerprint.has_value() ||
            *sourceFingerprint != *m_state->sourceFingerprint)
        {
            return NLS::Editor::UndoValidationResult::Conflict(
                "The source asset changed outside the Undo timeline.");
        }

        const auto current = LoadImporterMeta(m_state->handle);
        if (!current.has_value() || current->id != m_state->before.id)
        {
            return NLS::Editor::UndoValidationResult::Stale(
                "The importer metadata now belongs to a different asset.");
        }
        if (*current != m_state->expectedCurrent)
        {
            return NLS::Editor::UndoValidationResult::Conflict(
                "The importer metadata changed outside the Undo timeline.");
        }

        std::lock_guard lock(g_importerDraftMutex);
        const auto& draft = EnsureImporterDraftLocked(m_state->handle);
        const auto editorAssetPath = ToEditorAssetPath(m_state->handle);
        if (draft.reimportQueued ||
            (!editorAssetPath.empty() && NLS::Editor::AssetImporterFacade::IsReimportInProgress(editorAssetPath)))
        {
            return NLS::Editor::UndoValidationResult::Conflict(
                "The importer is already reimporting this asset.");
        }
        return NLS::Editor::UndoValidationResult::Ready();
    }

    NLS::Editor::UndoStartResult Apply(
        const NLS::Editor::UndoDirection direction,
        const NLS::Editor::UndoExecutionContext& context,
        NLS::Editor::UndoCompletion completion) override
    {
        const auto validation = Validate(direction, context);
        if (validation.state != NLS::Editor::UndoValidationState::Ready)
            return NLS::Editor::UndoStartResult::Failed(validation.message);

        auto attempted = direction == NLS::Editor::UndoDirection::Redo
            ? m_state->after
            : m_state->before;
        const auto restored = m_state->expectedCurrent;
        const auto sourcePath = ResolveAssetSourcePath(m_state->handle);
        const auto metaPath = NLS::Core::GetAssetMetaPath(sourcePath);
        const auto editorAssetPath = ToEditorAssetPath(m_state->handle);
        bool distanceFieldsOnly = attempted.assetType == NLS::Core::AssetType::ModelScene &&
            NLS::Core::ComputeModelImportSettingsFingerprint(attempted) ==
                NLS::Core::ComputeModelImportSettingsFingerprint(restored) &&
            NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>();
        std::string distanceFieldSourceIdentity;
        if (distanceFieldsOnly)
        {
            const auto database = EDITOR_PANEL(NLS::Editor::AssetBrowser, "Asset Browser").GetAssetDatabaseSnapshot();
            const auto manifest = database ? NLS::Editor::AssetDatabase::GetPublishedManifest(*database, editorAssetPath, {}) : std::nullopt;
            distanceFieldsOnly = manifest && std::any_of(manifest->subAssets.begin(),manifest->subAssets.end(),
                [](const auto& artifact){return artifact.artifactType==NLS::Core::ArtifactType::Mesh;});
            if (distanceFieldsOnly)
            {
                distanceFieldSourceIdentity=NLS::Render::DistanceFieldSourceManifestIdentity(*manifest);
                if (!restored.settings.contains("NULLUS_IMPORTER_DIRTY"))
                    attempted.settings.erase("NULLUS_IMPORTER_DIRTY");
            }
        }
        const auto previousMetaStamp=NLS::Editor::DistanceFieldBuildService::MetadataStamp(metaPath);
        const auto distanceFieldResolution = attempted.settings.find("DISTANCE_FIELD_RESOLUTION_SCALE");
        NLS_LOG_INFO("Importer Apply: " + editorAssetPath + " distanceFieldResolution=" +
            (distanceFieldResolution == attempted.settings.end() ? std::string("inherit") : distanceFieldResolution->second));
        // Saving the draft wakes the file watcher before the background task
        // starts. Reserve the import through its completion so that watcher
        // work cannot import the intermediate metadata or invalidate this Undo.
        auto reimportGuard = std::make_shared<NLS::Editor::AssetImporterFacade::ScopedReimportInProgress>(editorAssetPath);
        if (sourcePath.empty() || !attempted.Save(metaPath))
        {
            constexpr std::string_view message = "The importer metadata could not be saved for reimport.";
            {
                std::lock_guard lock(g_importerDraftMutex);
                auto& draft = EnsureImporterDraftLocked(m_state->handle);
                draft.lastError = message;
            }
            return NLS::Editor::UndoStartResult::Failed(std::string(message));
        }

        if (distanceFieldsOnly)
        {
            NLS::Editor::DistanceFieldBuildRequest request;
            request.projectRoot=EDITOR_EXEC(GetContext()).projectPath;request.assetPath=editorAssetPath;
            request.previousMetaStamp=previousMetaStamp;request.sourceIdentityHint=std::move(distanceFieldSourceIdentity);
            if (!NLS::Editor::DistanceFieldBuildService::Queue(std::move(request)))
            {
                const bool rollbackSucceeded=restored.Save(metaPath);
                return NLS::Editor::UndoStartResult::Failed("The distance field build could not be queued.",!rollbackSucceeded);
            }
            // Settings commit immediately. Undo/Redo queues a new generation;
            // an older background build cannot publish over the restored recipe.
            m_state->expectedCurrent=attempted;
            {
                std::lock_guard lock(g_importerDraftMutex);
                auto& draft=EnsureImporterDraftLocked(m_state->handle);
                draft.settings=attempted.settings;draft.dirty=false;draft.available=true;
                AssignDraftConfig(draft, attempted.settings);
                draft.reimportQueued=false;draft.lastError.clear();++draft.revision;
            }
            return NLS::Editor::UndoStartResult::Completed();
        }

        uint64_t draftRevision = 0u;
        {
            std::lock_guard lock(g_importerDraftMutex);
            auto& draft = EnsureImporterDraftLocked(m_state->handle);
            if (draft.reimportQueued)
            {
                const bool rollbackSucceeded = restored.Save(metaPath);
                return NLS::Editor::UndoStartResult::Failed(
                    "The importer began reimporting before the Undo command could start.",
                    !rollbackSucceeded);
            }
            draft.reimportQueued = true;
            draft.lastError.clear();
            draftRevision = ++draft.revision;
        }

        const uint64_t operationGeneration = ++m_state->operationGeneration;
        m_state->activeOperationGeneration = operationGeneration;
        m_state->activePendingToken = context.pendingToken;
        m_state->activeDraftRevision = draftRevision;
        m_state->operationActive = true;

        std::string error;
        const auto queued = QueueReimportAsset(
            m_state->handle,
            [
                state = m_state,
                context,
                operationGeneration,
                pendingToken = context.pendingToken,
                draftRevision,
                direction,
                attempted,
                restored,
                metaPath,
                reimportGuard,
                completion = std::move(completion)
            ](const bool imported, std::string completionError) mutable
            {
                CompleteImporterApplyUndo(
                    state,
                    context,
                    operationGeneration,
                    pendingToken,
                    draftRevision,
                    direction,
                    attempted,
                    restored,
                    metaPath,
                    imported,
                    std::move(completionError),
                    std::move(completion));
            },
            error);
        if (queued)
            return NLS::Editor::UndoStartResult::Pending();

        const bool rollbackSucceeded = restored.Save(metaPath);
        FinishImporterApplyDraftFailure(
            m_state,
            operationGeneration,
            context.pendingToken,
            draftRevision,
            direction,
            attempted,
            restored,
            error);
        return NLS::Editor::UndoStartResult::Failed(
            error.empty() ? "The importer reimport could not be queued." : std::move(error),
            !rollbackSucceeded);
    }

    bool TryMergeFrom(const NLS::Editor::IEditorUndoCommand&) override
    {
        // Importing writes an artifact and is intentionally never time-merged.
        return false;
    }

private:
    NLS::Editor::UndoCommandInfo m_info;
    std::shared_ptr<ImporterApplyUndoState> m_state;
};
} // namespace

namespace ImporterDraftStreamDetail
{
using Snapshot = ImporterDraftSnapshot;

static std::optional<NLS::Core::AssetMeta> RefreshPersistedSettings(ImporterDraft& draft, const InspectorTargetHandle& handle)
{
    // Detect an external .meta rewrite without discarding local work. The
    // Inspector surfaces the conflict and Apply/Revert reconcile it explicitly.
    const auto meta = LoadImporterMeta(handle);
    if (meta.has_value())
    {
        const auto fingerprint = MetaContentFingerprint(meta->settings);
        if (draft.persistedFingerprint.empty())
            draft.persistedFingerprint = fingerprint;
        else if (fingerprint == draft.persistedFingerprint)
        {
            if (draft.externallyModified)
            {
                draft.externallyModified = false;
                ++draft.valueRevision;
            }
        }
        else
        {
            if (draft.dirty || draft.reimportQueued)
            {
                if (!draft.externallyModified)
                    ++draft.valueRevision;
                draft.externallyModified = true;
            }
            else
            {
                draft.settings = meta->settings;
                std::string loadError;
                if (!LoadImporterInstance(draft, draft.importerKey, draft.settings, &loadError) && !loadError.empty())
                    draft.lastError = std::move(loadError);
                draft.persistedFingerprint = fingerprint;
                draft.externallyModified = false;
                ++draft.valueRevision;
            }
        }
    }
    return meta;
}

ImporterDraftSnapshot Read(const InspectorTargetHandle& handle)
{
    std::lock_guard lock(g_importerDraftMutex);
    auto& draft = EnsureImporterDraftLocked(handle);
    if (!draft.available)
    {
        ImporterDraftSnapshot unavailable;
        unavailable.configType = draft.configType;
        unavailable.error = draft.lastError;
        return unavailable;
    }

    const auto meta = RefreshPersistedSettings(draft, handle);

    Snapshot snapshot;
    snapshot.settings = draft.settings;
    snapshot.configType = draft.configType;
    snapshot.config = DraftConfig(draft);
    snapshot.available = IsImporterTargetAlive(handle);
    snapshot.reimporting = draft.reimportQueued ||
        NLS::Editor::AssetImporterFacade::IsReimportInProgress(ToEditorAssetPath(handle));
    // The registry owns the live reflected configuration, so dirtiness is
    // "live instance values differ from what .meta persists".
    snapshot.dirty = draft.dirty;
    if (const auto* config = DraftConfig(draft);
        config != nullptr && draft.configType.IsValid())
    {
        const std::map<std::string, std::string> emptySettings;
        const auto& persistedSettings = meta ? meta->settings : emptySettings;
        auto persistedInstance = MakeImporterConfigInstance(draft.configType);
        if (persistedInstance.IsValid() &&
            DecodeImporterConfig(draft.configType, persistedSettings, persistedInstance.view, nullptr))
        {
            snapshot.dirty = !ImporterConfigEquals(
                draft.configType, *config, persistedInstance.view);
        }
    }
    snapshot.externallyModified = draft.externallyModified;
    snapshot.structureRevision = draft.structureRevision;
    snapshot.valueRevision = draft.valueRevision;
    snapshot.error = draft.lastError;
    return snapshot;
}

bool Write(const InspectorTargetHandle& handle, std::map<std::string, std::string> settings)
{
    if (!IsImporterTargetAlive(handle))
        return false;

    const auto meta = LoadImporterMeta(handle);
    std::map<std::string, std::string> persisted;
    bool hasPersistedSettings = false;
    if (meta.has_value())
    {
        ImporterDraft baseline;
        baseline.settings = meta->settings;
        if (IsModelImporterMeta(*meta))
        {
            auto normalizedMeta = *meta;
            normalizedMeta.settings = baseline.settings;
            StoreModelLODInspectorSettings(normalizedMeta.settings,
                BuildModelLODInspectorView(normalizedMeta.settings));
            StoreModelTextureResolutionSettings(normalizedMeta,
                LoadModelTextureResolutionSettings(normalizedMeta));
            baseline.settings = normalizedMeta.settings;
        }
        persisted = std::move(baseline.settings);
        hasPersistedSettings = true;
    }

    std::lock_guard lock(g_importerDraftMutex);
    auto& draft = EnsureImporterDraftLocked(handle);
    if (!draft.available || draft.reimportQueued ||
        NLS::Editor::AssetImporterFacade::IsReimportInProgress(ToEditorAssetPath(handle)))
    {
        return false;
    }
    if (draft.settings == settings)
        return true;

    // The reflected configuration instance is rebuilt from the new stream map
    // so both representations stay in lockstep. Unknown keys survive. Loading it
    // into the registry keeps the live importer object authoritative for this asset.
    std::string loadError;
    if (!LoadImporterInstance(draft, draft.importerKey, settings, &loadError))
    {
        draft.lastError = loadError.empty()
            ? "The importer configuration could not be decoded."
            : std::move(loadError);
        return false;
    }

    // dirty compares effective values: the stream carries the full value set
    // while .meta only stores overrides, so a byte comparison would always
    // report a change.
    bool dirty = !hasPersistedSettings;
    if (const auto* config = DraftConfig(draft); config != nullptr && hasPersistedSettings)
    {
        auto persistedConfig = MakeImporterConfigInstance(draft.configType);
        std::string persistedError;
        DecodeImporterConfig(draft.configType, persisted, persistedConfig.view, &persistedError);
        dirty = !ImporterConfigEquals(draft.configType, *config, persistedConfig.view);
    }

    draft.settings = std::move(settings);
    draft.dirty = dirty;
    draft.lastError.clear();
    ++draft.valueRevision;
    return true;
}

uint64_t SchemaSignature(const Snapshot& snapshot)
{
    constexpr uint64_t offset = 1469598103934665603ULL;
    constexpr uint64_t prime = 1099511628211ULL;
    uint64_t hash = offset;
    const auto append = [&hash](const std::string_view text)
    {
        for (const auto character : text)
        {
            hash ^= static_cast<uint8_t>(character);
            hash *= prime;
        }
    };
    // Structure only: the reflected field layout plus extension key names.
    // Values deliberately do not participate, so ordinary numeric edits never
    // rebuild the TypeTree.
    if (!snapshot.configType.IsValid())
        return 1u;
    append(snapshot.configType.GetName());
    for (const auto& field : snapshot.configType.GetFields())
    {
        append(field.GetName());
        append(field.GetType().GetName());
    }
    const auto known = EnumerateImporterConfigFields(snapshot.configType);
    for (const auto& [key, value] : snapshot.settings)
    {
        static_cast<void>(value);
        const auto reflected = std::any_of(known.begin(), known.end(), [&key](const auto& entry)
        {
            return std::find(entry.metaKeys.begin(), entry.metaKeys.end(), key) != entry.metaKeys.end();
        });
        if (!reflected)
            append(key);
    }
    return hash == 0u ? 1u : hash;
}

bool IsCompatible(const Snapshot& left, const Snapshot& right)
{
    if (!left.available || !right.available)
        return false;
    if (left.configType != right.configType)
        return false;
    return SchemaSignature(left) == SchemaSignature(right);
}

std::vector<std::string> ReflectedFieldNames(const meta::Type configType)
{
    std::vector<std::string> result;
    if (!configType.IsValid() || !configType.IsClass())
        return result;
    for (const auto& field : configType.GetFields())
        if (field.IsValid())
            result.push_back(field.GetName());
    return result;
}
} // namespace ImporterDraftStreamDetail

ImporterEditingState ReadImporterEditingState(const InspectorTargetHandle& target)
{
    if (target.kind != InspectorTargetKind::AssetImporter) return {};
    std::lock_guard lock(g_importerDraftMutex);
    auto& draft = EnsureImporterDraftLocked(target);
    ImporterEditingState state;
    // draft.settings is materialized from the registry-owned importer instance
    // on every load/edit, so it already reflects Native-backend writes. Re-encoding
    // here would re-emit reflected defaults (alphaThreshold = 0.5) into maps that
    // other tools validate as integer .meta spellings.
    state.settings = draft.settings;
    state.available = draft.available && IsImporterTargetAlive(target);
    state.dirty = draft.dirty;
    state.reimporting = draft.reimportQueued ||
        NLS::Editor::AssetImporterFacade::IsReimportInProgress(ToEditorAssetPath(target));
    state.revision = draft.revision;
    state.error = draft.lastError;
    return state;
}

namespace
{
class ImporterDraftEditCommand final : public IEditorUndoCommand
{
public:
    InspectorTargetHandle target;
    UndoCommandInfo info;
    std::map<std::string,std::string> before,after;
    UndoCommandInfo GetInfo() const override { return info; }
    UndoValidationResult Validate(UndoDirection direction,const UndoExecutionContext&) const override
    {
        const auto current = ReadImporterEditingState(target);
        if (!current.available) return UndoValidationResult::Stale("The importer asset was closed or removed.");
        if (const auto meta = LoadImporterMeta(target); meta && !target.assetId.empty() && meta->id.ToString() != target.assetId)
            return UndoValidationResult::Stale("The source path now belongs to another asset.");
        if (current.reimporting) return UndoValidationResult::Conflict("The asset is currently reimporting.");
        if (current.settings != (direction == UndoDirection::Undo ? after : before))
            return UndoValidationResult::Conflict("Importer settings changed outside this edit.");
        return UndoValidationResult::Ready();
    }
    UndoStartResult Apply(UndoDirection direction,const UndoExecutionContext& context,UndoCompletion) override
    {
        const auto checked = Validate(direction,context);
        if (checked.state != UndoValidationState::Ready) return UndoStartResult::Failed(checked.message);
        if (!ImporterDraftStreamDetail::Write(target,direction == UndoDirection::Undo ? before : after))
            return UndoStartResult::Failed("Importer settings could not be updated.");
        return UndoStartResult::Completed();
    }
    bool TryMergeFrom(const IEditorUndoCommand& value) override
    {
        const auto* next = dynamic_cast<const ImporterDraftEditCommand*>(&value);
        if (!next || target != next->target || info.scopes != next->info.scopes || after != next->before) return false;
        after = next->after; UpdateSize(); return true;
    }
    void UpdateSize()
    {
        info.estimatedBytes = sizeof(*this);
        for (const auto* values : {&before,&after})
            for (const auto& [key,value] : *values) info.estimatedBytes += key.size()+value.size();
    }
};
}

bool EditImporterSettings(EditorUndoService& undo,const InspectorTargetHandle& target,
    const std::map<std::string,std::string>& expected,std::map<std::string,std::string> replacement,
    std::string label,std::string mergeKey,std::string& error)
{
    const auto current = ReadImporterEditingState(target);
    if (!current.available || current.reimporting || current.settings != expected)
    { error = "The importer draft is unavailable, reimporting, or changed before this edit."; return false; }
    if (expected == replacement) { error.clear(); return true; }
    auto command = std::make_unique<ImporterDraftEditCommand>();
    command->target = MakeDurableAssetUndoTarget(target); command->before = expected; command->after = std::move(replacement);
    command->info = BuildInspectorUndoCommandInfo(std::move(label),{command->target},PropertyPath("Importer.Settings"));
    command->info.sourceModule = "Sprite"; command->info.mergeKey = std::move(mergeKey);
    command->info.allowMerge = !command->info.mergeKey.empty(); command->UpdateSize();
    const auto result = undo.Execute(std::move(command)); error = result.message;
    return result.Succeeded();
}

bool ApplyImporterEditingState(const InspectorTargetHandle& target,std::string& error)
{
    InspectorTargetSet targets; targets.targets = {MakeDurableAssetUndoTarget(target)};
    return AssetTargetAdapter{}.ExecuteAction(targets,InspectorTargetActionKind::Apply,error);
}
bool RevertImporterEditingState(const InspectorTargetHandle& target,std::string& error)
{
    InspectorTargetSet targets; targets.targets = {MakeDurableAssetUndoTarget(target)};
    return AssetTargetAdapter{}.ExecuteAction(targets,InspectorTargetActionKind::Revert,error);
}

bool AssetTargetAdapter::CanBuild(const InspectorTargetSet& targets) const
{
    const auto* target = targets.Primary();
    return target != nullptr &&
        (target->kind == InspectorTargetKind::AssetImporter || target->kind == InspectorTargetKind::Material);
}

uint64_t AssetTargetAdapter::GetStructureVersion(const InspectorTargetSet& targets) const
{
    NLS_PROFILE_NAMED_SCOPE("AssetTargetAdapter::GetStructureVersion");
    const auto* target = targets.Primary();
    if (target == nullptr)
        return 0u;

    uint64_t version = HashText(target->resourcePath) ^ (static_cast<uint64_t>(target->kind) << 56u);
    if (target->kind == InspectorTargetKind::Material)
    {
        if (auto* material = FindRegisteredMaterial(*target))
        {
            version ^= reinterpret_cast<uintptr_t>(material);
            for (const auto& [name, value] : material->GetUniformsData())
            {
                version ^= HashText(name);
                version ^= static_cast<uint64_t>(value.type().hash_code());
            }
        }
        return version;
    }

    std::error_code error;
    const auto sourcePath = ResolveAssetSourcePath(*target);
    const auto metaPath = NLS::Core::GetAssetMetaPath(sourcePath);
    if (NLS::Core::FilesystemQuery::Exists(metaPath).value)
    {
        version ^= static_cast<uint64_t>(std::filesystem::file_size(metaPath, error));
        error.clear();
        version ^= static_cast<uint64_t>(std::filesystem::last_write_time(metaPath, error).time_since_epoch().count());
    }
    {
        // Only structural changes rebuild the property projection. Value edits
        // bump valueRevision, which the SerializedObject data generation
        // already covers, so typing in a numeric field never recreates the tree.
        std::lock_guard lock(g_importerDraftMutex);
        version ^= EnsureImporterDraftLocked(*target).structureRevision;
    }
    return version;
}

InspectorPresentation AssetTargetAdapter::BuildPresentation(
    const InspectorTargetSet& targets,
    const InspectorBuildContext& context) const
{
    NLS_PROFILE_NAMED_SCOPE("AssetTargetAdapter::BuildPresentation");
    InspectorPresentation presentation;
    auto& tree = presentation;
    tree.targets = targets;
    tree.structureVersion = GetStructureVersion(targets);
    const auto* target = targets.Primary();
    if (target == nullptr)
        return tree;

    // Asset presentation is UI-only. All material and importer
    // values are read and committed through their byte-stream backends.

    PropertyNode root;
    root.path = PropertyPath(target->kind == InspectorTargetKind::Material ? "Material" : "Importer");
    root.displayName = std::filesystem::path(NormalizeAssetRelativePath(target->resourcePath)).filename().string();
    root.kind = InspectorPropertyKind::Struct;
    root.target = *target;
    root.structuralVersion = tree.structureVersion;
    SetPropertyNodeTargets(root, tree.targets.targets);

    // All fields now come from InspectorProjectionBuilder and the canonical
    // byte-stream SerializedObject. Target adapters retain only chrome and
    // target actions; the old field construction below is retired and kept
    // unreachable temporarily until its asset-specific helper cleanup lands.
    if (root.displayName.empty())
        root.displayName = target->kind == InspectorTargetKind::Material ? "Material" : "Importer";
    tree.roots.push_back(std::move(root));
    return tree;

}

std::vector<InspectorTargetAction> AssetTargetAdapter::GetActions(const InspectorTargetSet& targets) const
{
    NLS_PROFILE_NAMED_SCOPE("AssetTargetAdapter::GetActions");
    const auto* target = targets.Primary();
    if (target == nullptr)
        return {};

    if (target->kind == InspectorTargetKind::Material)
    {
        const bool alive = IsMaterialTargetAlive(*target);
        return {
            {InspectorTargetActionKind::Save, "Save", "Write the current material parameters to disk.", alive, true},
            {InspectorTargetActionKind::Apply, "Apply to Scene", "Publish the compiled material version to the scene.", alive, false},
            {InspectorTargetActionKind::Reload, "Reload", "Discard unsaved material changes and reload the file.", alive, false},
            {InspectorTargetActionKind::Preview, "Preview", "Open the live material preview.", alive, false}
        };
    }

    std::lock_guard lock(g_importerDraftMutex);
    const auto& draft = EnsureImporterDraftLocked(*target);
    const bool alive = draft.available && IsImporterTargetAlive(*target);
    const auto editorPath = ToEditorAssetPath(*target);
    const bool reimporting = draft.reimportQueued ||
        (!editorPath.empty() && NLS::Editor::AssetImporterFacade::IsReimportInProgress(editorPath));
    if (reimporting)
    {
        return {
            {InspectorTargetActionKind::Apply, "Apply", "Reimport is already in progress.", false, true},
            {InspectorTargetActionKind::Revert, "Revert", "Reimport is already in progress.", false, false},
            {InspectorTargetActionKind::Reimport, "Reimporting...", "The importer is reimporting this asset.", false, false}
        };
    }
    return {
        {InspectorTargetActionKind::Apply, "Apply", "Save the importer draft and reimport the asset.", alive && draft.dirty && !reimporting, true},
        {InspectorTargetActionKind::Revert, "Revert", "Discard unsaved importer changes.", alive && draft.dirty && !reimporting, false},
        {InspectorTargetActionKind::Reimport, "Reimport", "Reimport the current saved importer settings.", alive && !draft.dirty && !reimporting, false}
    };
}

bool AssetTargetAdapter::ExecuteAction(
    const InspectorTargetSet& targets,
    const InspectorTargetActionKind action,
    std::string& error) const
{
    const auto* target = targets.Primary();
    if (target == nullptr)
    {
        error = "There is no active Inspector target.";
        return false;
    }

    if (target->kind == InspectorTargetKind::Material)
    {
        if (NLS::Core::ServiceLocator::Contains<MaterialEditingService>())
        {
            auto& service=NLS::Core::ServiceLocator::Get<MaterialEditingService>();
            if (const auto session=service.OpenTarget(target->assetId,target->resourcePath,error))
            {
                switch(action)
                {
                case InspectorTargetActionKind::Save:
                    return service.Save(*session);
                case InspectorTargetActionKind::Apply:
                    return service.ApplyToScene(*session);
                case InspectorTargetActionKind::Reload:
                    if (!session->document.DiscardWorking()) {error=session->document.Error();return false;}
                    session->failedSource.clear();service.RequestPreview(*session);return true;
                case InspectorTargetActionKind::Preview:
                    if (session->preview)
                    {auto& view=EDITOR_PANEL(NLS::Editor::AssetView,"Asset View");view.SetOwnedMaterial(session->preview);view.Open();return true;}
                    error="The material preview is still compiling";return false;
                default: break;
                }
            }
        }
        auto* material = ResolveMaterial(*target);
        const auto filePath = ResolveMaterialFilePath(*target);
        if (material == nullptr || filePath.empty())
        {
            error = "The selected material is no longer available.";
            return false;
        }

        switch (action)
        {
        case InspectorTargetActionKind::Save:
            if (!NLS::Render::MaterialLoader::TrySave(*material, filePath.string()))
            {
                error = "The material could not be saved.";
                return false;
            }
            MarkMaterialUndoScopeSaved(*target);
            return true;
        case InspectorTargetActionKind::Reload:
            if (!NLS::Render::MaterialLoader::TryReload(*material, filePath.string()))
            {
                error = "The material could not be reloaded.";
                return false;
            }
            ResetMaterialUndoScopeAfterReload(*target);
            return true;
        case InspectorTargetActionKind::Preview:
        {
            auto& assetView = EDITOR_PANEL(NLS::Editor::AssetView, "Asset View");
            assetView.SetResource(material);
            assetView.Open();
            assetView.Focus();
            return true;
        }
        default:
            error = "That operation is not valid for a material.";
            return false;
        }
    }

    if (target->kind != InspectorTargetKind::AssetImporter)
    {
        error = "The selected target is not an asset importer.";
        return false;
    }

    if (action == InspectorTargetActionKind::Revert)
    {
        std::lock_guard lock(g_importerDraftMutex);
        auto& draft = EnsureImporterDraftLocked(*target);
        const auto editorAssetPath = ToEditorAssetPath(*target);
        if (draft.reimportQueued ||
            (!editorAssetPath.empty() && NLS::Editor::AssetImporterFacade::IsReimportInProgress(editorAssetPath)))
        {
            error = "Importer settings cannot be reverted while reimport is in progress.";
            return false;
        }
        const auto meta = LoadImporterMeta(*target);
        if (!meta.has_value())
        {
            error = "The importer metadata could not be reloaded.";
            return false;
        }
        draft.settings = meta->settings;
        // Revert re-reads the disk configuration through the reflected schema so
        // the displayed values and the persisted map cannot drift apart.
        std::string loadError;
        if (!LoadImporterInstance(draft, draft.importerKey, draft.settings, &loadError))
        {
            error = loadError.empty() ? "The importer configuration type is unavailable." : std::move(loadError);
            return false;
        }
        draft.available = true;
        draft.dirty = false;
        draft.externallyModified = false;
        draft.persistedFingerprint = MetaContentFingerprint(meta->settings);
        draft.lastError.clear();
        ++draft.valueRevision;
        return true;
    }

    if (action == InspectorTargetActionKind::Reimport)
    {
        const auto handle = MakeDurableAssetUndoTarget(*target);
        const auto editorAssetPath = ToEditorAssetPath(handle);
        uint64_t operationRevision = 0u;
        {
            std::lock_guard lock(g_importerDraftMutex);
            auto& draft = EnsureImporterDraftLocked(handle);
            if (!draft.available || !IsImporterTargetAlive(handle))
            {
                error = "The selected asset importer is no longer available.";
                return false;
            }
            if (draft.dirty)
            {
                error = "Apply or revert the importer draft before reimporting.";
                return false;
            }
            if (draft.reimportQueued ||
                (!editorAssetPath.empty() && NLS::Editor::AssetImporterFacade::IsReimportInProgress(editorAssetPath)))
            {
                error = "Reimport is already in progress.";
                return false;
            }
            draft.reimportQueued = true;
            draft.lastError.clear();
            operationRevision = ++draft.revision;
        }

        const ReimportCompletion completion = [handle, operationRevision](
            const bool imported,
            std::string completionError)
        {
            CompleteImporterReimport(
                handle,
                operationRevision,
                std::nullopt,
                {},
                std::nullopt,
                imported,
                std::move(completionError));
        };
        if (!QueueReimportAsset(handle, completion, error))
        {
            completion(false, error);
            return false;
        }
        return true;
    }

    if (action != InspectorTargetActionKind::Apply)
    {
        error = "That operation is not valid for an importer.";
        return false;
    }

    const auto handle = MakeDurableAssetUndoTarget(*target);
    NLS::Core::AssetMeta original;
    NLS_LOG_INFO("Importer Apply requested: " + handle.resourcePath);
    std::map<std::string, std::string> draftSettings;
    {
        std::lock_guard lock(g_importerDraftMutex);
        auto& draft = EnsureImporterDraftLocked(handle);
        const auto meta = LoadImporterMeta(handle);
        const auto editorAssetPath = ToEditorAssetPath(handle);
        if (!draft.available || !meta.has_value())
        {
            error = "There are no importer changes to apply.";
            NLS_LOG_ERROR("Importer Apply rejected: " + handle.resourcePath + ": " + error);
            return false;
        }
        // Apply writes the live importer's effective values, so read them straight from the
        // registry-owned instance.
        std::map<std::string, std::string> live = draft.settings;
        const auto* config = DraftConfig(draft);
        if (config != nullptr && draft.configType.IsValid())
            EncodeImporterConfig(draft.configType, *config, live, nullptr, false);
        draftSettings = std::move(live);
        if (!draft.dirty && config != nullptr)
        {
            // Dirtiness is derived from the instance vs .meta, so recompute it
            // here rather than trusting the staged draft flag.
            auto persistedInstance = MakeImporterConfigInstance(draft.configType);
            if (!persistedInstance.IsValid() ||
                !DecodeImporterConfig(draft.configType, meta->settings, persistedInstance.view, nullptr) ||
                ImporterConfigEquals(draft.configType, *config, persistedInstance.view))
            {
                error = "There are no importer changes to apply.";
                NLS_LOG_ERROR("Importer Apply rejected: " + handle.resourcePath + ": " + error);
                return false;
            }
        }
        if (draft.reimportQueued ||
            (!editorAssetPath.empty() && NLS::Editor::AssetImporterFacade::IsReimportInProgress(editorAssetPath)))
        {
            error = "Importer settings cannot be applied while reimport is in progress.";
            NLS_LOG_ERROR("Importer Apply rejected: " + handle.resourcePath + ": " + error);
            return false;
        }
        original = *meta;
    }

    auto updated = BuildImporterMetaForApply(original, draftSettings);
    if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
    {
        error = "The global Undo service is unavailable; importer settings were not applied.";
        return false;
    }

    auto info = BuildInspectorUndoCommandInfo(
        "Apply Importer Settings",
        {handle},
        PropertyPath("Importer.Settings"));
    info.affected.push_back(NLS::Core::GetAssetMetaPath(ResolveAssetSourcePath(handle)).generic_string());
    const auto scope = MakeInspectorUndoScope(handle);
    if (scope.IsValid())
        info.writeThroughScopes.push_back(scope);
    info.estimatedBytes = sizeof(ImporterApplyUndoCommand) +
        sizeof(NLS::Core::AssetMeta) * 2u;
    for (const auto& [key, value] : original.settings)
        info.estimatedBytes += key.size() + value.size();
    for (const auto& [key, value] : updated.settings)
        info.estimatedBytes += key.size() + value.size();

    auto command = std::make_unique<ImporterApplyUndoCommand>(
        std::move(info), handle, std::move(original), std::move(updated));
    const auto result = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>()
        .Execute(std::move(command));
    if (!result.Succeeded())
    {
        error = result.message.empty()
            ? "The importer settings could not be applied. The draft was kept."
            : result.message;
        NLS_LOG_ERROR("Importer Apply rejected: " + handle.resourcePath + ": " + error);
        return false;
    }

    // The command owns the asynchronous .meta write. Mark the draft clean now so
    // the Inspector stops reporting pending changes; Read() also recomputes
    // dirtiness from the instance vs the persisted map, so this only covers the
    // window while the write is still in flight.
    {
        std::lock_guard lock(g_importerDraftMutex);
        auto& draft = EnsureImporterDraftLocked(handle);
        draft.dirty = false;
        draft.settings = std::move(draftSettings);
        ++draft.valueRevision;
    }
    return true;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void TestHooks::NotifyAssetImporterReimportedForTesting(const InspectorTargetHandle& target)
{
    ResetImporterUndoScopeAfterReimport(target);
}

TestHooks::ImporterCompletionStateForTesting TestHooks::CompleteAssetImporterReimportForTesting(
    const InspectorTargetHandle& target,
    const uint64_t activeRevision,
    const uint64_t completionRevision,
    std::map<std::string, std::string> initialSettings,
    std::optional<std::map<std::string, std::string>> appliedSettings,
    const bool imported,
    std::string error)
{
    const auto durableTarget = MakeDurableAssetUndoTarget(target);
    {
        std::lock_guard lock(g_importerDraftMutex);
        auto& draft = EnsureImporterDraftLocked(durableTarget);
        draft.available = true;
        draft.dirty = false;
        draft.reimportQueued = true;
        draft.revision = activeRevision;
        draft.settings = std::move(initialSettings);
        std::string loadError;
        LoadImporterInstance(draft, draft.importerKey, draft.settings, &loadError);
        draft.lastError.clear();
    }

    CompleteImporterReimport(
        durableTarget,
        completionRevision,
        std::nullopt,
        {},
        std::move(appliedSettings),
        imported,
        std::move(error));

    TestHooks::ImporterCompletionStateForTesting result;
    {
        std::lock_guard lock(g_importerDraftMutex);
        const auto found = g_importerDrafts.find(DraftKey(durableTarget));
        if (found != g_importerDrafts.end())
        {
            const auto& draft = found->second;
            result.available = draft.available;
            result.dirty = draft.dirty;
            result.reimportQueued = draft.reimportQueued;
            result.revision = draft.revision;
            result.settings = draft.settings;
            result.lastError = draft.lastError;
            g_importerDrafts.erase(found);
        }
    }
    // The draft was dropped, so the registry-owned importer for it must not
    // outlive the test and leak into a later seed of the same asset.
    AssetImporterRegistry::Get().Release(DraftKey(durableTarget));
    return result;
}

void TestHooks::SeedImporterDraftForTesting(
    const InspectorTargetHandle& target,
    std::map<std::string, std::string> settings)
{
    const auto durableTarget = MakeDurableAssetUndoTarget(target);
    const auto key = DraftKey(durableTarget);
    g_importerDraftTestTargets.insert(key);
    std::lock_guard lock(g_importerDraftMutex);
    auto& draft = g_importerDrafts[key];
    // Tests seed raw settings; resolve a reflected configuration from the
    // asset path so the projection and byte stream exercise the production
    // schema path without requiring an imported .meta file.
    const auto inferredType = NLS::Core::InferAssetType(
        NormalizeAssetRelativePath(durableTarget.resourcePath));
    draft.configType = ResolveImporterConfigType(
        NLS::Core::InferImporterId(inferredType));
    draft.importerKey = key;
    draft.settings = std::move(settings);
    AssignDraftConfig(draft, draft.settings);
    draft.initialized = true;
    draft.dirty = false;
    draft.available = true;
    draft.reimportQueued = false;
    draft.revision = 1u;
    draft.structureRevision = 1u;
    draft.lastError.clear();
}

void TestHooks::ClearImporterDraftForTesting(const InspectorTargetHandle& target)
{
    const auto key = DraftKey(MakeDurableAssetUndoTarget(target));
    {
        std::lock_guard lock(g_importerDraftMutex);
        // Erase the draft first: its non-owning config view must be gone before
        // the registry destroys the instance it points at, otherwise a later
        // read of that draft would dereference freed memory.
        g_importerDrafts.erase(key);
    }
    AssetImporterRegistry::Get().Release(key);
    g_importerDraftTestTargets.erase(key);
}

std::map<std::string, std::string> TestHooks::BuildImporterSettingsForApplyForTesting(
    const NLS::Core::AssetMeta& original,
    const std::map<std::string, std::string>& draft)
{
    return BuildImporterMetaForApply(original, draft).settings;
}
#endif
} // namespace NLS::Editor

namespace NLS::Editor
{
namespace
{
using Engine::NativeSerializedStreamCodec;
using Engine::SerializedByteStream;
using Engine::SerializedNodeFlags;
using Engine::SerializedNodeKind;
using Engine::SerializedReferenceTable;
using Engine::SerializedTypeTree;
using Engine::SerializedTypeTreeNode;

bool IsLegalImporterFieldName(const std::string_view name)
{
    return !name.empty() && name.find_first_of(".[]") == std::string_view::npos && name != "Array";
}

uint64_t StableImporterFieldId(const std::string_view name)
{
    constexpr uint64_t offset = 1469598103934665603ULL;
    constexpr uint64_t prime = 1099511628211ULL;
    uint64_t hash = offset;
    constexpr std::string_view prefix = "Importer.Settings.";
    for (const auto character : prefix)
    {
        hash ^= static_cast<uint8_t>(character);
        hash *= prime;
    }
    for (const auto character : name)
    {
        hash ^= static_cast<uint8_t>(character);
        hash *= prime;
    }
    return hash == 0u ? 1u : hash;
}

// Decodes one reflected field from its stream slice back into the configuration
// instance. Uses the canonical codec so composite/array/enum layouts stay
// identical to the runtime serializer.
bool DecodeImporterFieldFrom(
    const meta::Field& field,
    const SerializedByteStream&,
    const Engine::SerializedByteCursor& cursor,
    const SerializedReferenceTable& references,
    meta::Variant& config,
    std::string& error)
{
    const auto type = field.GetType();
    const auto tree = NativeSerializedStreamCodec::BuildTypeTree(type, {"value", false});
    if (!tree || !tree->FindNode(tree->GetRoot()))
    {
        error = "Importer field schema is unavailable: " + field.GetName();
        return false;
    }
    std::vector<uint8_t> bytes(cursor.GetByteSize());
    if (!cursor.Read(bytes.data(), bytes.size()))
    {
        error = "Importer field is truncated: " + field.GetName();
        return false;
    }
    const auto decoded = NativeSerializedStreamCodec::DecodeVariant(
        bytes, *tree, type, references, &error, cursor.GetByteOffset());
    if (!decoded.has_value() || !decoded->IsValid())
        return false;
    // Unsigned configuration fields cannot represent a negative authoring value.
    // The importer historically clamped these to zero instead of wrapping around,
    // so preserve that behavior for any unsigned integral field.
    if (type.IsPrimitive() && !type.IsFloatingPoint() && type != NLS_TYPEOF(bool) && !type.IsSigned())
    {
        const auto signedValue = decoded->ToInt();
        if (signedValue < 0)
            return field.SetValue(config, meta::Variant(static_cast<uint32_t>(0u)));
    }
    return field.SetValue(config, *decoded);
}

// Encodes one reflected field into the stream payload at the given alignment
// origin so nested String/Array padding matches the canonical layout.
bool EncodeImporterFieldInto(
    const meta::Field& field,
    const meta::Variant& config,
    const size_t alignmentOrigin,
    SerializedReferenceTable& references,
    std::vector<uint8_t>& output,
    std::string& error)
{
    const auto type = field.GetType();
    const auto tree = NativeSerializedStreamCodec::BuildTypeTree(type, {field.GetName(), false});
    if (!tree)
    {
        error = "Importer field schema is unavailable: " + field.GetName();
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!NativeSerializedStreamCodec::EncodeVariant(
            field.GetValue(config), *tree, references, bytes, &error, alignmentOrigin))
        return false;
    output.insert(output.end(), bytes.begin(), bytes.end());
    return true;
}

// Reads an extension string node back into the persisted settings map.
bool DecodeImporterExtension(
    const Engine::SerializedByteCursor& cursor,
    std::string& value)
{
    uint32_t length = 0u;
    if (!cursor.Read(&length, sizeof(length)) ||
        length > cursor.GetByteSize() - sizeof(length))
        return false;
    value.assign(length, '\\0');
    return length == 0u || cursor.Read(value.data(), length, sizeof(length));
}

// Decodes the edited byte stream back into the persisted key=value map. Reflected
// fields are decoded through their C++ type and re-encoded with the historical
// .meta spelling; extension rows are read as raw strings.
bool DecodeImporterSettings(
    const SerializedByteStream& source,
    const meta::Type configType,
    std::map<std::string, std::string>& settings,
    std::string& error)
{
    const auto schema = source.GetSchema();
    if (schema == nullptr)
    {
        error = "Importer stream has no TypeTree.";
        return false;
    }
    const auto* settingsNode = schema->FindPath("Importer.Settings");
    if (settingsNode == nullptr)
    {
        error = "Importer stream has no settings root.";
        return false;
    }
    if (!configType.IsValid() || !configType.IsClass())
    {
        error = "The importer configuration type is unavailable.";
        return false;
    }

    auto configInstance = NLS::Editor::MakeImporterConfigInstance(configType);
    if (!configInstance.IsValid())
    {
        error = "The importer configuration type has no default constructor.";
        return false;
    }
    auto& config = configInstance.view;

    const auto stream = std::make_shared<SerializedByteStream>(source);
    const auto references = source.GetReferences() != nullptr
        ? *source.GetReferences() : SerializedReferenceTable {};
    for (auto child = schema->GetFirstChild(settingsNode->id); child != nullptr;
         child = schema->GetNextSibling(child->id))
    {
        const auto path = "Importer.Settings." + child->serializedName;
        const auto cursor = NativeSerializedStreamCodec::ResolveCursor(stream, path);
        if (!cursor.has_value())
        {
            error = "Importer stream property is truncated: " + child->serializedName;
            return false;
        }

        if (child->propertyPath.empty())
        {
            std::string value;
            if (!DecodeImporterExtension(*cursor, value))
            {
                error = "Importer extension setting is truncated: " + child->serializedName;
                return false;
            }
            settings[child->serializedName] = std::move(value);
            continue;
        }

        const auto field = configType.GetField(child->propertyPath);
        if (!field.IsValid())
        {
            error = "Importer field is missing from the reflected schema: " + child->propertyPath;
            return false;
        }
        if (!DecodeImporterFieldFrom(field, source, *cursor, references, config, error))
            return false;
    }

    // Materialize every effective reflected value into the draft map. The draft
    // reflects a value, not a minimal `.meta` override set; Apply later
    // re-encodes with default omission when writing the file.
    NLS::Editor::EncodeImporterConfig(configType, config, settings, &error, false);
    return error.empty();
}
} // namespace

std::shared_ptr<ImporterDraftSerializedBackend> ImporterDraftSerializedBackend::Create()
{
    return std::make_shared<ImporterDraftSerializedBackend>();
}

bool ImporterDraftSerializedBackend::Supports(const SerializedTargetSet& targets)
{
    if (targets.Empty() || targets.targets.front().kind != InspectorTargetKind::AssetImporter)
        return false;
    const auto first = ImporterDraftStreamDetail::Read(targets.targets.front());
    if (!first.available || first.reimporting)
        return false;
    return std::all_of(std::next(targets.targets.begin()), targets.targets.end(), [&first](const SerializedTargetHandle& target)
                       { return target.kind == InspectorTargetKind::AssetImporter && ImporterDraftStreamDetail::IsCompatible(first, ImporterDraftStreamDetail::Read(target)); });
}

Engine::TypeTreeResult ImporterDraftSerializedBackend::BuildTypeTree(
    const SerializedTargetSet& targets,
    const SerializedInspectorMode) const
{
    if (!Supports(targets))
        return {nullptr, "Importer drafts are unavailable, busy, or have incompatible schemas."};
    const auto snapshot = ImporterDraftStreamDetail::Read(targets.targets.front());
    const auto fail = [&targets](std::string message)
    {
        // The Inspector only shows "No editable properties" when the type tree
        // fails, so name the asset and the reason in the log instead of leaving
        // an empty panel without any trace.
        NLS_LOG_WARNING("Importer type tree failed for '" +
            targets.targets.front().resourcePath + "': " + message);
        return Engine::TypeTreeResult{nullptr, std::move(message)};
    };
    if (!snapshot.configType.IsValid())
        return fail("Importer configuration type is unavailable.");

    auto tree = std::make_shared<SerializedTypeTree>();
    SerializedTypeTreeNode root;
    root.serializedName = "Importer";
    root.typeName = snapshot.configType.GetName();
    root.displayName = snapshot.configType.GetName();
    root.kind = SerializedNodeKind::Generic;
    root.fixedByteSize = -1;
    const auto rootId = tree->AddNode(std::move(root));

    SerializedTypeTreeNode settings;
    settings.parent = rootId;
    // The "Settings" wrapper is kept so existing property paths and drawer
    // registrations (Importer.Settings.<key>) remain stable.
    settings.serializedName = "Settings";
    settings.typeName = "ImporterSettings";
    settings.kind = SerializedNodeKind::Generic;
    settings.fixedByteSize = -1;
    const auto settingsId = tree->AddNode(std::move(settings));

    Engine::SerializedNodeId previous = 0u;
    const auto appendChild = [&](SerializedTypeTreeNode node)
    {
        node.parent = settingsId;
        node.id = 0u;
        const auto id = tree->AddNode(std::move(node));
        if (previous == 0u)
            tree->GetNodes()[settingsId - 1u].firstChild = id;
        else
            tree->GetNodes()[previous - 1u].nextSibling = id;
        previous = id;
    };

    // 1. Reflected configuration fields. Types come from the C++ schema, not
    // from the string values in .meta.
    const auto knownKeys = std::vector<ImporterConfigFieldKey>(
        EnumerateImporterConfigFields(snapshot.configType));
    for (const auto& field : snapshot.configType.GetFields())
    {
        if (!field.IsValid())
            continue;
        const auto metaKeys = MetaKeysForFieldName(knownKeys, field.GetName());
        const auto nodeName = metaKeys.empty() ? field.GetName() : metaKeys.front();
        if (!IsLegalImporterFieldName(nodeName))
        {
            return fail("Importer field name cannot be represented by a serialized property path: " +
                nodeName);
        }

        const auto valueTree = NativeSerializedStreamCodec::BuildTypeTree(field.GetType(), {"value", false});
        if (!valueTree || !valueTree->FindNode(valueTree->GetRoot()))
            return fail("Importer field has no reflected serialization schema: " + field.GetName());

        SerializedTypeTreeNode node = *valueTree->FindNode(valueTree->GetRoot());
        node.serializedName = nodeName;
        node.fieldId = StableImporterFieldId(nodeName);
        node.propertyPath = field.GetName();
        node.ownerTypeName = "ImporterSettings";
        node.displayName = field.GetMeta().GetProperty<meta::DisplayName>() != nullptr
            ? field.GetMeta().GetProperty<meta::DisplayName>()->value
            : field.GetName();
        if (const auto* tooltip = field.GetMeta().GetProperty<meta::Tooltip>(); tooltip != nullptr)
            node.tooltip = tooltip->value;
        if (const auto* category = field.GetMeta().GetProperty<meta::Category>(); category != nullptr)
            node.category = category->value;
        node.advanced = field.GetMeta().HasTag("Advanced");
        if (const auto* displayName = field.GetMeta().GetProperty<meta::DisplayName>(); displayName != nullptr)
            node.displayName = displayName->value;
        appendChild(std::move(node));
    }

    // 2. Extension keys not described by the reflected schema. They stay
    // visible as read-only string fields so plugin or legacy settings are never
    // silently dropped.
    for (const auto& [key, value] : snapshot.settings)
    {
        static_cast<void>(value);
        const bool reflected = std::any_of(knownKeys.begin(), knownKeys.end(),
            [&key](const ImporterConfigFieldKey& entry)
            {
                return std::find(entry.metaKeys.begin(), entry.metaKeys.end(), key) != entry.metaKeys.end();
            });
        if (reflected || !IsLegalImporterFieldName(key))
            continue;
        SerializedTypeTreeNode extension;
        extension.serializedName = key;
        extension.typeName = "String";
        extension.kind = SerializedNodeKind::String;
        extension.fixedByteSize = -1;
        extension.numericKind = Engine::SerializedNumericKind::Unknown;
        extension.flags = SerializedNodeFlags::ReadOnly;
        extension.fieldId = StableImporterFieldId(key);
        extension.ownerTypeName = "ImporterSettings";
        extension.displayName = key;
        extension.tooltip = "Extension setting preserved from the original metadata file.";
        appendChild(std::move(extension));
    }

    tree->RebuildIndexes();
    return {std::move(tree), {}};
}

Engine::StreamResult ImporterDraftSerializedBackend::SerializeTarget(
    const SerializedTargetHandle& target,
    std::shared_ptr<const SerializedTypeTree> schema,
    SerializedReferenceTable& references) const
{
    const auto snapshot = ImporterDraftStreamDetail::Read(target);
    if (!snapshot.available || schema == nullptr || snapshot.config == nullptr)
        return {nullptr, "Importer draft is no longer available."};

    const auto* settings = schema->FindPath("Importer.Settings");
    if (settings == nullptr)
        return {nullptr, "Importer TypeTree has no settings root."};

    std::vector<uint8_t> bytes;
    std::string error;
    for (auto child = schema->GetFirstChild(settings->id); child != nullptr;
         child = schema->GetNextSibling(child->id))
    {
        if (!child->propertyPath.empty())
        {
            const auto field = snapshot.configType.GetField(child->propertyPath);
            if (!field.IsValid() || !EncodeImporterFieldInto(
                    field, *snapshot.config, bytes.size(), references, bytes, error))
            {
                return {nullptr, error.empty()
                    ? "Importer draft changed while its byte stream was being built."
                    : std::move(error)};
            }
            continue;
        }

        // Extension string node.
        const auto found = snapshot.settings.find(child->serializedName);
        if (child->kind != SerializedNodeKind::String || found == snapshot.settings.end())
            return {nullptr, "Importer extension setting changed during serialization."};
        if (found->second.size() > (std::numeric_limits<uint32_t>::max)())
            return {nullptr, "Importer extension setting exceeds the stream limit."};
        const auto origin = static_cast<uint32_t>(found->second.size());
        bytes.resize(bytes.size() + sizeof(origin));
        std::memcpy(bytes.data() + bytes.size() - sizeof(origin), &origin, sizeof(origin));
        bytes.insert(bytes.end(), found->second.begin(), found->second.end());
        bytes.resize((bytes.size() + 3u) & ~size_t {3u}, 0u);
    }

    auto stream = std::make_shared<SerializedByteStream>(std::move(schema));
    stream->SetBytes(std::move(bytes));
    stream->SetReferences(std::make_shared<SerializedReferenceTable>(references));
    return {std::move(stream), {}};
}

ValidationResult ImporterDraftSerializedBackend::ValidateAndNormalize(
    const SerializedTargetHandle& target,
    const std::span<const SerializedPropertyPath> modifiedPaths,
    SerializedByteStream& stream) const
{
    const auto snapshot = ImporterDraftStreamDetail::Read(target);
    if (!snapshot.available || snapshot.reimporting)
        return ValidationResult::Failure("Importer draft is no longer editable.");
    for (const auto& path : modifiedPaths)
    {
        const auto text = path.ToString();
        const auto* node = stream.GetSchema() != nullptr
            ? stream.GetSchema()->FindPath(text) : nullptr;
        if (text.rfind("Importer.Settings.", 0u) != 0u || node == nullptr)
            return ValidationResult::Failure("Importer property is no longer writable: " + text);
        // Extension values are information-preserving read-only rows.
        if (node->propertyPath.empty())
            return ValidationResult::Failure("Importer extension setting is read-only: " + text);
        if (!NativeSerializedStreamCodec::ResolveCursor(
                std::make_shared<SerializedByteStream>(stream), text).has_value())
            return ValidationResult::Failure("Importer property is no longer writable: " + text);
    }

    // Ensure every reflected value decodes before the edit is committed.
    std::map<std::string, std::string> decoded;
    std::string error;
    return DecodeImporterSettings(stream, snapshot.configType, decoded, error)
        ? ValidationResult::Success()
        : ValidationResult::Failure(error.empty() ? "Importer draft stream is invalid." : std::move(error));
}

ApplyResult ImporterDraftSerializedBackend::DeserializeTarget(
    const SerializedTargetHandle& target,
    const SerializedByteStream& stream,
    const UndoExecutionContext&) const
{
    const auto snapshot = ImporterDraftStreamDetail::Read(target);
    if (!snapshot.configType.IsValid())
        return ApplyResult::Failure("The importer configuration type is unavailable.");

    // Preserve every pre-existing key, then overwrite only the keys the decoded
    // reflected configuration describes.
    std::map<std::string, std::string> settings = snapshot.settings;
    std::string error;
    if (!DecodeImporterSettings(stream, snapshot.configType, settings, error))
        return ApplyResult::Failure(error.empty() ? "Importer draft stream is invalid." : std::move(error));
    return ImporterDraftStreamDetail::Write(target, std::move(settings))
        ? ApplyResult::Success()
        : ApplyResult::Failure("Importer draft could not be updated while reimport is in progress.");
}

SerializedVersionStamp ImporterDraftSerializedBackend::GetVersion(const SerializedTargetHandle& target) const
{
    std::lock_guard lock(g_importerDraftMutex);
    auto& draft = EnsureImporterDraftLocked(target);
    if (!draft.available || !draft.configType.IsValid() || !IsImporterTargetAlive(target))
        return {};

    (void)ImporterDraftStreamDetail::RefreshPersistedSettings(draft, target);
    if (!draft.cachedSchema || draft.schemaValueRevision != draft.valueRevision || draft.schemaDraftRevision != draft.revision)
    {
        ImporterDraftSnapshot layout;
        layout.configType = draft.configType;
        layout.settings = draft.settings;
        draft.cachedSchema = ImporterDraftStreamDetail::SchemaSignature(layout);
        draft.schemaValueRevision = draft.valueRevision;
        draft.schemaDraftRevision = draft.revision;
    }
    return {draft.valueRevision, draft.cachedSchema, draft.structureRevision};
}
} // namespace NLS::Editor
