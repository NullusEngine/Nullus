#include <Scripting/GameInputFrame.h>
#include "UI/EditorUiScale.h"
#include "Core/Filesystem/FileSystem.h"
#include <UI/Controls/GenericMenu.h>
#include <UI/Controls/Button.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/Label.h>
#include <Rendering/RHI/Core/RHIRenderSurfaceConvention.h>

#include "Rendering/DebugSceneRenderer.h"
#include "Rendering/GridRenderPass.h"
#include "Rendering/Assets/DistanceFieldArtifact.h"
#include "Rendering/PickingRenderPass.h"
#include "Rendering/SceneRendererFactory.h"
#include "Core/EditorActions.h"
#include "Panels/Hierarchy.h"
#include "Core/PrefabInstanceResourceLifetime.h"
#include "Assets/ArtifactLoadTelemetry.h"
#include "Core/RecentBackgroundWorkGate.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Assets/EditorAssetPathUtils.h"
#include "Assets/AssetImporterFacade.h"
#include "Project/Editor/Assets/DistanceFieldBuildService.h"
#include "Components/MeshFilter.h"
#include "Components/MeshRenderer.h"
#include "Components/PhysicsColliderComponent.h"
#include <Math/Matrix4.h>
#include <Windowing/Inputs/EKey.h>
#include "Engine/Assets/PrefabAsset.h"
#include "Panels/SceneView.h"
#include "Panels/SceneViewRectSelection.h"

#include <Debug/Logger.h>
#include <UI/Controls/Image.h>
#include "Panels/SceneViewCameraPreviewRenderer.h"

#include "Panels/GameView.h"
#include "Panels/HierarchyUndo.h"
#include "Panels/SceneViewPickingPolicy.h"
#include "Panels/ViewFrameLifecycle.h"
#include "Settings/EditorSettings.h"
#include "Profiling/Profiler.h"
#include "Core/EditorInteractionBlocker.h"
#include "Core/RendererResourceStreamingBudget.h"
#include "Core/SceneCameraFocus.h"
#include "Shortcuts/EditorInputActions.h"
#include "Inspector/EditorSelectionService.h"
#include "Core/SceneSelection.h"
#include <Components/CameraComponent.h>
#include <Components/LightComponent.h>
#include "Undo/EditorUndoMutationContext.h"
#include "Undo/EditorUndoService.h"
#include "Undo/SceneObjectUndoTarget.h"
#include "Debug/Logger.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Rendering/Settings/EPixelDataFormat.h"
#include "Rendering/Settings/EPixelDataType.h"
#include "Rendering/Tooling/MaterialVisualEvidence.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Core/ResourceManagement/MaterialManager.h"
#include "Core/ResourceManagement/MeshManager.h"
#include "Core/ResourceManagement/ResourceLifetimeRegistry.h"
#include "Core/ResourceManagement/TextureManager.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"
#include "Jobs/JobSystem.h"
#include <ServiceLocator.h>
#include <Math/Vector4.h>
#include <algorithm>
#include <any>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
using namespace NLS;
using namespace NLS::Editor;

namespace NLS::Editor
{
struct SceneViewGizmoEditState
{
    std::optional<SceneViewGizmoMatrix> pendingModelMatrix;
    std::optional<RectToolTransform> pendingLocalTransform;
    EGizmoOperation operation = EGizmoOperation::TRANSLATE;
    SceneViewGizmoPivot pivot = SceneViewGizmoPivot::Pivot;
    SceneViewGizmoSpace space = SceneViewGizmoSpace::Global;
    SceneViewGizmoMatrix initialModelMatrix{};
    uint64_t selectionRevision = 0;
};
}

namespace
{
constexpr float kSceneViewDefaultFocusDistance = 15.0f;
constexpr float kSceneViewPrefabDragFallbackDistance = 12.0f;
constexpr uint64_t kSceneViewHoverPickingVisibleDrawBudget = 1024u;
constexpr size_t kSceneViewImportedPrefabPreloadGateCapacity = 256u;
constexpr size_t kSceneViewValidationMinimumVisibleSceneLoadObjects = 32u;
constexpr auto kSceneViewImportedPrefabPreloadGateTtl = std::chrono::seconds(3);

using SceneViewTransformSnapshot = RectToolTransform;

UndoScopeId BuildSceneViewUndoScope(const Engine::GameObject& gameObject);

struct SceneViewGizmoTarget
{
    SceneObjectUndoTarget object;
};

std::optional<SceneViewGizmoTarget> CaptureSceneViewGizmoTarget(
    Engine::GameObject& gameObject,
    const UndoScopeId& scope)
{
    auto object = SceneObjectUndoTarget::Capture(gameObject, scope);
    if (!object.has_value())
        return std::nullopt;

    return SceneViewGizmoTarget {std::move(*object)};
}

Engine::GameObject* ResolveSceneViewGizmoTarget(const SceneViewGizmoTarget& target)
{
    if (!NLS::Core::ServiceLocator::Contains<EditorActions>())
        return nullptr;

    auto& actions = NLS::Core::ServiceLocator::Get<EditorActions>();
    auto* gameObject = target.object.Resolve();
    if (gameObject == nullptr || gameObject->GetScene() == nullptr)
        return nullptr;

    const auto& context = actions.GetContext();
    const bool belongsToActivePrefabStage = context.activePrefabStage.has_value() &&
        context.activePrefabStage->stageScene.get() == gameObject->GetScene();
    const bool belongsToCurrentScene = context.sceneManager.GetCurrentScene() == gameObject->GetScene();
    if (!belongsToActivePrefabStage && !belongsToCurrentScene)
        return nullptr;

    return BuildSceneViewUndoScope(*gameObject) == target.object.GetScope()
        ? gameObject
        : nullptr;
}

std::optional<SceneViewTransformSnapshot> ReadSceneViewTransform(const Engine::GameObject& gameObject)
{
    if (gameObject.GetTransform() == nullptr)
        return std::nullopt;

    const auto* transform = gameObject.GetTransform();
    return SceneViewTransformSnapshot {
        transform->GetLocalPosition(),
        transform->GetLocalRotation(),
        transform->GetLocalScale()};
}

std::optional<SceneViewTransformSnapshot> ReadSceneViewTransform(const SceneViewGizmoTarget& target)
{
    const auto* gameObject = ResolveSceneViewGizmoTarget(target);
    return gameObject != nullptr ? ReadSceneViewTransform(*gameObject) : std::nullopt;
}

bool ApplySceneViewTransform(const SceneViewGizmoTarget& target, const SceneViewTransformSnapshot& snapshot)
{
    NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("SceneView::ApplySceneViewTransform");
    auto* gameObject = ResolveSceneViewGizmoTarget(target);
    if (gameObject == nullptr || gameObject->GetTransform() == nullptr)
        return false;

    gameObject->GetTransform()->SetLocalTransform(
        snapshot.localPosition,
        snapshot.localRotation,
        snapshot.localScale);
    if (NLS::Core::ServiceLocator::Contains<EditorActions>())
        EDITOR_EXEC(MarkOwningSceneDirty(*gameObject));
    return true;
}

class SceneViewTransformUndoCommand final : public IEditorUndoCommand
{
public:
    SceneViewTransformUndoCommand(
        UndoCommandInfo info,
        SceneViewGizmoTarget target,
        const SceneViewTransformSnapshot before,
        const SceneViewTransformSnapshot after)
        : m_info(std::move(info))
        , m_target(std::move(target))
        , m_before(before)
        , m_after(after)
    {
    }

    [[nodiscard]] UndoCommandInfo GetInfo() const override
    {
        return m_info;
    }

    [[nodiscard]] UndoValidationResult Validate(
        const UndoDirection,
        const UndoExecutionContext&) const override
    {
        return ReadSceneViewTransform(m_target).has_value()
            ? UndoValidationResult::Ready()
            : UndoValidationResult::Stale("The transformed GameObject is no longer valid in this Scene.");
    }

    UndoStartResult Apply(
        const UndoDirection direction,
        const UndoExecutionContext&,
        UndoCompletion) override
    {
        return ApplySceneViewTransform(m_target, direction == UndoDirection::Undo ? m_before : m_after)
            ? UndoStartResult::Completed()
            : UndoStartResult::Failed("The transformed GameObject is no longer valid in this Scene.");
    }

    bool TryMergeFrom(const IEditorUndoCommand&) override
    {
        return false;
    }

private:
    UndoCommandInfo m_info;
    SceneViewGizmoTarget m_target;
    SceneViewTransformSnapshot m_before;
    SceneViewTransformSnapshot m_after;
};

class SceneViewTransformEdit final : public IEditorUndoEdit
{
public:
    SceneViewTransformEdit(
        UndoCommandInfo info,
        SceneViewGizmoTarget target,
        const SceneViewTransformSnapshot before,
        std::shared_ptr<SceneViewGizmoEditState> state)
        : m_info(std::move(info))
        , m_target(std::move(target))
        , m_before(before)
        , m_state(std::move(state))
    {
    }

    [[nodiscard]] UndoValidationResult Validate(
        const UndoExecutionContext&) const override
    {
        return ReadSceneViewTransform(m_target).has_value()
            ? UndoValidationResult::Ready()
            : UndoValidationResult::Stale("The transformed GameObject is no longer valid in this Scene.");
    }

    UndoStartResult Preview(
        const UndoExecutionContext&,
        UndoCompletion) override
    {
        auto* gameObject = ResolveSceneViewGizmoTarget(m_target);
        if (gameObject == nullptr || gameObject->GetTransform() == nullptr)
            return UndoStartResult::Failed("The transformed GameObject is no longer valid in this Scene.");
        if (!m_state || (!m_state->pendingModelMatrix.has_value() && !m_state->pendingLocalTransform.has_value()))
            return UndoStartResult::Failed("The Scene View gizmo has no pending transform.");
        if (m_state->pendingModelMatrix && !std::all_of(m_state->pendingModelMatrix->begin(), m_state->pendingModelMatrix->end(),
            [](const float value) { return std::isfinite(value); }))
            return UndoStartResult::Failed("The Scene View gizmo produced an invalid transform.");

        // PreviewEditSession establishes the mutation context before this runs.
        // Both gizmos only calculate a candidate; the edit owns the actual write.
        if (m_state->pendingLocalTransform)
        {
            if (!ApplySceneViewTransform(m_target, *m_state->pendingLocalTransform))
                return UndoStartResult::Failed("The Rect tool target is no longer valid.");
        }
        else
            NLS::Editor::ApplyGameObjectWorldGizmoMatrix(
                *gameObject,
                *m_state->pendingModelMatrix,
                m_state->operation,
                m_state->pivot);
        const auto current = ReadSceneViewTransform(*gameObject);
        if (!current.has_value())
            return UndoStartResult::Failed("The transformed GameObject is no longer valid in this Scene.");
        m_after = *current;
        return UndoStartResult::Completed();
    }

    UndoStartResult Cancel(
        const UndoExecutionContext&,
        UndoCompletion) override
    {
        return ApplySceneViewTransform(m_target, m_before)
            ? UndoStartResult::Completed()
            : UndoStartResult::Failed("The transformed GameObject is no longer valid in this Scene.");
    }

    [[nodiscard]] bool HasChanges() const override
    {
        return m_after.has_value() && *m_after != m_before;
    }

    [[nodiscard]] UndoCommandPtr BuildCommand() override
    {
        if (!HasChanges())
            return {};
        return std::make_unique<SceneViewTransformUndoCommand>(m_info, m_target, m_before, *m_after);
    }

private:
    UndoCommandInfo m_info;
    SceneViewGizmoTarget m_target;
    SceneViewTransformSnapshot m_before;
    std::optional<SceneViewTransformSnapshot> m_after;
    std::shared_ptr<SceneViewGizmoEditState> m_state;
};

struct SceneViewGroupTransformEntry
{
    SceneViewGizmoTarget target;
    SceneViewTransformSnapshot before, after;
    SceneSelectionTransform worldBefore;
};

UndoValidationResult ValidateGroupTransforms(const std::vector<SceneViewGroupTransformEntry>& entries)
{
    for (const auto& entry : entries)
        if (!ReadSceneViewTransform(entry.target))
            return UndoValidationResult::Stale("A transformed object no longer belongs to the working Scene.");
    return UndoValidationResult::Ready();
}

class SceneViewGroupTransformCommand final : public IEditorUndoCommand
{
public:
    SceneViewGroupTransformCommand(UndoCommandInfo info, std::vector<SceneViewGroupTransformEntry> entries)
        : m_info(std::move(info)), m_entries(std::move(entries)) {}
    UndoCommandInfo GetInfo() const override { return m_info; }
    UndoValidationResult Validate(UndoDirection, const UndoExecutionContext&) const override
    { return ValidateGroupTransforms(m_entries); }
    UndoStartResult Apply(UndoDirection direction, const UndoExecutionContext&, UndoCompletion) override
    {
        if (ValidateGroupTransforms(m_entries).state != UndoValidationState::Ready)
            return UndoStartResult::Failed("A transformed object no longer exists.");
        size_t applied = 0;
        for (; applied < m_entries.size(); ++applied)
        {
            const auto& entry = m_entries[applied];
            if (!ApplySceneViewTransform(entry.target, direction == UndoDirection::Undo ? entry.before : entry.after))
            {
                bool rollbackFailed = false;
                while (applied > 0)
                {
                    const auto& previous = m_entries[--applied];
                    rollbackFailed |= !ApplySceneViewTransform(previous.target,
                        direction == UndoDirection::Undo ? previous.after : previous.before);
                }
                return UndoStartResult::Failed("The group transform could not be applied.", rollbackFailed);
            }
        }
        return UndoStartResult::Completed();
    }
    bool TryMergeFrom(const IEditorUndoCommand&) override { return false; }
private:
    UndoCommandInfo m_info;
    std::vector<SceneViewGroupTransformEntry> m_entries;
};

class SceneViewGroupTransformEdit final : public IEditorUndoEdit
{
public:
    SceneViewGroupTransformEdit(UndoCommandInfo info, std::vector<SceneViewGroupTransformEntry> entries,
        std::shared_ptr<SceneViewGizmoEditState> state)
        : m_info(std::move(info)), m_entries(std::move(entries)), m_state(std::move(state)) {}
    UndoValidationResult Validate(const UndoExecutionContext&) const override
    { return ValidateGroupTransforms(m_entries); }
    UndoStartResult Preview(const UndoExecutionContext&, UndoCompletion) override
    {
        if (!m_state || !m_state->pendingModelMatrix || ValidateGroupTransforms(m_entries).state != UndoValidationState::Ready)
            return UndoStartResult::Failed("The group transform is no longer available.");
        std::vector<SceneSelectionTransform> candidates;
        for (const auto& entry : m_entries)
        {
            auto candidate = TransformSceneSelection(entry.worldBefore,
                FromGizmoMatrix(m_state->initialModelMatrix),
                FromGizmoMatrix(*m_state->pendingModelMatrix),
                m_state->operation, m_state->pivot, m_state->space);
            for (const float value : {candidate.worldPosition.x, candidate.worldPosition.y, candidate.worldPosition.z,
                candidate.localScale.x, candidate.localScale.y, candidate.localScale.z,
                candidate.worldRotation.x, candidate.worldRotation.y, candidate.worldRotation.z, candidate.worldRotation.w})
                if (!std::isfinite(value)) return UndoStartResult::Failed("The group transform is not finite.");
            candidates.push_back(candidate);
        }
        for (size_t index = 0; index < m_entries.size(); ++index)
        {
            auto& entry = m_entries[index];
            auto* object = ResolveSceneViewGizmoTarget(entry.target);
            if (!object) return UndoStartResult::Failed("A transformed object no longer exists.");
            auto& transform = *object->GetTransform();
            transform.SetWorldPosition(candidates[index].worldPosition);
            transform.SetWorldRotation(candidates[index].worldRotation);
            transform.SetLocalScale(candidates[index].localScale);
            entry.after = *ReadSceneViewTransform(*object);
            EDITOR_EXEC(MarkOwningSceneDirty(*object));
        }
        return UndoStartResult::Completed();
    }
    UndoStartResult Cancel(const UndoExecutionContext&, UndoCompletion) override
    {
        for (const auto& entry : m_entries)
            if (ReadSceneViewTransform(entry.target)) static_cast<void>(ApplySceneViewTransform(entry.target, entry.before));
        return UndoStartResult::Completed();
    }
    bool HasChanges() const override
    { return std::any_of(m_entries.begin(), m_entries.end(), [](const auto& entry) { return entry.before != entry.after; }); }
    UndoCommandPtr BuildCommand() override
    {
        return HasChanges() ? std::make_unique<SceneViewGroupTransformCommand>(m_info, m_entries) : nullptr;
    }
private:
    UndoCommandInfo m_info;
    std::vector<SceneViewGroupTransformEntry> m_entries;
    std::shared_ptr<SceneViewGizmoEditState> m_state;
};

UndoScopeId BuildSceneViewUndoScope(const Engine::Scene& scene)
{
    if (!NLS::Core::ServiceLocator::Contains<EditorActions>())
        return {};
    return NLS::Core::ServiceLocator::Get<EditorActions>().GetUndoScopeForScene(scene);
}

UndoScopeId BuildSceneViewUndoScope(const Engine::GameObject& gameObject)
{
    const auto* scene = gameObject.GetScene();
    return scene != nullptr ? BuildSceneViewUndoScope(*scene) : UndoScopeId {};
}

std::mutex& SceneViewImportedPrefabPreloadMutex()
{
    static std::mutex mutex;
    return mutex;
}

NLS::Editor::RecentBackgroundWorkGate& SceneViewImportedPrefabPreloadGate()
{
    static NLS::Editor::RecentBackgroundWorkGate gate(
        kSceneViewImportedPrefabPreloadGateCapacity,
        kSceneViewImportedPrefabPreloadGateTtl);
    return gate;
}

std::string BuildSceneViewImportedPrefabPayloadKey(
    const NLS::Editor::EditorAssetDragPayload& payload)
{
    return NLS::Editor::GetEditorAssetDragPayloadPath(payload) + "|" +
        NLS::Editor::GetEditorAssetDragPayloadGuid(payload) + "|" +
        NLS::Editor::GetEditorAssetDragPayloadSubAssetKey(payload);
}

bool TryCacheSceneViewImportedPrefabPayload(
    const NLS::Editor::EditorAssetDragPayload& payload,
    std::string& assetPath,
    std::string& subAssetKey,
    NLS::Core::AssetId& assetId,
    NLS::Core::AssetType& assetType)
{
    assetPath = NLS::Editor::GetEditorAssetDragPayloadPath(payload);
    if (assetPath.empty())
        return false;

    assetId = NLS::Editor::GetEditorAssetDragPayloadAssetId(payload);
    if (!assetId.IsValid())
        return false;

    assetType = payload.generatedModelPrefab != 0u
        ? NLS::Core::AssetType::ModelScene
        : NLS::Core::InferAssetType(EDITOR_CONTEXT(projectAssetsPath) / std::filesystem::path(assetPath));
    if (assetType != NLS::Core::AssetType::ModelScene &&
        assetType != NLS::Core::AssetType::Prefab)
    {
        return false;
    }

    subAssetKey = NLS::Editor::GetEditorAssetDragPayloadSubAssetKey(payload);
    subAssetKey = NLS::Editor::NormalizeGeneratedPrefabSubAssetKeyForAssetPath(
        assetPath,
        std::move(subAssetKey),
        assetType);
    return true;
}

bool ScheduleSceneViewImportedPrefabPreloadOnce(
    const NLS::Editor::EditorAssetDragPayload& payload)
{
    const auto key = BuildSceneViewImportedPrefabPayloadKey(payload);
    if (key.empty())
        return false;
    {
        std::lock_guard lock(SceneViewImportedPrefabPreloadMutex());
        if (!SceneViewImportedPrefabPreloadGate().TryBegin(
                key,
                NLS::Editor::RecentBackgroundWorkGate::Clock::now()))
            return false;
    }

    struct SceneViewPrefabDragPreloadJob final : NLS::Base::IJob
    {
        SceneViewPrefabDragPreloadJob(
            NLS::Editor::EditorAssetDragPayload payload,
            std::filesystem::path projectAssetsPath,
            std::string key)
            : payload(std::move(payload))
            , projectAssetsPath(std::move(projectAssetsPath))
            , key(std::move(key))
        {
        }

        void Execute()
        {
            auto completion = SceneViewImportedPrefabPreloadGate().CompleteOnScopeExit(key);
            try
            {
                NLS::Editor::EditorAssetDragDropBridge bridge(projectAssetsPath);
                NLS_PROFILE_NAMED_SCOPE("SceneView::PreloadDragPreview");
                const auto path = NLS::Editor::GetEditorAssetDragPayloadPath(payload);
                const auto begin = std::chrono::steady_clock::now();
                NLS_LOG_INFO("Scene View prefab drag hot-cache preload started: " + path);
                const bool ready = bridge.PreloadImportedAssetHandlePrefabHotCache(payload);
                const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - begin).count();
                NLS_LOG_INFO(
                    std::string("Scene View prefab drag hot-cache preload ") +
                    (ready ? "ready: " : "not ready: ") +
                    path +
                    " elapsedMs=" +
                    std::to_string(elapsedMs));
            }
            catch (const std::exception& exception)
            {
                NLS_LOG_WARNING(std::string("Scene View prefab drag hot-cache preload failed: ") + exception.what());
            }
            catch (...)
            {
                NLS_LOG_WARNING("Scene View prefab drag hot-cache preload failed with an unknown exception.");
            }
        }

        NLS::Editor::EditorAssetDragPayload payload;
        std::filesystem::path projectAssetsPath;
        std::string key;
    };

    const auto projectAssetsPath = std::filesystem::path(EDITOR_CONTEXT(projectAssetsPath));
    const auto handle = NLS::Base::Schedule(
        SceneViewPrefabDragPreloadJob(payload, projectAssetsPath, key),
        {
            {},
            NLS::Base::JobPriority::High,
            NLS::Base::JobSafetyPolicy::MaySyncWait,
            "SceneView::PrefabDragPreload"
        });
    const bool scheduled = handle.id != 0u;
    if (!scheduled)
    {
        std::lock_guard lock(SceneViewImportedPrefabPreloadMutex());
        SceneViewImportedPrefabPreloadGate().End(key);
    }
    else
    {
        NLS_LOG_INFO("Scene View prefab drag hot-cache preload queued: " + NLS::Editor::GetEditorAssetDragPayloadPath(payload));
    }
    return scheduled;
}

void HashSceneViewCacheValue(uint64_t& seed, const uint64_t value)
{
    seed ^= value + 0x9E3779B97F4A7C15ull + (seed << 6u) + (seed >> 2u);
}

void HashSceneViewCachePointer(uint64_t& seed, const void* value)
{
    HashSceneViewCacheValue(seed, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(value)));
}

void HashSceneViewCacheFloat(uint64_t& seed, const float value)
{
    uint32_t bits = 0u;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(value));
    HashSceneViewCacheValue(seed, static_cast<uint64_t>(bits));
}

void HashSceneViewCacheVector2(uint64_t& seed, const NLS::Maths::Vector2& value)
{
    HashSceneViewCacheFloat(seed, value.x);
    HashSceneViewCacheFloat(seed, value.y);
}

void HashSceneViewCacheVector3(uint64_t& seed, const NLS::Maths::Vector3& value)
{
    HashSceneViewCacheFloat(seed, value.x);
    HashSceneViewCacheFloat(seed, value.y);
    HashSceneViewCacheFloat(seed, value.z);
}

uint64_t BeginSceneViewCacheSegment(const uint64_t salt)
{
    uint64_t seed = 0x51CE71E55EED0001ull;
    HashSceneViewCacheValue(seed, salt);
    return seed;
}

void TraceSceneViewCacheSegmentChange(
    const char* scopeName,
    const uint64_t previousValue,
    const uint64_t currentValue)
{
    if (previousValue == currentValue)
        return;

    NLS_PROFILE_NAMED_SCOPE(scopeName);
}


bool ShouldLogScenePickingDiagnostics()
{
    const auto& diagnostics = NLS::Render::GetThreadDiagnosticsSettings();
    return diagnostics.dx12LogFrameFlow || diagnostics.editorLogScenePicking;
}

bool ShouldLogSceneCameraInputDiagnostics()
{
    const auto& diagnostics = NLS::Render::GetThreadDiagnosticsSettings();
    if (diagnostics.dx12LogFrameFlow || diagnostics.editorLogSceneCameraInput)
        return true;

    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
    {
        const auto& editorDiagnostics = EDITOR_EXEC(GetContext()).GetDiagnosticsSettings();
        return editorDiagnostics.dx12LogFrameFlow || editorDiagnostics.editorLogSceneCameraInput;
    }

    return false;
}

void LogScenePickingDiagnostics(const std::string& message)
{
    if (ShouldLogScenePickingDiagnostics())
        NLS_LOG_INFO("[SceneViewPicking] " + message);
}

void LogSceneCameraInputDiagnostics(const std::string& message)
{
    if (ShouldLogSceneCameraInputDiagnostics())
        NLS_LOG_INFO("[SceneViewCamera] " + message);
}

}

namespace NLS::Editor
{
std::optional<DebugSceneRenderer::PrefabDragProxyDescriptor>
BuildSceneViewPrefabDragProxyDescriptor(
    const std::optional<Maths::Vector3>& placement,
    const bool hasActivePayload,
    const Engine::GameObject* activeRoot,
    const NLS::Core::AssetType assetType)
{
    if (!hasActivePayload || !placement || (activeRoot && assetType != NLS::Core::AssetType::ModelScene))
        return std::nullopt;

    DebugSceneRenderer::PrefabDragProxyDescriptor descriptor;
    descriptor.position = *placement;
    return descriptor;
}

bool ShouldTrustSceneViewRenderContentRevision(
    const bool hasActivePrefabDragPayload,
    const bool hasTransientPrefabRoot)
{
    return !hasActivePrefabDragPayload && !hasTransientPrefabRoot;
}

bool ShouldDeferSceneViewRenderForPendingSceneLoadResources(const size_t pendingTaskCount)
{
    (void)pendingTaskCount;
    return false;
}

bool ShouldSkipSceneViewSceneDrawablesForPendingSceneLoadResources(
    const size_t pendingTaskCount,
    const bool placeholderAlreadyRendered,
    const size_t visibleObjectCount)
{
    if (pendingTaskCount == 0u)
        return false;

    if (placeholderAlreadyRendered && visibleObjectCount > 0u)
        return false;

    return true;
}

bool ShouldSuppressSceneViewLightGridComputeForPendingSceneLoadResources(
    const size_t pendingTaskCount,
    const bool skipSceneDrawables)
{
    return pendingTaskCount > 0u && skipSceneDrawables;
}

bool ShouldForceSceneViewRenderForPendingSceneLoadResources(
    const size_t pendingTaskCount,
    const bool validationReadbackRequested)
{
    (void)pendingTaskCount;
    (void)validationReadbackRequested;
    return false;
}

bool ShouldWaitForSceneViewValidationReadbackSceneLoadResources(
    const bool activeResolution,
    const size_t pendingTaskCount,
    const size_t visibleObjectCount)
{
    (void)visibleObjectCount;
    if (pendingTaskCount == 0u)
        return activeResolution;
    return true;
}

bool ShouldWaitForSceneViewValidationReadbackAfterSceneLoadResources(
    const bool observedSceneLoadResources,
    const uint32_t stableFramesAfterResourcesReady,
    const uint32_t requiredStableFrames)
{
    return observedSceneLoadResources && stableFramesAfterResourcesReady < requiredStableFrames;
}

std::string BuildSceneViewValidationReadbackStatus(
    const uint64_t nonBlackPixels,
    const uint32_t maxChannel,
    const size_t pendingSceneLoadTextureLoads)
{
    if (pendingSceneLoadTextureLoads > 0u)
        return "pending-texture-tail";
    if (nonBlackPixels == 0u || maxChannel == 0u)
        return "failed-empty-frame";
    return "success";
}

uint64_t BuildSceneViewSceneLoadResourceCacheVersion(
    const size_t pendingTaskCount,
    const bool placeholderAlreadyRendered,
    const size_t visibleObjectCount)
{
    if (pendingTaskCount == 0u)
        return 0u;

    uint64_t version = BeginSceneViewCacheSegment(6u);
    HashSceneViewCacheValue(version, static_cast<uint64_t>(pendingTaskCount));
    HashSceneViewCacheValue(version, placeholderAlreadyRendered ? 1u : 0u);
    HashSceneViewCacheValue(version, static_cast<uint64_t>(visibleObjectCount));
    return version;
}

SceneView::SceneView(const std::string& title, bool opened)
    : AViewControllable({.name = title, .identity = "scene-view", .dock = UI::EPanelDock::Center, .opened = opened}),
      m_sceneManager(EDITOR_CONTEXT(sceneManager))
{
    // Overlay placement survives restarts; the canvas owns instances for this window.
    m_overlayLayoutPath = std::filesystem::path(EDITOR_CONTEXT(projectPath)) / "UserSettings" / "scene-view-overlays.layout";
    (void)m_overlayLayout.Load(m_overlayLayoutPath);
    m_overlayCanvas.Attach(*this, [this](const bool committed)
    {
        if (committed) SaveSceneOverlayLayout();
        InvalidateStaticFrameCache();
    });
    m_overlayCanvas.SetPresetHooks({.list = [this]
                                    { return GetOverlayPresetNames(); },
                                    .save = [this](const std::string& name)
                                    { return SaveOverlayPreset(name); },
                                    .apply = [this](const std::string& name)
                                    { return ApplyOverlayPreset(name); },
                                    .remove = [this](const std::string& name)
                                    { return DeleteOverlayPreset(name); },
                                    .current = [this]
                                    { return m_currentOverlayPreset; },
                                    .dirty = [this]
                                    { return IsOverlayPresetDirty(); }});
    m_overlayCanvas.SetMenuStateHooks({.load = [this]
                                       { return LoadOverlayMenuState(); },
                                       .save = [this](const OverlayCatalogGroupState& state)
                                       { (void)SaveOverlayMenuState(state); }});
    if (IsSceneRendererAvailable())
    {
        // Create the overlay renderer during startup while the native progress window is visible.
        NLS_LOG_INFO("[Startup] Creating Scene View renderer");
        const auto rendererConstructionBegin = std::chrono::steady_clock::now();
        m_renderer = std::make_unique<DebugSceneRenderer>(*EDITOR_CONTEXT(driver));
        NLS_LOG_INFO(
            "[Startup] Scene View renderer construction elapsedMs=" +
            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - rendererConstructionBegin).count()));
        SetRequiresRetiredFrameConsumption(true);
        SetRequiresImmediateRetiredFrameReadback(ShouldSceneViewRequestImmediatePickingReadback());
    }
    else
    {
        NLS_LOG_INFO(
            "[Startup] Generic Scene View renderer skipped; native Metal viewport preview will be used.");
    }

    m_camera.SetFar(5000.0f);
    if (EDITOR_CONTEXT(projectSettings).GetOrDefault<bool>("scene_view_2d", false)) Set2D(true);

	    m_destroyedListener = Engine::GameObject::DestroyedEvent += [this](const Engine::GameObject& actor)
	    {
	        if (m_highlightedGameObject == &actor)
	        {
	            m_highlightedGameObject = nullptr;
	        }
	        if (m_activeDraggedPrefabRoot == &actor)
	        {
	            ClearActivePrefabDragState();
	        }
	    };
}

SceneView::~SceneView()
{
    if (m_cameraPreviewRenderer && m_cameraPreviewTextureId.IsValid())
        if (auto* driver = Render::TryGetLocatedDriver())
            Render::DriverUIAccess::ReleaseUiTextureView(*driver, m_cameraPreviewRenderer->GetOutputView());
    m_overlayCanvas.Detach();
    CancelSceneSelectionGesture(false);
    if (m_toolbarSettingsDirty && NLS::Core::ServiceLocator::Contains<EditorActions>())
        SaveSceneToolbarSettings();
    CancelGizmoEditSession();
    CancelActivePrefabDragInstance();
    Engine::GameObject::DestroyedEvent -= m_destroyedListener;
}

void SceneView::SetCustomParentForDraggedObjects(NLS::Engine::GameObject* parent)
{
    m_customParentForDraggedObjects = parent;
}

NLS::Engine::GameObject* SceneView::GetCustomParentForDraggedObjects() const
{
    return m_customParentForDraggedObjects;
}

DragVisualMode SceneView::HandleExternalAssetDrag(const EditorAssetDragPayload* payload, const bool delivered,
                                                  const std::optional<Maths::Vector2> localPointer)
{
    // The scene answers with what it actually did. Reporting Copy for every payload told the router
    // a drop had been accepted even when the viewport had no handler for it, which made the editor
    // move keyboard focus to a panel that created nothing.
    return HandleViewportAssetDragDrop(payload, delivered, localPointer);
}

void SceneView::PreloadDraggedModel(const EditorAssetDragPayload& payload)
{
    if (payload.generatedBrowserSubAsset && !payload.generatedModelPrefab)
        return;

    std::string path;
    std::string subAssetKey;
    NLS::Core::AssetId assetId;
    auto type = NLS::Core::AssetType::Unknown;
    if (!TryCacheSceneViewImportedPrefabPayload(payload, path, subAssetKey, assetId, type) || type != NLS::Core::AssetType::ModelScene)
        return;

    EditorAssetDragDropBridge bridge(EDITOR_CONTEXT(projectAssetsPath));
    if (!bridge.TryFindImportedPrefabHotCacheKey(path, subAssetKey, assetId, type, UnifiedPrefabReadiness::MeshMaterialTextureReady))
        ScheduleSceneViewImportedPrefabPreloadOnce(payload);
}

void SceneView::AdvanceModelDragPrewarm(const EditorAssetDragPayload* payload)
{
    std::string path;
    std::string subAssetKey;
    NLS::Core::AssetId assetId;
    auto type = NLS::Core::AssetType::Unknown;
    if (!payload || (payload->generatedBrowserSubAsset && !payload->generatedModelPrefab) || !TryCacheSceneViewImportedPrefabPayload(*payload, path, subAssetKey, assetId, type) || type != NLS::Core::AssetType::ModelScene)
    {
        m_modelDragPrewarm.Reset();
        return;
    }

    EditorAssetDragDropBridge bridge(EDITOR_CONTEXT(projectAssetsPath));
    const auto key = bridge.TryFindImportedPrefabHotCacheKey(path, subAssetKey, assetId, type);
    if (!key)
    {
        m_modelDragPrewarm.Reset();
        return;
    }
    m_modelDragPrewarm.Advance(NLS_SERVICE(EditorActions), *key);
}

void SceneView::OnDisplayWindowMenu(UI::GenericMenu& menu)
{
    menu.AddItem("2D", [this]
                 { Set2D(!m_is2D); },
                 m_is2D);
}

Maths::Vector2 SceneView::ActiveAssetDragPointer() const
{
    if (m_externalAssetDragLocalPointer)
    {
        // GetLocalViewPosition subtracts the image origin in host coordinates.
        const auto& panel = GetRect();
        return Maths::Vector2{panel.x, panel.y} + *m_externalAssetDragLocalPointer;
    }
    return EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(EDITOR_CONTEXT(inputManager)->GetMousePosition());
}

DragVisualMode SceneView::HandleViewportAssetDragDrop(const EditorAssetDragPayload* payload, bool delivered,
    const std::optional<Maths::Vector2> localPointer)
{
    if (!payload)
    {
        m_externalAssetDragLocalPointer.reset();
        if (m_activeDraggedPrefabPayload)
            CancelActivePrefabDragInstance();
        return DragVisualMode::None;
    }
    if (!GetScene())
        return DragVisualMode::Rejected;
    m_externalAssetDragLocalPointer = localPointer;
    if (const auto spritePayload = ResolveSpriteDragPayload(*payload))
    {
        CancelActivePrefabDragInstance();
        if (delivered && NLS::Core::ServiceLocator::Contains<EditorUndoService>())
        {
            const auto result = NLS::Editor::CreateGameObjectFromAsset(NLS_SERVICE(EditorUndoService), *spritePayload,
                *GetScene(), nullptr, BuildSceneViewUndoScope(*GetScene()),
                ResolveActivePrefabDragPlacement(ActiveAssetDragPointer()));
            if (!result.Succeeded())
            {
                NLS_LOG_WARNING("Sprite drop: " + result.message);
                return DragVisualMode::Rejected;
            }
        }
        return DragVisualMode::Copy;
    }
    const auto path = GetEditorAssetDragPayloadPath(*payload);
    if (Utils::PathParser::GetFileType(path) == Utils::PathParser::EFileType::SCENE)
    {
        CancelActivePrefabDragInstance();
        if (delivered)
            EDITOR_EXEC(LoadSceneFromDisk(path));
        return DragVisualMode::Copy;
    }
    if (IsBuiltInResourcePath(path))
    {
        CancelActivePrefabDragInstance();
        if (delivered && NLS::Core::ServiceLocator::Contains<EditorUndoService>())
        {
            const auto result = NLS::Editor::CreateGameObjectFromAsset(NLS_SERVICE(EditorUndoService), path,
                *GetScene(), nullptr, BuildSceneViewUndoScope(*GetScene()));
            if (!result.Succeeded())
            {
                NLS_LOG_WARNING("Built-in asset drop: " + result.message);
                return DragVisualMode::Rejected;
            }
        }
        return DragVisualMode::Copy;
    }
    UpdateActivePrefabDragInstance(*payload);
    if (!m_activeDraggedPrefabPayload)
        return DragVisualMode::Rejected;
    if (delivered && !CommitActivePrefabDragInstance())
        return DragVisualMode::Rejected;
    return DragVisualMode::Copy;
}

void SceneView::UpdateActivePrefabDragInstance(
    const NLS::Editor::EditorAssetDragPayload& payload)
{
    NLS_PROFILE_NAMED_SCOPE("SceneView::UpdatePrefabDrag");
    const auto key = BuildSceneViewImportedPrefabPayloadKey(payload);
    if (key.empty())
        return;

    if (m_activeDraggedPrefabPayloadKey != key)
    {
        CancelActivePrefabDragInstance();
        m_activeDraggedPrefabPayload = payload;
        m_activeDraggedPrefabPayloadKey = key;
        m_activeDraggedPrefabRootSceneToken = CaptureActivePrefabDragSceneToken();
        const bool canPreview = TryCacheSceneViewImportedPrefabPayload(
            payload, m_activeDraggedPrefabAssetPath, m_activeDraggedPrefabSubAssetKey, m_activeDraggedPrefabAssetId, m_activeDraggedPrefabAssetType);
        if (canPreview)
        {
            TryRefreshActivePrefabDragHotCacheKey();
#if defined(NLS_ENABLE_TEST_HOOKS)
            if (!m_disableActivePrefabDragPreloadForTesting)
#endif
            {
                if (!m_activeDraggedPrefabHotCacheKey)
                {
                    const auto begin = std::chrono::steady_clock::now();
                    const bool scheduled = ScheduleSceneViewImportedPrefabPreloadOnce(payload);
                    NLS::Core::RecordArtifactLoadTelemetry({NLS::Core::ArtifactLoadTelemetryStage::PrefabDragPreloadSchedule,
                                                            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin),
                                                            scheduled ? 1u : 0u,
                                                            m_activeDraggedPrefabAssetPath});
                }
            }
        }
    }
    else if (m_activeDraggedPrefabRootSceneToken && !IsActivePrefabDragSceneTokenCurrent(*m_activeDraggedPrefabRootSceneToken))
    {
        CancelActivePrefabDragInstance();
        return;
    }
    else if (!m_activeDraggedPrefabRoot && !m_activeDraggedPrefabHotCacheKey)
        TryRefreshActivePrefabDragHotCacheKey();

    if (m_activeDraggedPrefabRoot == nullptr)
    {
        if (m_activeDraggedPrefabAssetPath.empty() ||
            m_activeDraggedPrefabSubAssetKey.empty() ||
            !m_activeDraggedPrefabAssetId.IsValid() ||
            m_activeDraggedPrefabAssetType == NLS::Core::AssetType::Unknown ||
            !m_activeDraggedPrefabHotCacheKey.has_value())
        {
            m_activeDraggedPrefabPlacement = ResolveActivePrefabDragPlacement(ActiveAssetDragPointer());
            return;
        }

        auto* scene = GetScene();
        if (scene == nullptr)
            return;

        NLS::Editor::EditorAssetDragDropBridge bridge(EDITOR_CONTEXT(projectAssetsPath));
        NLS::Editor::EditorAssetDragDropBridgeResult result;
        {
            NLS_PROFILE_NAMED_SCOPE("SceneView::InstantiateDragPreview");
            // The drag proxy is live scene state, but it is intentionally not
            // a durable history entry. Keep its creation inside an explicit
            // transient mutation scope so debug builds still detect any
            // editor-side write that bypasses the mutation gateway.
            const NLS::Editor::ScopedEditorUndoTransientMutationContext transientMutationContext(
                BuildSceneViewUndoScope(*scene));
            result = bridge.TryDropImportedAssetHandleFromHotCacheIntoHierarchy(
                m_activeDraggedPrefabAssetPath,
                m_activeDraggedPrefabSubAssetKey,
                m_activeDraggedPrefabAssetId,
                m_activeDraggedPrefabAssetType,
                *m_activeDraggedPrefabHotCacheKey,
                *scene,
                {},
                &EDITOR_CONTEXT(prefabInstanceRegistry),
                nullptr,
                nullptr,
                true);
        }
        if (!result.handled ||
            result.dragDrop.status != NLS::Editor::DragDropOperationStatus::Committed ||
            !result.dragDrop.instance.has_value() ||
            result.dragDrop.instance->instanceRoot == nullptr)
        {
            m_activeDraggedPrefabPlacement = ResolveActivePrefabDragPlacement(ActiveAssetDragPointer());
            return;
        }

        m_activeDraggedPrefabRoot = result.dragDrop.instance->instanceRoot;
        m_activeDraggedPrefabRootSceneToken = CaptureActivePrefabDragSceneToken();
        {
            const NLS::Editor::ScopedEditorUndoTransientMutationContext transientMutationContext(
                BuildSceneViewUndoScope(*m_activeDraggedPrefabRoot));
            m_activeDraggedPrefabRoot->SetEditorTransient(true);
        }
        if (auto* transform = m_activeDraggedPrefabRoot->GetTransform())
        {
            m_activeDraggedPrefabRootLocalOffset = transform->GetLocalPosition();
            m_activeDraggedPrefabRootWorldPosition = transform->GetWorldPosition();
        }
        if (result.dragDrop.deferredAssetReferenceResolutionRequested)
        {
            NLS::Editor::PrefabInstanceAssetResolutionOptions resolutionOptions;
            resolutionOptions.streamingBudget = GetInteractivePrefabRendererResourceStreamingBudget();
            resolutionOptions.hideRootUntilRendererResourcesReady = true;
            resolutionOptions.allowProgressiveRevealBeforeAllResourcesReady = true;
            resolutionOptions.keepRootRenderingSuppressedOnFailure = true;
            resolutionOptions.rendererDependencyTemplates = result.dragDrop.rendererDependencyTemplates;
            EDITOR_EXEC(QueuePrefabInstanceAssetResolution(
                result.dragDrop.instance ? &*result.dragDrop.instance : nullptr,
                result.dragDrop.sharedArtifact ? result.dragDrop.sharedArtifact.get() : (result.dragDrop.artifact ? &*result.dragDrop.artifact : nullptr),
                NLS::Editor::GetEditorAssetDragPayloadPath(payload),
                m_modelDragPrewarm.Take(NLS_SERVICE(EditorActions), *m_activeDraggedPrefabHotCacheKey),
                resolutionOptions));
        }
    }

    if (m_activeDraggedPrefabRootSceneToken.has_value() &&
        !IsActivePrefabDragSceneTokenCurrent(*m_activeDraggedPrefabRootSceneToken))
    {
        CancelActivePrefabDragInstance();
        return;
    }
    if (m_activeDraggedPrefabRoot && m_activeDraggedPrefabRoot->IsAlive() && m_activeDraggedPrefabRoot->GetTransform())
    {
        m_activeDraggedPrefabPlacement = ResolveActivePrefabDragPlacement(ActiveAssetDragPointer());
        if (!m_activeDraggedPrefabPlacement)
            return;
        const NLS::Editor::ScopedEditorUndoTransientMutationContext transientMutationContext(
            BuildSceneViewUndoScope(*m_activeDraggedPrefabRoot));
        m_activeDraggedPrefabRoot->GetTransform()->SetWorldPosition(*m_activeDraggedPrefabPlacement);
    }
}

void SceneView::TryRefreshActivePrefabDragHotCacheKey()
{
    if (m_activeDraggedPrefabHotCacheKey.has_value() ||
        m_activeDraggedPrefabAssetPath.empty() ||
        m_activeDraggedPrefabSubAssetKey.empty() ||
        !m_activeDraggedPrefabAssetId.IsValid() ||
        m_activeDraggedPrefabAssetType == NLS::Core::AssetType::Unknown)
    {
        return;
    }

    NLS::Editor::EditorAssetDragDropBridge bridge(EDITOR_CONTEXT(projectAssetsPath));
    m_activeDraggedPrefabHotCacheKey = bridge.TryFindImportedPrefabHotCacheKey(
        m_activeDraggedPrefabAssetPath,
        m_activeDraggedPrefabSubAssetKey,
        m_activeDraggedPrefabAssetId,
        m_activeDraggedPrefabAssetType,
        NLS::Editor::UnifiedPrefabReadiness::MeshMaterialTextureReady);
    if (m_activeDraggedPrefabHotCacheKey.has_value())
        return;
    m_activeDraggedPrefabHotCacheKey = bridge.TryFindImportedPrefabHotCacheKey(
        m_activeDraggedPrefabAssetPath,
        m_activeDraggedPrefabSubAssetKey,
        m_activeDraggedPrefabAssetId,
        m_activeDraggedPrefabAssetType,
        NLS::Editor::UnifiedPrefabReadiness::PrefabGraphOnly);
}

void SceneView::ClearActivePrefabDragState()
{
    m_activeDraggedPrefabPayload.reset();
    m_activeDraggedPrefabPayloadKey.clear();
    m_activeDraggedPrefabAssetPath.clear();
    m_activeDraggedPrefabSubAssetKey.clear();
    m_activeDraggedPrefabAssetId = {};
    m_activeDraggedPrefabAssetType = NLS::Core::AssetType::Unknown;
    m_activeDraggedPrefabHotCacheKey.reset();
    m_activeDraggedPrefabRootLocalOffset.reset();
    m_activeDraggedPrefabRootWorldPosition.reset();
    m_activeDraggedPrefabRoot = nullptr;
    m_activeDraggedPrefabRootSceneToken.reset();
    m_activeDraggedPrefabPlacement.reset();
}

void SceneView::CancelActivePrefabDragInstance()
{
    auto* root = m_activeDraggedPrefabRoot;
    const auto rootSceneToken = m_activeDraggedPrefabRootSceneToken;
    const auto transientScope = root != nullptr
        ? BuildSceneViewUndoScope(*root)
        : UndoScopeId {};
    ClearActivePrefabDragState();
    if (root == nullptr)
        return;

    const NLS::Editor::ScopedEditorUndoTransientMutationContext transientMutationContext(transientScope);
    NLS::Editor::CleanupPrefabInstanceMarkedDestroy(
        EDITOR_CONTEXT(prefabInstanceRegistry),
        EDITOR_CONTEXT(resourceLifetimeRegistry),
        *root);
    if (rootSceneToken.has_value() && !IsActivePrefabDragSceneTokenCurrent(*rootSceneToken))
    {
        root->MarkAsDestroy();
        return;
    }
    if ((!rootSceneToken.has_value() || IsActivePrefabDragSceneTokenCurrent(*rootSceneToken)) &&
        GetScene() != nullptr)
    {
        auto* scene = GetScene();
        scene->DestroyGameObject(*root);
        scene->CollectGarbages();
    }
    else
    {
        root->MarkAsDestroy();
    }
}
bool SceneView::CommitActivePrefabDragInstance()
{
    NLS_PROFILE_NAMED_SCOPE("SceneView::CommitPrefabDrag");
    auto* root = m_activeDraggedPrefabRoot;
    if (m_activeDraggedPrefabRootSceneToken.has_value() && !IsActivePrefabDragSceneTokenCurrent(*m_activeDraggedPrefabRootSceneToken))
    {
        ClearActivePrefabDragState();
        return false;
    }
    auto* scene = GetScene();
    if (!scene || !m_activeDraggedPrefabPayload || (root && (!root->IsAlive() || root->GetScene() != scene)))
    {
        CancelActivePrefabDragInstance();
        return false;
    }
    if (!NLS::Core::ServiceLocator::Contains<EditorUndoService>())
    {
        CancelActivePrefabDragInstance();
        NLS_LOG_WARNING("Scene View prefab drop was cancelled because the global Undo service is unavailable.");
        return false;
    }

    const auto placement = m_activeDraggedPrefabPlacement;
    const auto payload = *m_activeDraggedPrefabPayload;
    const auto scope = BuildSceneViewUndoScope(*scene);
    NLS::Engine::GameObject* commitParent = nullptr;
    if (auto* hierarchy = EDITOR_EXEC(GetPanelsManager()).TryGetPanelAs<Hierarchy>("Hierarchy"))
        commitParent = hierarchy->GetDefaultParentObject();
    if (commitParent != nullptr && (!commitParent->IsAlive() || commitParent->GetScene() != scene))
        commitParent = nullptr;
    if (commitParent == nullptr)
    {
        commitParent = m_customParentForDraggedObjects;
        if (commitParent != nullptr && (!commitParent->IsAlive() || commitParent->GetScene() != scene))
            commitParent = nullptr;
    }

    auto& undoService = NLS::Core::ServiceLocator::Get<EditorUndoService>();
    const auto handle = root ? root->GetHandle() : Object::Handle{};
    const auto result = root ? CommitPrefabDragPreview(undoService, *root, commitParent, scope, placement) : NLS::Editor::CreateGameObjectFromAsset(undoService, payload, *scene, commitParent, scope, placement);
    if (!result.Succeeded())
    {
        m_activeDraggedPrefabRoot = root ? Object::HandleToPointer<Engine::GameObject>(handle) : nullptr;
        CancelActivePrefabDragInstance();
        NLS_LOG_WARNING(
            "Scene View prefab drop was not applied through Undo: " +
            (result.message.empty() ? std::string("Undo service rejected the command.") : result.message));
        return false;
    }
    ClearActivePrefabDragState();
    if (auto* hierarchy = EDITOR_EXEC(GetPanelsManager()).TryGetPanelAs<Hierarchy>("Hierarchy"))
        hierarchy->InvalidateBuild();
    return true;
}

EditorActions::SceneMutationToken SceneView::CaptureActivePrefabDragSceneToken() const
{
    return EDITOR_EXEC(CaptureSceneMutationToken());
}

bool SceneView::IsActivePrefabDragSceneTokenCurrent(
    const EditorActions::SceneMutationToken& token)
{
    const auto current = CaptureActivePrefabDragSceneToken();
    return current.mainSceneGeneration == token.mainSceneGeneration && current.prefabStageGeneration == token.prefabStageGeneration && GetScene() != nullptr;
}

namespace
{
struct ScenePlacementHit
{
    Maths::Vector3 point{};
    Maths::Vector3 normal{};
    float distance = 0.0f;
};

Maths::Vector3 TransformPlacementPoint(const Maths::Matrix4& matrix, const Maths::Vector3& point)
{
    const auto transformed = matrix * Maths::Vector4(point, 1.0f);
    if (std::fabs(transformed.w) > Maths::SMALL_NUMBER)
        return {transformed.x / transformed.w, transformed.y / transformed.w, transformed.z / transformed.w};
    return {transformed.x, transformed.y, transformed.z};
}

Maths::Vector3 TransformPlacementDirection(const Maths::Matrix4& matrix, const Maths::Vector3& direction)
{
    const auto transformed = matrix * Maths::Vector4(direction, 0.0f);
    return {transformed.x, transformed.y, transformed.z};
}

bool RayVsAxisBox(
    const Maths::Vector3& origin,
    const Maths::Vector3& direction,
    const Maths::Vector3& halfExtents,
    float& distance,
    Maths::Vector3& localNormal)
{
    float tMin = -std::numeric_limits<float>::infinity();
    float tMax = std::numeric_limits<float>::infinity();
    int hitAxis = -1;
    float hitSign = 0.0f;
    const float origins[3] = {origin.x, origin.y, origin.z};
    const float directions[3] = {direction.x, direction.y, direction.z};
    const float extents[3] = {halfExtents.x, halfExtents.y, halfExtents.z};
    for (int axis = 0; axis < 3; ++axis)
    {
        if (std::fabs(directions[axis]) < Maths::SMALL_NUMBER)
        {
            if (origins[axis] < -extents[axis] || origins[axis] > extents[axis])
                return false;
            continue;
        }
        float t1 = (-extents[axis] - origins[axis]) / directions[axis];
        float t2 = (extents[axis] - origins[axis]) / directions[axis];
        if (t1 > t2)
            std::swap(t1, t2);
        if (t1 > tMin)
        {
            tMin = t1;
            hitAxis = axis;
            hitSign = directions[axis] > 0.0f ? -1.0f : 1.0f;
        }
        tMax = (std::min)(tMax, t2);
        if (tMin > tMax)
            return false;
    }
    if (tMax < 0.0f || hitAxis < 0)
        return false;
    distance = tMin >= 0.0f ? tMin : tMax;
    if (tMin < 0.0f)
        return false;
    localNormal = Maths::Vector3{};
    if (hitAxis == 0)
        localNormal.x = hitSign;
    else if (hitAxis == 1)
        localNormal.y = hitSign;
    else
        localNormal.z = hitSign;
    return true;
}

bool RayVsSphereExact(
    const Maths::Vector3& origin,
    const Maths::Vector3& direction,
    const float radius,
    float& distance,
    Maths::Vector3& localNormal)
{
    const float a = Maths::Vector3::Dot(direction, direction);
    if (a < Maths::SMALL_NUMBER)
        return false;
    const float b = 2.0f * Maths::Vector3::Dot(origin, direction);
    const float c = Maths::Vector3::Dot(origin, origin) - radius * radius;
    const float discriminant = b * b - 4.0f * a * c;
    if (discriminant < 0.0f)
        return false;
    const float root = std::sqrt(discriminant);
    const float t1 = (-b - root) / (2.0f * a);
    const float t2 = (-b + root) / (2.0f * a);
    if (t2 < 0.0f || t1 < 0.0f)
        return false;
    distance = t1;
    const auto point = origin + direction * t1;
    localNormal = radius > Maths::SMALL_NUMBER ? point * (1.0f / radius) : Maths::Vector3::Up;
    return true;
}

bool RayVsFiniteCylinder(
    const Maths::Vector3& origin,
    const Maths::Vector3& direction,
    const float radius,
    const float halfHeight,
    float& distance,
    Maths::Vector3& localNormal)
{
    bool found = false;
    float best = std::numeric_limits<float>::infinity();
    Maths::Vector3 bestNormal{};

    const float a = direction.x * direction.x + direction.z * direction.z;
    if (a > Maths::SMALL_NUMBER)
    {
        const float b = 2.0f * (origin.x * direction.x + origin.z * direction.z);
        const float c = origin.x * origin.x + origin.z * origin.z - radius * radius;
        const float discriminant = b * b - 4.0f * a * c;
        if (discriminant >= 0.0f)
        {
            const float root = std::sqrt(discriminant);
            for (const float t : {(-b - root) / (2.0f * a), (-b + root) / (2.0f * a)})
            {
                if (t < 0.0f)
                    continue;
                const auto point = origin + direction * t;
                if (std::fabs(point.y) > halfHeight)
                    continue;
                const auto normal = Maths::Vector3{point.x, 0.0f, point.z};
                const float length = normal.Length();
                if (length < Maths::SMALL_NUMBER)
                    continue;
                best = t;
                bestNormal = normal * (1.0f / length);
                found = true;
                break;
            }
        }
    }

    if (std::fabs(direction.y) > Maths::SMALL_NUMBER)
    {
        for (const float capY : {-halfHeight, halfHeight})
        {
            const float t = (capY - origin.y) / direction.y;
            if (t < 0.0f || t >= best)
                continue;
            const auto point = origin + direction * t;
            if (point.x * point.x + point.z * point.z > radius * radius)
                continue;
            best = t;
            bestNormal = Maths::Vector3{0.0f, capY > 0.0f ? 1.0f : -1.0f, 0.0f};
            found = true;
        }
    }

    if (!found)
        return false;
    distance = best;
    localNormal = bestNormal;
    return true;
}

bool RayVsCapsule(
    const Maths::Vector3& origin,
    const Maths::Vector3& direction,
    const float radius,
    const float halfHeight,
    float& distance,
    Maths::Vector3& localNormal)
{
    float best = std::numeric_limits<float>::infinity();
    Maths::Vector3 bestNormal{};
    float candidateDistance = 0.0f;
    Maths::Vector3 candidateNormal{};

    if (RayVsFiniteCylinder(origin, direction, radius, halfHeight, candidateDistance, candidateNormal) && candidateDistance < best)
    {
        best = candidateDistance;
        bestNormal = candidateNormal;
    }
    for (const float capY : {-halfHeight, halfHeight})
    {
        const Maths::Vector3 center{0.0f, capY, 0.0f};
        if (RayVsSphereExact(origin - center, direction, radius, candidateDistance, candidateNormal) && candidateDistance < best)
        {
            best = candidateDistance;
            bestNormal = candidateNormal;
        }
    }

    if (!std::isfinite(best))
        return false;
    distance = best;
    localNormal = bestNormal;
    return true;
}

bool PlacementObjectActiveInHierarchy(const NLS::Engine::GameObject& object)
{
    for (const NLS::Engine::GameObject* current = &object; current != nullptr; current = current->GetParent())
    {
        if (!current->IsSelfActive())
            return false;
    }
    return true;
}

std::optional<ScenePlacementHit> RaycastSceneCollidersForPlacement(
    const SceneViewPlacementRay& ray,
    const NLS::Engine::Scene& scene,
    const NLS::Engine::GameObject* ignoreRoot,
    const float maxDistance)
{
    std::optional<ScenePlacementHit> best;
    for (auto* object : scene.GetGameObjects())
    {
        if (!object || object->IsEditorTransient())
            continue;
        const auto& components = object->GetComponents();
        const auto firstCollider = std::find_if(components.begin(), components.end(), [](const auto& component)
                                                { return dynamic_cast<const NLS::Engine::PhysicsColliderComponent*>(component.get()) != nullptr; });
        if (firstCollider == components.end() || !PlacementObjectActiveInHierarchy(*object))
            continue;
        if (ignoreRoot && (object == ignoreRoot || object->IsDescendantOf(ignoreRoot)))
            continue;
        auto* transform = object->GetTransform();
        if (!transform)
            continue;

        const auto worldMatrix = transform->GetWorldMatrix();
        const auto inverse = Maths::Matrix4::Inverse(worldMatrix);
        const auto normalMatrix = Maths::Matrix4::Transpose(inverse);
        const auto localOrigin = TransformPlacementPoint(inverse, ray.origin);
        const auto localDirection = TransformPlacementDirection(inverse, ray.direction);

        for (auto it = firstCollider; it != components.end(); ++it)
        {
            const auto* collider = dynamic_cast<const NLS::Engine::PhysicsColliderComponent*>(it->get());
            if (!collider || collider->IsTrigger())
                continue;

            const auto center = collider->GetCenter();
            const auto centeredOrigin = localOrigin - center;
            float distance = 0.0f;
            Maths::Vector3 localNormal{};
            bool hit = false;
            using Shape = NLS::Engine::PhysicsColliderComponent::EColliderShape;
            switch (collider->GetShape())
            {
                case Shape::BOX:
                    hit = RayVsAxisBox(centeredOrigin, localDirection, collider->GetSize(), distance, localNormal);
                    break;
                case Shape::SPHERE:
                    hit = RayVsSphereExact(centeredOrigin, localDirection, collider->GetRadius(), distance, localNormal);
                    break;
                case Shape::CAPSULE:
                    hit = RayVsCapsule(
                        centeredOrigin, localDirection, collider->GetRadius(), collider->GetHalfHeight(), distance, localNormal);
                    break;
                case Shape::CYLINDER:
                    hit = RayVsFiniteCylinder(
                        centeredOrigin, localDirection, collider->GetRadius(), collider->GetHalfHeight(), distance, localNormal);
                    break;
                default:
                    // Collision-mesh and shape-asset colliders are not raycast for placement;
                    // the grid-plane fallback below covers them like the no-hit path.
                    break;
            }
            if (!hit || distance <= 0.0f || distance >= maxDistance)
                continue;
            if (best.has_value() && distance >= best->distance)
                continue;

            const auto localPoint = centeredOrigin + localDirection * distance + center;
            auto worldNormal = TransformPlacementDirection(normalMatrix, localNormal);
            const float normalLength = worldNormal.Length();
            if (normalLength < Maths::SMALL_NUMBER)
                continue;
            worldNormal = worldNormal * (1.0f / normalLength);
            best = ScenePlacementHit{TransformPlacementPoint(worldMatrix, localPoint), worldNormal, distance};
        }
    }
    return best;
}

float PlacementGeometryMinDot(const NLS::Engine::GameObject& root, const Maths::Vector3& normal)
{
    float minimum = std::numeric_limits<float>::infinity();
    std::vector<const NLS::Engine::GameObject*> pending{&root};
    while (!pending.empty())
    {
        const auto* object = pending.back();
        pending.pop_back();
        if (!object)
            continue;
        if (const auto* transform = object->GetTransform())
            minimum = (std::min)(minimum, Maths::Vector3::Dot(transform->GetWorldPosition(), normal));
        for (auto* child : object->GetChildren())
            pending.push_back(child);
    }
    return minimum;
}
} // namespace

std::optional<Maths::Vector3> SceneView::ResolveActivePrefabDragPlacement(
    const Maths::Vector2& mousePosition) const
{
    NLS_PROFILE_NAMED_SCOPE("SceneView::ResolveDragPlacement");
#if defined(NLS_ENABLE_TEST_HOOKS)
    if (m_activePrefabDragPlacementOverrideForTesting.has_value())
        return m_activePrefabDragPlacementOverrideForTesting;
#endif
    if (m_camera.transform == nullptr)
        return std::nullopt;

    const auto localPosition = GetLocalViewPosition(mousePosition);
    const auto [safeWidth, safeHeight] = GetSafeSize();
    if (!localPosition.has_value() || safeWidth == 0u || safeHeight == 0u)
        return m_camera.GetPosition() + m_camera.transform->GetWorldForward() * kSceneViewPrefabDragFallbackDistance;

    const auto ray = BuildSceneViewPlacementRay(m_camera, *localPosition, {static_cast<float>(safeWidth), static_cast<float>(safeHeight)});

    std::optional<Maths::Vector3> placed;
    auto placementNormal = m_is2D ? Maths::Vector3::Forward : Maths::Vector3::Up;
    const NLS::Engine::Scene* scene = GetScene();
    if (!m_is2D && scene != nullptr)
    {
        if (const auto hit = RaycastSceneCollidersForPlacement(ray, *scene, m_activeDraggedPrefabRoot, m_camera.GetFar()))
        {
            placed = hit->point;
            placementNormal = hit->normal;
        }
    }

    if (!placed.has_value())
    {
        const float denominator = Maths::Vector3::Dot(ray.direction, placementNormal);
        if (std::fabs(denominator) > Maths::SMALL_NUMBER)
        {
            const float distanceToGround = -Maths::Vector3::Dot(ray.origin, placementNormal) / denominator;
            if (distanceToGround > 0.0f && distanceToGround < m_camera.GetFar())
                placed = ray.origin + ray.direction * distanceToGround;
        }
    }

    bool altDown = false;
    if (EDITOR_CONTEXT(inputManager))
    {
        const auto keys = EDITOR_CONTEXT(inputManager)->GetInputSystem().GetDirectButtons(NLS::Input::DeviceKind::Keyboard);
        const auto keyDown = [&keys](const NLS::Windowing::EKey key)
        {
            const auto index = static_cast<size_t>(key);
            return index < keys.size() && keys[index];
        };
        altDown = keyDown(NLS::Windowing::EKey::KEY_LEFT_ALT) || keyDown(NLS::Windowing::EKey::KEY_RIGHT_ALT);
    }

    Maths::Vector3 result {};
    bool geometryOffsetApplied = false;
    if (placed.has_value())
    {
        result = *placed;
        if (m_currentPivot != SceneViewGizmoPivot::Center || m_activeDraggedPrefabRoot == nullptr)
        {
            // Pivot mode (and no proxy yet): the point itself is the placement.
        }
        else if (auto* transform = m_activeDraggedPrefabRoot->GetTransform())
        {
            const float geometryMinDot = PlacementGeometryMinDot(*m_activeDraggedPrefabRoot, placementNormal);
            if (std::isfinite(geometryMinDot))
            {
                const float offset = Maths::Vector3::Dot(transform->GetWorldPosition(), placementNormal) - geometryMinDot;
                result = *placed + placementNormal * offset;
                geometryOffsetApplied = offset != 0.0f;
            }
        }
    }
    else
    {
        // Fallback: distance grows as FOV narrows so the dragged object does not appear
        // implausibly close at low field-of-view values.
        const float clampedFov = (std::clamp)(m_camera.GetFov(), 4.0f, 60.0f);
        const float fovFactor = (60.0f - clampedFov) / 56.0f;
        const float distance = std::pow(fovFactor, 6.0f) * 110.0f + 10.0f;
        result = ray.origin + ray.direction * distance;
    }

    if (altDown && m_activeDraggedPrefabRootLocalOffset.has_value())
    {
        if (geometryOffsetApplied && placed.has_value())
            result = *placed;
        result += *m_activeDraggedPrefabRootLocalOffset;
    }

    if (m_is2D && m_activeDraggedPrefabRootWorldPosition.has_value())
        result.z = m_activeDraggedPrefabRootWorldPosition->z;

    return result;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
SceneView::PrefabDragProxySceneViewLoopValidation
SceneView::ValidatePrefabDragProxySceneViewLoopForTesting(
    const NLS::Editor::EditorAssetDragPayload& payload,
    const std::vector<Maths::Vector3>& placements)
{
    PrefabDragProxySceneViewLoopValidation validation;
    const auto previousPlacementOverride = m_activePrefabDragPlacementOverrideForTesting;
    const bool previousPreloadDisabled = m_disableActivePrefabDragPreloadForTesting;

    CancelActivePrefabDragInstance();
    m_disableActivePrefabDragPreloadForTesting = true;

    for (const auto& placement : placements)
    {

        m_activePrefabDragPlacementOverrideForTesting = placement;
        HandleViewportAssetDragDrop(&payload, false);

        validation.dragLoopExercised = validation.dragLoopExercised ||
            m_activeDraggedPrefabPayload.has_value();
        validation.payloadAcceptedBeforeDelivery = validation.payloadAcceptedBeforeDelivery || m_activeDraggedPrefabPayload.has_value();

        const auto descriptor = BuildSceneViewPrefabDragProxyDescriptor(
            m_activeDraggedPrefabPlacement,
            m_activeDraggedPrefabPayload.has_value(),
            m_activeDraggedPrefabRoot,
            m_activeDraggedPrefabAssetType);
        if (!descriptor.has_value())
        {
            validation.followedPlacement = false;
            continue;
        }

        validation.followedPlacement = validation.followedPlacement &&
            descriptor->position.x == placement.x &&
            descriptor->position.y == placement.y &&
            descriptor->position.z == placement.z;
        validation.descriptorPlacements.push_back(descriptor->position);
    }

    validation.sceneRootCreatedByProxy = m_activeDraggedPrefabRoot != nullptr;
    CancelActivePrefabDragInstance();
    m_activePrefabDragPlacementOverrideForTesting = previousPlacementOverride;
    m_disableActivePrefabDragPreloadForTesting = previousPreloadDisabled;
    return validation;
}
#endif

void SceneView::EnsureRenderer()
{
    if (m_renderer != nullptr)
        return;
    if (!IsSceneRendererAvailable())
        return;

    NLS_LOG_INFO("[Startup] Creating Scene View renderer");
    m_renderer = std::make_unique<DebugSceneRenderer>(*EDITOR_CONTEXT(driver));
}

void SceneView::ApplyViewSettings()
{
    const auto& viewSettings = EditorSettings::GetViewSettingsObject();
    const auto& sceneSettings = EditorSettings::GetSceneViewSettingsObject();
    m_cameraController.SetNavigationOptions(sceneSettings.cameraEasing, sceneSettings.cameraAcceleration,
        sceneSettings.cameraMinSpeed, sceneSettings.cameraMaxSpeed, sceneSettings.cameraEasingDuration,
        sceneSettings.cameraAccelerationSpeed, sceneSettings.cameraSpeedModifier);
    m_cameraController.SetSpeed(viewSettings.sceneViewCameraSpeed);
    m_camera.SetFov(std::clamp(sceneSettings.cameraFov, 1.0f, 179.0f));
    if (sceneSettings.cameraDynamicClipping)
    {
        const float extent = std::max({1.0f, m_cameraFocus.focusDistance,
            m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC ? m_camera.GetSize() : 0.0f});
        m_camera.SetFar(std::max(1000.0f, extent * 100.0f));
        m_camera.SetNear(std::max(0.001f, m_camera.GetFar() / 100000.0f));
    }
    else
    {
        m_camera.SetNear(std::max(0.001f, sceneSettings.cameraNear));
        m_camera.SetFar(std::max(m_camera.GetNear() + 0.01f, sceneSettings.cameraFar));
    }
    m_gridColor = Maths::Vector3(
        viewSettings.sceneViewGrid.r,
        viewSettings.sceneViewGrid.g,
        viewSettings.sceneViewGrid.b);
    m_camera.SetClearColor(Maths::Vector3(
        viewSettings.sceneViewBackground.r,
        viewSettings.sceneViewBackground.g,
        viewSettings.sceneViewBackground.b));
}

void SceneView::UpdateCameraInputContext()
{
    const Maths::Vector2 mousePosition = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(EDITOR_CONTEXT(inputManager)->GetMousePosition());
    const bool shortcutsWindowOpen = DoesShortcutSettingsWindowBlockSceneInput() || IsToolbarInteractionActive();
    const bool viewportInputAvailable = HasViewportImageInputBounds();
    auto& input = *EDITOR_CONTEXT(inputManager);
    const bool navigationPress = GetEditorInputState(EditorInputAction::CameraFly).pressed ||
        GetEditorInputState(EditorInputAction::CameraPan).pressed || GetEditorInputState(EditorInputAction::CameraOrbit).pressed;
    const auto* focusedPanel = EDITOR_EXEC(GetPanelsManager()).GetRegistry().GetFocused();
    const bool anyWidgetActive = focusedPanel && focusedPanel->HasPointerCapture();
    const bool mouseOverSceneView = viewportInputAvailable && IsMouseHoveringView(mousePosition);
    if (!shortcutsWindowOpen && mouseOverSceneView && navigationPress && !anyWidgetActive) Focus();
    const bool sceneViewActive = !shortcutsWindowOpen && (IsFocused() || mouseOverSceneView);
    if ((m_rectDrag || m_transformDrag) && (!input.HasFocusedWindow() || !IsOpened()))
        CancelGizmoEditSession();
    if (m_selectionGesture && (!input.HasFocusedWindow() || !IsOpened())) CancelSceneSelectionGesture(true);
    const bool blockCameraInput = m_rectDrag || m_transformDrag || ShouldSceneViewBlockCameraInput(shortcutsWindowOpen, anyWidgetActive, mouseOverSceneView, focusedPanel && focusedPanel->WantsTextInput());
    const bool sceneViewInputContextActive = sceneViewActive && !(anyWidgetActive && !mouseOverSceneView);
    m_cameraController.SetInputBlocked(!IsOpened() || blockCameraInput || (m_selectionGesture && !m_selectionGesture->waitingForPick));
    if (shortcutsWindowOpen)
    {
        m_cameraController.ResetMouseInteractionState();
        m_gizmoInteraction = {};
        m_pendingClickPickRenderPos.reset();
        m_pendingClickPickingSignature.reset();
        m_pendingClickMinReadablePickingFrameSerial = 0u;
        m_highlightedGameObject = nullptr;
        m_hasPickingSample = false;
    }
    EnsureCameraFocus();
    m_cameraController.SetFocusState(&m_cameraFocus);
    m_cameraController.SetInputActive(sceneViewInputContextActive);
    if (HasViewportImageBounds())
    {
        const auto imageMin = GetViewportImageMin();
        const auto imageMax = GetViewportImageMax();
        m_cameraController.SetViewportHeight(std::max(1.0f, imageMax.y - imageMin.y));
    }
}

void SceneView::RefreshCameraInputAfterUi()
{
    UpdateCameraInputContext();
    m_cameraController.RefreshPointerCaptureAfterUi();
}

void SceneView::Update(float p_deltaTime)
{
    if (NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTaskCount() == 0u)
        m_hasRenderedSceneLoadResourcePlaceholder = false;
    const auto previousCameraPosition = m_camera.GetPosition();
    const auto previousCameraRotation = m_camera.GetRotation();
    const float previousCameraSize = m_camera.GetSize();
    UpdateCameraInputContext();

    AViewControllable::Update(p_deltaTime);
    // The host already routes external drags each frame, including a stationary pointer.
    if (m_activeDraggedPrefabPayload && !m_externalAssetDragLocalPointer)
        UpdateActivePrefabDragInstance(*m_activeDraggedPrefabPayload);
    m_cameraMovedForPresentation = HasSceneViewCameraMotionForPresentation(
        previousCameraPosition,
        previousCameraRotation,
        m_camera.GetPosition(),
        m_camera.GetRotation());
    m_cameraMovedForPresentation |= previousCameraSize != m_camera.GetSize();
    if (ShouldLogSceneCameraInputDiagnostics())
    {
        const auto mousePosition = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(EDITOR_CONTEXT(inputManager)->GetMousePosition());
        const bool shortcutsWindowOpen = DoesShortcutSettingsWindowBlockSceneInput() || IsToolbarInteractionActive();
        const bool mouseOverSceneView = HasViewportImageInputBounds() && IsMouseHoveringView(mousePosition);
        const bool sceneViewActive = !shortcutsWindowOpen && (IsFocused() || IsHovered() || mouseOverSceneView);
        const bool blockCameraInput = m_cameraController.IsInputBlocked();
        std::ostringstream stream;
        stream << "dt=" << p_deltaTime
            << " focused=" << IsFocused()
            << " hovered=" << IsHovered()
            << " mouseOver=" << mouseOverSceneView
            << " hasBounds=" << HasViewportImageBounds()
            << " active=" << sceneViewActive
            << " blockCamera=" << blockCameraInput
            << " shortcutsBlocked=" << shortcutsWindowOpen
            << " cameraControl=" << IsCameraControlActive()
            << " moved=" << m_cameraMovedForPresentation
            << " mouse=(" << mousePosition.x << "," << mousePosition.y << ")"
            << " pos=(" << m_camera.GetPosition().x << "," << m_camera.GetPosition().y << "," << m_camera.GetPosition().z << ")"
            << " rot=(" << m_camera.GetRotation().x << "," << m_camera.GetRotation().y << "," << m_camera.GetRotation().z << "," << m_camera.GetRotation().w << ")";
        LogSceneCameraInputDiagnostics(stream.str());
    }
}

EGizmoOperation SceneView::GetCurrentGizmoOperation() const
{
    return m_currentOperation;
}

void SceneView::SetCurrentGizmoOperation(const EGizmoOperation p_operation)
{
    if (m_currentOperation == p_operation) return;
    CancelGizmoEditSession();
    if (m_savedRectSpace)
    {
        m_currentSpace = *m_savedRectSpace;
        m_savedRectSpace.reset();
    }
    if (p_operation == EGizmoOperation::RECT)
    {
        m_savedRectSpace = m_currentSpace;
        m_currentSpace = SceneViewGizmoSpace::Local;
    }
    m_currentOperation = p_operation;
    m_cameraController.SetSceneNavigationMode(p_operation == EGizmoOperation::VIEW, m_rotationLocked);
    InvalidateStaticFrameCache();
}

SceneViewGizmoPivot SceneView::GetCurrentGizmoPivot() const
{
    return m_currentPivot;
}

void SceneView::SetCurrentGizmoPivot(const SceneViewGizmoPivot p_pivot)
{
    if (m_gizmoEditSession && m_currentPivot != p_pivot) CancelGizmoEditSession();
    m_currentPivot = p_pivot;
}

void SceneView::ToggleCurrentGizmoPivot()
{
    SetCurrentGizmoPivot(ToggleGizmoPivot(m_currentPivot));
}

SceneViewGizmoSpace SceneView::GetCurrentGizmoSpace() const
{
    return m_currentSpace;
}

void SceneView::SetCurrentGizmoSpace(const SceneViewGizmoSpace p_space)
{
    if (m_currentOperation == EGizmoOperation::RECT) return;
    if (m_gizmoEditSession && m_currentSpace != p_space) CancelGizmoEditSession();
    m_currentSpace = p_space;
}

void SceneView::ToggleCurrentGizmoSpace()
{
    SetCurrentGizmoSpace(ToggleGizmoSpace(m_currentSpace));
}

void SceneView::MoveGridToHandle()
{
    auto* active = EDITOR_EXEC(GetSelectedGameObject());
    if (!active || !active->GetTransform())
        return;
    const auto selected = EDITOR_EXEC(GetSelectedGameObjects());
    const auto model = selected.size() > 1 ? BuildSceneSelectionGizmoMatrix(selected, *active, m_currentPivot, m_currentSpace) : FromGizmoMatrix(GetGameObjectWorldGizmoMatrix(*active, m_currentPivot));
    const auto handle = Maths::Matrix4::GetColumn(model, 3);
    EditorSettings::GetSceneToolSettingsObject().gridOrigin = {handle.x, handle.y, handle.z};
    SaveSceneToolbarSettings();
    InvalidateStaticFrameCache();
}

void SceneView::AlignSelectionToGrid(const uint8_t axes)
{
    if (!NLS::Core::ServiceLocator::Contains<EditorUndoService>() || m_gizmoEditSession)
        return;
    auto& undo = NLS::Core::ServiceLocator::Get<EditorUndoService>();
    if (undo.HasActiveEditSession())
        return;
    const auto grid = SceneGrid::FromSettings(EditorSettings::GetSceneToolSettingsObject(), m_is2D);
    const auto roots = GetSceneSelectionRoots(EDITOR_EXEC(GetSelectedGameObjects()));
    UndoCommandInfo info;
    info.label = "Align Selection to Grid";
    info.sourceModule = "Scene View";
    std::vector<SceneViewGroupTransformEntry> entries;
    for (auto* object : roots)
    {
        const auto before = ReadSceneViewTransform(*object);
        if (!before)
            return;
        const auto world = object->GetTransform()->GetWorldPosition();
        const auto aligned = grid.Align(world, axes);
        if (aligned == world)
            continue;
        auto after = *before;
        auto* parent = object->GetParent();
        after.localPosition = aligned;
        if (parent && parent->GetTransform())
        {
            const auto inverseParent = Maths::Matrix4::Inverse(parent->GetTransform()->GetWorldMatrix());
            const auto local = inverseParent * Maths::Vector4(aligned, 1.0f);
            after.localPosition = {local.x, local.y, local.z};
        }
        if (!std::isfinite(after.localPosition.x) || !std::isfinite(after.localPosition.y) || !std::isfinite(after.localPosition.z))
            return;
        auto target = CaptureSceneViewGizmoTarget(*object, BuildSceneViewUndoScope(*object));
        if (!target)
            return;
        if (entries.empty())
            info.scopes = {target->object.GetScope()};
        info.affected.push_back(target->object.GetAffectedKey());
        entries.push_back({*target, *before, after, {}});
    }
    if (entries.empty())
        return;
    info.estimatedBytes = entries.size() * sizeof(SceneViewGroupTransformEntry);
    (void)undo.Execute(std::make_unique<SceneViewGroupTransformCommand>(std::move(info), std::move(entries)));
    InvalidateStaticFrameCache();
}

void SceneView::InitFrame()
{
    AViewControllable::InitFrame();

    if (m_renderer->GetDistanceFieldDebugSettings().visualization != m_distanceFieldDebug.visualization)
        m_renderer->SetDistanceFieldDebugSettings(m_distanceFieldDebug);

    auto grid = m_renderer->GetDescriptor<GridRenderPass::GridDescriptor>();
    const auto& sceneSettings = EditorSettings::GetSceneViewSettingsObject();
    grid.enabled = sceneSettings.showGrid;
    grid.planarXY = m_is2D;
    grid.grid = SceneGrid::FromSettings(EditorSettings::GetSceneToolSettingsObject(), m_is2D);
    m_renderer->RemoveDescriptor<GridRenderPass::GridDescriptor>();
    m_renderer->AddDescriptor<GridRenderPass::GridDescriptor>(std::move(grid));

    auto* debugRenderer = dynamic_cast<DebugSceneRenderer*>(m_renderer.get());
    if (debugRenderer == nullptr)
        return;

    Engine::GameObject* selectedGameObject = nullptr;

    if (EDITOR_EXEC(IsAnyGameObjectSelected()))
    {
        selectedGameObject = EDITOR_EXEC(GetActiveGameObject());
    }

    m_requestPickingFrameForClick = ShouldRequestHitProxyPickingFrameForClick(
        EDITOR_CONTEXT(inputManager)->IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT),
        m_pendingClickPickRenderPos.has_value(),
        m_pendingClickPickingSignature.has_value());
    m_requestPickingFrame = ShouldRequestPickingFrame();
    if (!m_requestPickingFrame)
        m_requestPickingFrameForClick = false;
    debugRenderer->AddDescriptor<DebugSceneRenderer::DebugSceneDescriptor>({m_highlightedGameObject,
                                                                            selectedGameObject,
                                                                            m_requestPickingFrame,
                                                                            nullptr,
                                                                            m_requestPickingFrameForClick,
                                                                            kSceneViewHoverPickingVisibleDrawBudget,
                                                                            m_pendingClickMinReadablePickingFrameSerial,
                                                                            BuildSceneViewPrefabDragProxyDescriptor(
                                                                                m_activeDraggedPrefabPlacement,
                                                                                m_activeDraggedPrefabPayload.has_value(),
                                                                                m_activeDraggedPrefabRoot,
                                                                                m_activeDraggedPrefabAssetType),
                                                                            BuildSceneViewDebugDrawSettings(sceneSettings),
                                                                            sceneSettings.showSelectionOutline,
                                                                            EDITOR_EXEC(GetSelectedGameObjects())});
}

Engine::Scene* SceneView::GetScene()
{
    if (EDITOR_CONTEXT(activePrefabStage).has_value() && EDITOR_CONTEXT(activePrefabStage)->stageScene)
        return EDITOR_CONTEXT(activePrefabStage)->stageScene.get();

    return m_sceneManager.GetCurrentScene();
}

Engine::BaseSceneRenderer::SceneDescriptor SceneView::CreateSceneDescriptor()
{
    auto descriptor = AViewControllable::CreateSceneDescriptor();
    const auto& viewSettings = EditorSettings::GetSceneViewSettingsObject();
    // Skybox visibility is its own Scene View setting.  Keep it independent of
    // the optional effects toggle so disabling particles/post effects does not
    // silently turn the shaded viewport background black.
    descriptor.includeSkyboxes = viewSettings.showSkybox;
    SceneVisibilityState* visibility = GetScene() ? &GetSceneVisibilityState(*GetScene()) : nullptr;
    std::vector<int32_t> objectIds;
    if (const auto* scene = GetScene())
        for (auto* object : scene->GetGameObjects()) if (object) objectIds.push_back(object->GetInstanceID());
    if (visibility != nullptr)
    {
        descriptor.viewOptions.hiddenObjectIds = visibility->CaptureHiddenIds(objectIds, viewSettings.sceneVisibility);
        // Search filtering is independent from the Visibility toggle: a query always narrows the
        // viewport.
        const auto searchHidden = visibility->CaptureSearchHiddenIds(objectIds);
        descriptor.viewOptions.hiddenObjectIds.insert(descriptor.viewOptions.hiddenObjectIds.end(),
                                                      searchHidden.begin(),
                                                      searchHidden.end());
    }
    if (viewSettings.showSelectionWire)
        for (auto* selected : GetSceneSelectionRoots(EDITOR_EXEC(GetSelectedGameObjects())))
        {
            const auto collect = [&](const auto& self, const Engine::GameObject& object) -> void
            {
                descriptor.viewOptions.selectionWireIds.push_back(object.GetInstanceID());
                for (const auto* child : object.GetChildren()) if (child) self(self, *child);
            };
            collect(collect, *selected);
            std::sort(descriptor.viewOptions.selectionWireIds.begin(), descriptor.viewOptions.selectionWireIds.end());
            descriptor.viewOptions.selectionWireIds.erase(std::unique(descriptor.viewOptions.selectionWireIds.begin(), descriptor.viewOptions.selectionWireIds.end()), descriptor.viewOptions.selectionWireIds.end());
        }
    descriptor.viewOptions.postProcessing = viewSettings.effectsEnabled && viewSettings.postProcessing;
    ApplySceneViewDrawMode(GetToolbarState().drawMode, descriptor.viewOptions);
    descriptor.viewOptions.debugParameters = m_drawModeParameters;
    descriptor.viewOptions.previewLighting = !viewSettings.sceneLighting;
    descriptor.viewOptions.includeParticles = viewSettings.effectsEnabled && viewSettings.showParticles;
    const auto& viewColors = EditorSettings::GetViewSettingsObject();
    descriptor.viewOptions.backgroundColor = {viewColors.sceneViewBackground.r, viewColors.sceneViewBackground.g,
        viewColors.sceneViewBackground.b, 1.0f};
    const size_t pendingSceneLoadResourceTasks =
        NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTaskCount();
    const size_t visibleSceneLoadResourceObjects =
        NLS::Editor::GetVisibleSceneLoadRendererResourceResolutionObjectCount();
    if (pendingSceneLoadResourceTasks == 0u)
        m_hasRenderedSceneLoadResourcePlaceholder = false;

    descriptor.skipSceneDrawables =
        ShouldSkipSceneViewSceneDrawablesForPendingSceneLoadResources(
            pendingSceneLoadResourceTasks,
            m_hasRenderedSceneLoadResourcePlaceholder,
            visibleSceneLoadResourceObjects);
    descriptor.suppressVisibleMaterialTextureRequests =
        pendingSceneLoadResourceTasks > 0u;
    const bool wireframe = descriptor.viewOptions.geometryMode == Engine::SceneGeometryDrawMode::Wireframe;
    const bool overdraw = descriptor.viewOptions.debugMode == Engine::SceneDisplayDebugMode::Overdraw;
    descriptor.suppressHZBOcclusion = pendingSceneLoadResourceTasks > 0u || wireframe || overdraw || !viewSettings.cameraOcclusionCulling;
    descriptor.suppressLightGridCompute =
        ShouldSuppressSceneViewLightGridComputeForPendingSceneLoadResources(
            pendingSceneLoadResourceTasks,
            descriptor.skipSceneDrawables);
    descriptor.allowDefaultMaterialForUnresolvedExplicitMaterials =
        pendingSceneLoadResourceTasks > 0u;
    descriptor.trustSceneRenderContentRevision = ShouldTrustSceneViewRenderContentRevision(
        m_activeDraggedPrefabPayload.has_value(),
        m_activeDraggedPrefabRoot != nullptr);
    if (descriptor.skipSceneDrawables)
        m_hasRenderedSceneLoadResourcePlaceholder = true;
    return descriptor;
}

bool SceneView::ShouldUseStaticFrameCache() const
{
    // Scene render revisions are part of the cache key and are raised by
    // render-affecting component changes, including runtime script updates.
    const bool distanceFieldRequired = m_distanceFieldDebug.forceRebuild ||
        m_distanceFieldDebug.visualization != Render::DistanceFieldVisualization::Off ||
        (m_renderer && m_renderer->IsDistanceFieldSamplingRequired());
    if (distanceFieldRequired && Render::DistanceFieldSystem::HasPendingWork()) return false;
    if (m_distanceFieldDebug.visualization != Render::DistanceFieldVisualization::Off)
    {
        const auto* renderer = dynamic_cast<Engine::BaseSceneRenderer*>(m_renderer.get());
        return renderer && renderer->GetDistanceFieldStats().CanReuseVisualization();
    }
    return (EditorSettings::GetRenderingSettingsObject().enableSceneViewStaticFrameCache ||
            !EditorSettings::GetSceneViewSettingsObject().effectsEnabled ||
            !EditorSettings::GetSceneViewSettingsObject().alwaysRefresh);
}

uint64_t SceneView::BuildStaticFrameCacheKey(
    const Render::Camera& camera,
    const Engine::Scene& scene,
    const uint16_t width,
    const uint16_t height) const
{
    const uint64_t baseKey = AViewControllable::BuildStaticFrameCacheKey(camera, scene, width, height);

    uint64_t highlightKey = BeginSceneViewCacheSegment(1u);
    HashSceneViewCachePointer(highlightKey, m_highlightedGameObject);

    uint64_t gizmoKey = BeginSceneViewCacheSegment(2u);
    HashSceneViewCacheValue(gizmoKey, static_cast<uint64_t>(m_currentOperation));
    HashSceneViewCacheValue(gizmoKey, static_cast<uint64_t>(m_currentPivot));
    HashSceneViewCacheValue(gizmoKey, static_cast<uint64_t>(m_currentSpace));
    HashSceneViewCacheValue(gizmoKey, m_gizmoInteraction.isHovered ? 1u : 0u);
    HashSceneViewCacheValue(gizmoKey, m_gizmoInteraction.isUsing ? 1u : 0u);
    HashSceneViewCacheValue(gizmoKey, m_gizmoInteraction.isViewHovered ? 1u : 0u);
    HashSceneViewCacheValue(gizmoKey, m_gizmoInteraction.isViewUsing ? 1u : 0u);

    uint64_t focusKey = BeginSceneViewCacheSegment(3u);
    HashSceneViewCacheValue(focusKey, m_cameraFocus.hasFocus ? 1u : 0u);
    HashSceneViewCacheFloat(focusKey, m_cameraFocus.focusDistance);
    HashSceneViewCacheVector3(focusKey, m_cameraFocus.focusPoint);

    uint64_t selectionKey = BeginSceneViewCacheSegment(4u);
    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
    {
        HashSceneViewCacheValue(selectionKey, EDITOR_EXEC(IsAnyGameObjectSelected()) ? 1u : 0u);
        HashSceneViewCacheValue(selectionKey, NLS::Editor::EditorSelectionService::Get().GetSelection().revision);
        HashSceneViewCacheValue(
            selectionKey,
            EDITOR_EXEC(GetContext()).activePrefabStage.has_value() ? 1u : 0u);
    }

    const size_t pendingSceneLoadResourceTasks =
        NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTaskCount();
    const size_t visibleSceneLoadResourceObjects =
        NLS::Editor::GetVisibleSceneLoadRendererResourceResolutionObjectCount();
    const bool skipSceneDrawables =
        ShouldSkipSceneViewSceneDrawablesForPendingSceneLoadResources(
            pendingSceneLoadResourceTasks,
            m_hasRenderedSceneLoadResourcePlaceholder,
            visibleSceneLoadResourceObjects);
    const uint64_t sceneLoadResourceCacheVersion =
        BuildSceneViewSceneLoadResourceCacheVersion(
            pendingSceneLoadResourceTasks,
            m_hasRenderedSceneLoadResourcePlaceholder,
            visibleSceneLoadResourceObjects);
    uint64_t sceneDrawableKey = BeginSceneViewCacheSegment(5u);
    HashSceneViewCacheValue(sceneDrawableKey, skipSceneDrawables ? 1u : 0u);
    HashSceneViewCacheValue(sceneDrawableKey, sceneLoadResourceCacheVersion);

    m_lastComputedStaticCacheBaseKey = baseKey;
    m_lastComputedStaticCacheHighlightKey = highlightKey;
    m_lastComputedStaticCacheGizmoKey = gizmoKey;
    m_lastComputedStaticCacheFocusKey = focusKey;
    m_lastComputedStaticCacheSelectionKey = selectionKey;
    m_lastComputedStaticCacheSceneLoadResourcesKey = sceneDrawableKey;

    uint64_t seed = 0x51CE71E55EEDCACEull;
    HashSceneViewCacheValue(seed, baseKey);
    HashSceneViewCacheValue(seed, highlightKey);
    HashSceneViewCacheValue(seed, gizmoKey);
    HashSceneViewCacheValue(seed, focusKey);
    HashSceneViewCacheValue(seed, selectionKey);
    HashSceneViewCacheValue(seed, sceneDrawableKey);
    HashSceneViewCacheValue(seed, Render::DistanceFieldSystem::RuntimeRevision());
    HashSceneViewCacheValue(seed, Render::GetDistanceFieldSourceRevision());
    HashSceneViewCacheValue(seed, m_distanceFieldDebugRevision);
    HashSceneViewCacheValue(seed, m_renderer && m_renderer->IsDistanceFieldSamplingRequired());
    if (m_distanceFieldDebug.visualization != Render::DistanceFieldVisualization::Off ||
        (m_renderer && m_renderer->IsDistanceFieldSamplingRequired()))
        HashSceneViewCacheValue(seed, Render::Mesh::GetGlobalSourceArtifactEpoch());
    const auto& toolbar = EditorSettings::GetSceneViewSettingsObject();
    HashSceneViewCacheValue(seed, static_cast<uint64_t>(toolbar.drawMode));
    HashSceneViewCacheFloat(seed, m_drawModeParameters.overdrawMax);
    for (const auto& range : {m_drawModeParameters.albedoRange, m_drawModeParameters.specularRange})
        for (float value : {range.x, range.y, range.z, range.w}) HashSceneViewCacheFloat(seed, value);
    HashSceneViewCacheValue(seed, toolbar.effectsEnabled);
    HashSceneViewCacheValue(seed, toolbar.postProcessing);
    HashSceneViewCacheValue(seed, toolbar.alwaysRefresh);
    HashSceneViewCacheValue(seed, toolbar.sceneVisibility);
    HashSceneViewCacheValue(seed, m_sceneVisibilityRevision);
    HashSceneViewCacheValue(seed, toolbar.cameraOcclusionCulling);
    HashSceneViewCacheValue(seed, toolbar.showGrid);
    const auto grid = SceneGrid::FromSettings(EditorSettings::GetSceneToolSettingsObject(), m_is2D);
    HashSceneViewCacheValue(seed, grid.normal);
    HashSceneViewCacheFloat(seed, grid.opacity);
    for (int i = 0; i < 3; ++i)
    {
        HashSceneViewCacheFloat(seed, grid.spacing[i]);
        HashSceneViewCacheFloat(seed, grid.origin[i]);
    }
    HashSceneViewCacheValue(seed, toolbar.sceneLighting);
    HashSceneViewCacheValue(seed, toolbar.showSkybox);
    HashSceneViewCacheValue(seed, toolbar.showParticles);
    HashSceneViewCacheValue(seed, toolbar.showGizmos);
    HashSceneViewCacheValue(seed, toolbar.showCameras);
    HashSceneViewCacheValue(seed, toolbar.showLights);
    HashSceneViewCacheValue(seed, toolbar.showBounds);
    HashSceneViewCacheValue(seed, toolbar.showCameraIcons);
    HashSceneViewCacheValue(seed, toolbar.showLightIcons);
    HashSceneViewCacheValue(seed, toolbar.icons3D);
    HashSceneViewCacheValue(seed, toolbar.fadeGizmos);
    HashSceneViewCacheFloat(seed, toolbar.gizmoFadeSize);
    HashSceneViewCacheValue(seed, toolbar.showSelectionWire);
    HashSceneViewCacheValue(seed, toolbar.showSelectionOutline);
    HashSceneViewCacheFloat(seed, toolbar.lightBillboardScale);
    HashSceneViewCacheValue(seed, m_is2D);
    return seed;
}

void SceneView::TraceStaticFrameCacheKeyChanged(
    const uint64_t previousKey,
    const uint64_t currentKey) const
{
    (void)previousKey;
    (void)currentKey;

    TraceSceneViewCacheSegmentChange(
        "SceneView::StaticCacheKeyChanged::BaseCameraSceneViewport",
        m_committedStaticCacheBaseKey,
        m_lastComputedStaticCacheBaseKey);
    TraceSceneViewCacheSegmentChange(
        "SceneView::StaticCacheKeyChanged::Highlight",
        m_committedStaticCacheHighlightKey,
        m_lastComputedStaticCacheHighlightKey);
    TraceSceneViewCacheSegmentChange(
        "SceneView::StaticCacheKeyChanged::Gizmo",
        m_committedStaticCacheGizmoKey,
        m_lastComputedStaticCacheGizmoKey);
    TraceSceneViewCacheSegmentChange(
        "SceneView::StaticCacheKeyChanged::Focus",
        m_committedStaticCacheFocusKey,
        m_lastComputedStaticCacheFocusKey);
    TraceSceneViewCacheSegmentChange(
        "SceneView::StaticCacheKeyChanged::Selection",
        m_committedStaticCacheSelectionKey,
        m_lastComputedStaticCacheSelectionKey);
    TraceSceneViewCacheSegmentChange(
        "SceneView::StaticCacheKeyChanged::SceneLoadResources",
        m_committedStaticCacheSceneLoadResourcesKey,
        m_lastComputedStaticCacheSceneLoadResourcesKey);
}

void SceneView::CommitStaticFrameCacheKey(const uint64_t staticFrameCacheKey)
{
    AViewControllable::CommitStaticFrameCacheKey(staticFrameCacheKey);
    m_committedStaticCacheBaseKey = m_lastComputedStaticCacheBaseKey;
    m_committedStaticCacheHighlightKey = m_lastComputedStaticCacheHighlightKey;
    m_committedStaticCacheGizmoKey = m_lastComputedStaticCacheGizmoKey;
    m_committedStaticCacheFocusKey = m_lastComputedStaticCacheFocusKey;
    m_committedStaticCacheSelectionKey = m_lastComputedStaticCacheSelectionKey;
    m_committedStaticCacheSceneLoadResourcesKey = m_lastComputedStaticCacheSceneLoadResourcesKey;
}

bool SceneView::ShouldForceStaticFrameRender() const
{
    if (m_cameraMovedForPresentation || IsCameraControlActive())
        return true;
    if (m_activeDraggedPrefabPayload.has_value())
        return true;
    if (ShouldForceSceneViewStaticFrameRenderForPendingClick(m_pendingClickPickRenderPos.has_value()))
        return true;
    if (ShouldForceSceneViewStaticFrameRenderForPicking(
        ShouldRequestPickingFrame(),
        m_hasPickingSample,
        EDITOR_CONTEXT(inputManager)->IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT) ||
            m_pendingClickPickRenderPos.has_value()))
    {
        return true;
    }
    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
    {
        const auto& diagnostics = EDITOR_EXEC(GetContext()).GetDiagnosticsSettings();
        const bool validationReadbackRequested =
            !diagnostics.editorValidationSceneReadbackOutput.empty() ||
            !diagnostics.editorValidationSceneReadbackSummary.empty();
        if (ShouldForceSceneViewRenderForPendingSceneLoadResources(
                NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTaskCount(),
                validationReadbackRequested))
        {
            return true;
        }

        if (!m_validationReadbackWritten &&
            validationReadbackRequested &&
            NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTaskCount() == 0u)
        {
            return true;
        }
    }
    return false;
}

std::pair<uint16_t, uint16_t> SceneView::ResolveRenderSize(Maths::Vector2 available) const
{
    const auto requested = AView::ResolveRenderSize(available);
    auto* driver = Render::TryGetLocatedDriver();
    if (driver == nullptr || driver->GetActiveGraphicsBackend() != Render::EGraphicsBackend::DX12 || RequiresImmediateRetiredFrameReadback())
        return requested;
    return m_resizePolicy.Resolve(m_lastResolvedViewSize, requested, std::chrono::steady_clock::now());
}

bool SceneView::ShouldDeferRenderFrame() const
{
    const size_t pendingSceneLoadResourceTasks =
        NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTaskCount();
    if (!ShouldDeferSceneViewRenderForPendingSceneLoadResources(pendingSceneLoadResourceTasks))
        return false;

    if (m_lastLoggedDeferredSceneLoadResourceTasks != pendingSceneLoadResourceTasks)
    {
        m_lastLoggedDeferredSceneLoadResourceTasks = pendingSceneLoadResourceTasks;
        NLS_LOG_INFO(
            "[Startup] SceneView deferred render while scene-load renderer resources are pending tasks=" +
            std::to_string(pendingSceneLoadResourceTasks));
    }
    return true;
}

bool SceneView::RequiresSynchronizedRetiredFramePresentation() const
{
    return ShouldSceneViewSynchronizeRetiredFramePresentation();
}

void SceneView::BeforeRenderViewport()
{
    ApplyViewSettings();
    UpdateActiveCameraView();
}

bool SceneView::UpdateViewportLayers(UI::UIElement& root, Maths::Rect viewport, UI::UIElement* live)
{
    if (GetEditorInputState(EditorInputAction::SceneCancel).pressed)
        (void)m_overlayCanvas.DismissTransient();
    HandleGameObjectPicking();

    // The gizmo/box-selection host must be added before the overlay canvas: a full-viewport
    // panel added last is hit-tested first and swallowed every overlay click and drag.
    auto overlayHost = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene-overlays-host");
    UI::UILayoutParams hostLayout;
    hostLayout.mode = UI::UILayoutMode::Absolute;
    // Zero offsets are not pinned by the layout engine, so the host must opt into absolute positioning explicitly.
    hostLayout.positionType = UI::UIPositionType::Absolute;
    hostLayout.offsetMin = {viewport.x, viewport.y};
    hostLayout.size = {viewport.width, viewport.height};
    hostLayout.clipChildren = true;
    overlayHost->SetLayout(hostLayout);
    overlayHost->SetInteractive(false);
    overlayHost->SetFocusable(false);

    auto shape = std::make_unique<UI::Shape>("scene-overlays");
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.positionType = UI::UIPositionType::Absolute;
    layout.offsetMin = GetCurrentViewportImageMin() - Maths::Vector2{m_viewportWindowRect.x, m_viewportWindowRect.y};
    layout.size = GetCurrentViewportImageMax() - GetCurrentViewportImageMin();
    layout.clipChildren = true;
    shape->SetLayout(layout);
    shape->SetInteractive(false);
    const Maths::Rect image{0, 0, layout.size.x, layout.size.y};
    AppendSceneGizmo(*shape, image);
    DrawSceneSelectionGesture(*shape, image);
    const bool track = !HasActiveCameraView() && m_distanceFieldDebug.visualization == Render::DistanceFieldVisualization::Off;
    const auto current = CaptureOverlayState();
    if (track && live && m_drawnOverlayState == current && m_overlayCanvas.CanRetainContent())
    {
        auto* previousImage = dynamic_cast<UI::Image*>(live->FindByName("framebuffer"));
        auto* nextImage = dynamic_cast<UI::Image*>(root.FindByName("framebuffer"));
        auto* previousShape = dynamic_cast<UI::Shape*>(live->FindByName("scene-overlays"));
        if (previousImage && nextImage && previousShape && previousShape->GetAuthoredLayout().size == layout.size && previousShape->GetAuthoredLayout().offsetMin == layout.offsetMin && RefreshOrientationGizmo(*live))
        {
            NLS_PROFILE_NAMED_SCOPE("SceneView::RefreshRetainedLayers");
            (void)previousImage->Synchronize(nextImage->GetOptions());
            if (shape->GetShapePrimitiveCount() || previousShape->GetShapePrimitiveCount())
                previousShape->TakeGeometryFrom(*shape);
            return true;
        }
    }

    NLS_PROFILE_NAMED_SCOPE("SceneView::BuildOverlayLayers");
    overlayHost->AddChild(std::move(shape));
    root.AddChild(std::move(overlayHost));

    AppendDistanceFieldStatus(root, viewport);
    AppendCameraViewOverlay(root, viewport);
    // The overlay canvas is built last: orientation, camera preview and any other registered
    // overlay are placed by the window-owned OverlayCanvas, which also keeps those frames on
    // top of the scene-view interaction layers for input.
    m_overlayCanvas.Build(root, viewport);
    if (track)
    {
        m_drawnOverlayState = current;
        m_drawnOrientation = GetOrientationRotation();
        m_drawnProjection = GetOrientationOrthographicAmount();
    }
    else
        m_drawnOverlayState.reset();
    return false;
}

void SceneView::CancelGizmoEditSession()
{
    m_rectDrag.reset();
    m_transformDrag.reset();
    if (!m_gizmoEditSession.has_value())
    {
        m_gizmoEditTarget.reset();
        m_gizmoEditState.reset();
        return;
    }

    if (NLS::Core::ServiceLocator::Contains<EditorUndoService>())
    {
        auto& undoService = NLS::Core::ServiceLocator::Get<EditorUndoService>();
        static_cast<void>(undoService.CancelEditSession(*m_gizmoEditSession));
    }

    m_gizmoEditSession.reset();
    m_gizmoEditTarget.reset();
    m_gizmoEditState.reset();
}

bool SceneView::BeginGizmoEditSession(Engine::GameObject& object, EGizmoOperation operation)
{
    if (m_gizmoEditSession) return true;
    if (!NLS::Core::ServiceLocator::Contains<EditorUndoService>()) return false;
    const auto selected = EDITOR_EXEC(GetSelectedGameObjects());
    auto state = std::make_shared<SceneViewGizmoEditState>();
    state->operation = operation;
    state->pivot = m_currentPivot;
    state->space = m_currentSpace;
    state->selectionRevision = EditorSelectionService::Get().GetSelection().revision;
    if (selected.size() > 1 && operation != EGizmoOperation::RECT)
    {
        UndoCommandInfo info;
        info.label = "Transform GameObjects"; info.sourceModule = "Scene View";
        info.scopes = {BuildSceneViewUndoScope(object)};
        std::vector<SceneViewGroupTransformEntry> entries;
        for (auto* root : GetSceneSelectionRoots(selected))
        {
            auto target = CaptureSceneViewGizmoTarget(*root, info.scopes.front());
            auto before = ReadSceneViewTransform(*root);
            if (!target || !before) return false;
            const auto* transform = root->GetTransform();
            entries.push_back({*target, *before, *before,
                {transform->GetWorldPosition(), transform->GetWorldRotation(), transform->GetLocalScale()}});
            info.affected.push_back(target->object.GetAffectedKey());
        }
        auto activeTarget = CaptureSceneViewGizmoTarget(object, info.scopes.front());
        if (!activeTarget || entries.empty()) return false;
        info.estimatedBytes = entries.size() * sizeof(SceneViewGroupTransformEntry);
        state->initialModelMatrix = ToGizmoMatrix(BuildSceneSelectionGizmoMatrix(selected, object, m_currentPivot, m_currentSpace));
        auto begin = NLS::Core::ServiceLocator::Get<EditorUndoService>().BeginEditSession({info,
            std::make_unique<SceneViewGroupTransformEdit>(info, std::move(entries), state)});
        if (begin.result.state != UndoRequestState::Completed || !begin.session.IsValid()) return false;
        m_gizmoEditSession.emplace(std::move(begin.session)); m_gizmoEditTarget = activeTarget->object; m_gizmoEditState = std::move(state);
        return true;
    }
    const auto before = ReadSceneViewTransform(object);
    auto target = CaptureSceneViewGizmoTarget(object, BuildSceneViewUndoScope(object));
    if (!before || !target) return false;
    UndoCommandInfo info;
    info.label = operation == EGizmoOperation::RECT ? "Rect Transform" : "Transform";
    info.sourceModule = "Scene View";
    info.scopes = {target->object.GetScope()};
    info.affected = {target->object.GetAffectedKey()};
    info.estimatedBytes = sizeof(SceneViewTransformSnapshot) * 2u;
    const auto targetForPanel = target->object;
    auto begin = NLS::Core::ServiceLocator::Get<EditorUndoService>().BeginEditSession({
        info, std::make_unique<SceneViewTransformEdit>(info, std::move(*target), *before, state)});
    if (begin.result.state != UndoRequestState::Completed || !begin.session.IsValid()) return false;
    m_gizmoEditSession.emplace(std::move(begin.session));
    m_gizmoEditTarget = targetForPanel;
    m_gizmoEditState = std::move(state);
    return true;
}

void SceneView::AfterRenderFrame()
{
    AViewControllable::AfterRenderFrame();
    const bool showingPreview = m_overlayCanvas.IsPopupOpen("camera-preview") || (m_overlayCanvas.IsExpanded("camera-preview") && !m_overlayLayout.IsFolded("camera-preview"));
    auto* target = showingPreview && m_cameraPreviewRenderer ? GetCameraPreviewTarget() : nullptr;
    if (target && (target->GetInstanceID() != m_renderedPreviewCameraId || m_previewFrameCounter++ % 15u == 0u))
    {
        m_cameraPreviewRenderer->SetScene(GetScene());
        m_cameraPreviewRenderer->SetTarget(target);
        const auto previous = m_cameraPreviewRenderer->GetOutputView();
        const auto width = static_cast<uint16_t>((std::min)((std::max)(m_cameraPreviewContentSize.x, 1.0f), 4096.0f));
        const auto height = static_cast<uint16_t>((std::min)((std::max)(m_cameraPreviewContentSize.y, 1.0f), 4096.0f));
        const bool trustSceneRevision = ShouldTrustSceneViewRenderContentRevision(
            m_activeDraggedPrefabPayload.has_value(), m_activeDraggedPrefabRoot != nullptr);
        if (m_cameraPreviewRenderer->RenderPreview(width, height, trustSceneRevision))
        {
            auto* driver = Render::TryGetLocatedDriver();
            const auto view = m_cameraPreviewRenderer->GetOutputView();
            if (driver != nullptr && view != nullptr)
            {
                if (previous != view && m_cameraPreviewTextureId.IsValid())
                {
                    Render::DriverUIAccess::ReleaseUiTextureView(*driver, previous);
                    m_cameraPreviewTextureId = {};
                }
                m_renderedPreviewCameraId = target->GetInstanceID();
                Render::DriverUIAccess::NotifyUiTextureContentChanged(*driver, view);
                if (!m_cameraPreviewTextureId.IsValid())
                    m_cameraPreviewTextureId = Render::DriverUIAccess::RegisterUiTextureView(*driver, view,
                        UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
            }
        }
    }
    TryWriteValidationReadback();
}

void SceneView::TryWriteValidationReadback()
{
    if (m_validationReadbackWritten)
        return;

    const auto& diagnostics = EDITOR_EXEC(GetContext()).GetDiagnosticsSettings();
    if (diagnostics.editorValidationSceneReadbackOutput.empty() &&
        diagnostics.editorValidationSceneReadbackSummary.empty())
    {
        return;
    }

    constexpr uint32_t kValidationReadbackWarmupFrames = 4u;
    if (m_validationReadbackWarmupFrames < kValidationReadbackWarmupFrames)
    {
        ++m_validationReadbackWarmupFrames;
        return;
    }

    if (m_distanceFieldDebug.visualization != Render::DistanceFieldVisualization::Off &&
        (Render::DistanceFieldSystem::HasPendingWork() ||
            EDITOR_CONTEXT(importProgressTracker).HasRunningJobs() ||
            std::any_of(m_distanceFieldBuildAssets.begin(), m_distanceFieldBuildAssets.end(),
                [&](const auto& path) { return DistanceFieldBuildService::IsBuilding(EDITOR_CONTEXT(projectPath),path); })))
        return;
#if defined(NLS_ENABLE_TEST_HOOKS)
    if (const auto* action = std::getenv("NLS_EDITOR_TOOLBAR_VALIDATION_ACTION");
        action && std::string_view(action) == "build-distance-fields" && m_distanceFieldBuildAssets.empty())
        return;
#endif

    const size_t pendingSceneLoadResourceTasks =
        NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTaskCount();
    const size_t visibleSceneLoadResourceObjects =
        NLS::Editor::GetVisibleSceneLoadRendererResourceResolutionObjectCount();
    const bool activeSceneLoadResourceResolution =
        NLS::Editor::HasActiveSceneLoadRendererResourceResolution();
    if (activeSceneLoadResourceResolution ||
        pendingSceneLoadResourceTasks > 0u ||
        visibleSceneLoadResourceObjects > 0u)
    {
        m_validationReadbackObservedSceneLoadResources = true;
    }
    if (ShouldWaitForSceneViewValidationReadbackSceneLoadResources(
            activeSceneLoadResourceResolution,
            pendingSceneLoadResourceTasks,
            visibleSceneLoadResourceObjects))
    {
        m_validationReadbackReadyFrames = 0u;
        m_validationReadbackSceneLoadReadyFrames = 0u;
        return;
    }
    if (ShouldWaitForSceneViewValidationReadbackAfterSceneLoadResources(
            m_validationReadbackObservedSceneLoadResources,
            m_validationReadbackSceneLoadReadyFrames))
    {
        ++m_validationReadbackSceneLoadReadyFrames;
        m_validationReadbackReadyFrames = 0u;
        return;
    }
    if (!diagnostics.editorValidationCreateAsset.empty())
    {
        auto* selectedGameObject = EDITOR_EXEC(GetSelectedGameObject());
        if (selectedGameObject == nullptr || (EditorSettings::GetSceneViewSettingsObject().sceneVisibility && IsObjectHidden(*selectedGameObject)))
        {
            m_validationReadbackReadyFrames = 0u;
            return;
        }

        if (EDITOR_EXEC(GetContext()).importProgressTracker.HasRunningJobs())
        {
            m_validationReadbackReadyFrames = 0u;
            return;
        }

        constexpr uint32_t kStableFramesAfterAssetCreation = 4u;
        if (m_validationReadbackReadyFrames < kStableFramesAfterAssetCreation)
        {
            ++m_validationReadbackReadyFrames;
            return;
        }
    }

    const auto width = static_cast<uint32_t>(m_lastResolvedViewSize.first);
    const auto height = static_cast<uint32_t>(m_lastResolvedViewSize.second);
    if (width == 0u || height == 0u)
        return;

    auto* driver = Render::TryGetLocatedDriver();
    if (driver == nullptr)
        return;

    std::shared_ptr<Render::RHITexture> texture;
    bool usingMetalViewportPreview = false;
#if defined(__APPLE__)
    if (!IsSceneRendererAvailable() && m_outputTextureView != nullptr)
    {
        texture = m_outputTextureView->GetTexture();
        usingMetalViewportPreview = texture != nullptr;
    }
#endif
    if (texture == nullptr)
        texture = m_fbo.GetExplicitTextureHandle();
    if (texture == nullptr ||
        (!usingMetalViewportPreview &&
            !Render::DriverRendererAccess::HasCompletedReadbackTexture(*driver, texture)))
    {
        m_validationReadbackReadyFrames = 0u;
        return;
    }

    if (Render::DriverRendererAccess::IsThreadedRenderingEnabled(*driver) &&
        !Render::DriverRendererAccess::TryDrainThreadedRendering(*driver))
    {
        return;
    }

    std::vector<uint8_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0u);
    const auto readback = Render::DriverRendererAccess::ReadPixelsChecked(
        *driver,
        texture,
        0u,
        0u,
        width,
        height,
        Render::EPixelDataFormat::RGBA,
        Render::EPixelDataType::UNSIGNED_BYTE,
        pixels.data());

    if (!readback.Succeeded())
    {
        NLS_LOG_ERROR("Scene View validation readback failed: " + readback.message);
        m_validationReadbackWritten = true;
        NLS::Editor::CancelSceneLoadRendererResourceResolution();
        EDITOR_CONTEXT(window)->SetShouldClose(true);
        return;
    }

    uint64_t nonBlackPixels = 0u;
    uint64_t nonZeroAlphaPixels = 0u;
    uint64_t rgbSum = 0u;
    uint8_t maxChannel = 0u;
    for (size_t index = 0u; index + 3u < pixels.size(); index += 4u)
    {
        const auto r = pixels[index + 0u];
        const auto g = pixels[index + 1u];
        const auto b = pixels[index + 2u];
        const auto a = pixels[index + 3u];
        if (r != 0u || g != 0u || b != 0u)
            ++nonBlackPixels;
        if (a != 0u)
            ++nonZeroAlphaPixels;
        rgbSum += static_cast<uint64_t>(r) + static_cast<uint64_t>(g) + static_cast<uint64_t>(b);
        maxChannel = std::max(maxChannel, std::max(r, std::max(g, b)));
    }

    const auto pixelCount = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    const double averageRgb = pixelCount > 0u
        ? static_cast<double>(rgbSum) / static_cast<double>(pixelCount * 3u)
        : 0.0;
    const size_t pendingSceneLoadTextureLoads =
        NLS::Editor::GetPendingSceneLoadRendererResourceResolutionTextureLoadCount();
    auto readbackStatus = BuildSceneViewValidationReadbackStatus(
        nonBlackPixels,
        static_cast<uint32_t>(maxChannel),
        pendingSceneLoadTextureLoads);
    if (m_distanceFieldDebug.visualization != Render::DistanceFieldVisualization::Off &&
        m_distanceFieldDebug.channel == Render::DistanceFieldDebugChannel::Surface && maxChannel <= 32u)
        readbackStatus = "empty-distance-field-visualization";

    std::string pngError;
    if (!diagnostics.editorValidationSceneReadbackOutput.empty())
    {
        // The result is not inspected: the PNG writer below reports whether the output could be produced.
        (void)NLS::Core::GetFileSystem().CreatePath(
            std::filesystem::path(diagnostics.editorValidationSceneReadbackOutput).parent_path().string(),
            nullptr);
        if (!Render::WriteMaterialVisualEvidencePng(
            diagnostics.editorValidationSceneReadbackOutput,
            pixels.data(),
            width,
            height,
            4u,
            width * 4u,
            &pngError))
        {
            NLS_LOG_ERROR("Scene View validation PNG write failed: " + pngError);
        }
    }

    std::ostringstream summary;
    summary << "width=" << width << "\n";
    summary << "height=" << height << "\n";
    summary << "pixels=" << pixelCount << "\n";
    summary << "nonBlackPixels=" << nonBlackPixels << "\n";
    summary << "nonZeroAlphaPixels=" << nonZeroAlphaPixels << "\n";
    summary << "averageRgb=" << averageRgb << "\n";
    summary << "maxChannel=" << static_cast<uint32_t>(maxChannel) << "\n";
    summary << "pendingSceneLoadTextureLoads=" << pendingSceneLoadTextureLoads << "\n";
    summary << "readbackStatus=" << readbackStatus << "\n";
    if (m_distanceFieldDebug.visualization != Render::DistanceFieldVisualization::Off)
        if (const auto* renderer = dynamic_cast<Engine::BaseSceneRenderer*>(m_renderer.get()))
        {
            const auto stats = renderer->GetDistanceFieldStats();
            summary << "distanceFieldObjects=" << stats.objects << "\n";
            summary << "distanceFieldBricks=" << stats.residentBricks << "\n";
            summary << "distanceFieldPages=" << stats.residentPages << "\n";
            summary << "distanceFieldFailedLoads=" << stats.failedLoads << "\n";
            summary << "distanceFieldDiagnostic=" << stats.diagnostic << "\n";
        }

    if (readbackStatus == "success")
        NLS_LOG_INFO("Scene View validation readback: " + summary.str());
    else
        NLS_LOG_ERROR("Scene View validation readback failed visual gate: " + summary.str());
    if (!diagnostics.editorValidationSceneReadbackSummary.empty())
    {
        (void)NLS::Core::GetFileSystem().CreatePath(
            std::filesystem::path(diagnostics.editorValidationSceneReadbackSummary).parent_path().string(),
            nullptr);
        std::ofstream output(diagnostics.editorValidationSceneReadbackSummary, std::ios::trunc);
        if (output)
            output << summary.str();
    }

    m_validationReadbackWritten = true;
    NLS::Editor::CancelSceneLoadRendererResourceResolution();
    EDITOR_CONTEXT(window)->SetShouldClose(true);
}

void SceneView::DrawRectTool(UI::Shape& shape, Engine::GameObject& object, const RectToolView& view,
    const bool snapEnabled)
{
    const auto pointer = Scripting::GameInputFrame::Capture(*EDITOR_CONTEXT(inputManager));
    const auto mouse = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(pointer.position);
    constexpr float uiScale = 1.0f;
    std::optional<RectToolFrame> frame;
    RectToolHandle hovered = RectToolHandle::None;

    if (m_rectDrag)
    {
        const auto& initial = m_rectDrag->frame;
        bool environmentChanged = view.min != initial.view.min || view.max != initial.view.max;
        const auto* parent = object.GetParent();
        const auto parentWorld = parent && parent->GetTransform()
            ? parent->GetTransform()->GetWorldMatrix() : Maths::Matrix4::Identity;
        for (int i = 0; i < 16; ++i)
            environmentChanged |= parentWorld.data[i] != initial.target.parentWorld.data[i] ||
                view.viewProjection.data[i] != initial.view.viewProjection.data[i];
        if (environmentChanged || !EDITOR_CONTEXT(inputManager)->HasFocusedWindow() || !IsFocused())
        {
            CancelGizmoEditSession();
            return;
        }
        // The scoped Command cancels after UI routing. External interruption
        // above still cancels immediately, even when Escape arrives with it.
        if (GetEditorInputState(EditorInputAction::SceneCancel).pressed) return;
        m_gizmoInteraction.isUsing = true;
        auto& undoService = NLS::Core::ServiceLocator::Get<EditorUndoService>();
        if (pointer.mouse[0])
        {
            const auto& settings = EditorSettings::GetSceneToolSettingsObject();
            RectToolSnap snap{snapEnabled, settings.translationSnapUnit, settings.rotationSnapUnit, settings.scalingSnapUnit};
            snap.move = settings.MoveSteps();
            if (settings.gridSnapping && !GetEditorInputState(EditorInputAction::SceneSnap).actuated)
                snap.grid = SceneGrid::FromSettings(settings, m_is2D);
            const auto candidate = UpdateRectToolDrag(*m_rectDrag, mouse, snap);
            if (!candidate || !m_gizmoEditState)
            {
                CancelGizmoEditSession();
                return;
            }
            const auto previous = m_gizmoEditState->pendingLocalTransform.value_or(initial.target.transform);
            if (*candidate != previous)
            {
                m_gizmoEditState->pendingLocalTransform = *candidate;
                const auto preview = undoService.PreviewEditSession(*m_gizmoEditSession);
                if (preview.state != UndoRequestState::Completed)
                {
                    CancelGizmoEditSession();
                    return;
                }
            }
            auto visualTarget = initial.target;
            visualTarget.transform = *candidate;
            frame = BuildRectToolFrame(visualTarget, view, initial.pivot, initial.plane);
        }
        else
        {
            const auto commit = undoService.CommitEditSession(*m_gizmoEditSession);
            if (commit.state == UndoRequestState::Completed || !undoService.HasActiveEditSession())
            {
                m_gizmoEditSession.reset();
                CancelGizmoEditSession();
            }
        }
    }

    if (!m_rectDrag)
    {
        frame = BuildRectToolFrame(CaptureRectToolTarget(object), view, m_currentPivot);
        const bool inputAvailable = !!EDITOR_CONTEXT(inputManager)->HasFocusedWindow() && !GetEditorInputState(EditorInputAction::SceneSuspendSelection).actuated &&
            !GetEditorInputState(EditorInputAction::CameraFly).actuated &&
            !GetEditorInputState(EditorInputAction::CameraPan).actuated &&
            !GetEditorInputState(EditorInputAction::CameraOrbit).actuated &&
            !m_gizmoInteraction.isViewHovered && !m_gizmoInteraction.isViewUsing &&
            !m_activeDraggedPrefabPayload && IsMouseHoveringView(mouse);
        if (frame && inputAvailable)
        {
            hovered = HitTestRectTool(*frame, mouse, uiScale);
            m_gizmoInteraction.isHovered = hovered != RectToolHandle::None;
            if (m_gizmoInteraction.isHovered && pointer.mousePressed[0])
            {
                auto drag = BeginRectToolDrag(*frame, hovered, mouse);
                if (drag && BeginGizmoEditSession(object, m_currentOperation))
                {
                    m_rectDrag = std::move(drag);
                    Focus();
                    m_gizmoInteraction.isUsing = true;
                    m_pendingClickPickRenderPos.reset();
                    m_pendingClickPickingSignature.reset();
                }
            }
        }
    }
    if (frame) AppendRectToolOverlay(shape, *frame, hovered,
        m_rectDrag ? m_rectDrag->handle : RectToolHandle::None, mouse, uiScale);
}

void SceneView::AppendSceneGizmo(UI::Shape& shape, Maths::Rect viewport)
{
    m_gizmoInteraction = {};
    const auto input = Scripting::GameInputFrame::Capture(*EDITOR_CONTEXT(inputManager));
    const auto pointer = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(input.position);
    m_gizmoInteraction.isViewHovered = IsPointerOverSceneOverlay(pointer);
    m_gizmoInteraction.isViewUsing = IsCameraControlActive();
    auto* selected = EDITOR_EXEC(GetActiveGameObject());
    auto* undo = NLS::Core::ServiceLocator::Contains<EditorUndoService>() ? &NLS_SERVICE(EditorUndoService) : nullptr;
    if (!selected || !selected->GetTransform() || !undo || DoesEditorModalBlockSceneInput() || IsToolbarInteractionActive())
    {
        CancelGizmoEditSession();
        return;
    }
    if (m_gizmoEditSession && (m_gizmoInteraction.isViewUsing || !undo->HasActiveEditSession() || (m_gizmoEditTarget && !m_gizmoEditTarget->Matches(*selected)) || (m_gizmoEditState && m_gizmoEditState->selectionRevision != EditorSelectionService::Get().GetSelection().revision)))
        CancelGizmoEditSession();

    const auto viewProjection = m_camera.GetProjectionMatrix() * m_camera.GetViewMatrix();
    const auto origin = GetCurrentViewportImageMin();
    const auto end = GetCurrentViewportImageMax();
    const auto mouse = pointer - origin;
    const auto objects = EDITOR_EXEC(GetSelectedGameObjects());
    const auto& tools = EditorSettings::GetSceneToolSettingsObject();
    const bool modifier = GetEditorInputState(EditorInputAction::SceneSnap).actuated;
    const bool snap = EditorSettings::GetSceneViewSettingsObject().snapEnabled || modifier;
    if (m_currentOperation == EGizmoOperation::RECT)
    {
        if (objects.size() != 1) return;
        const RectToolView view{viewProjection, m_camera.GetPosition(), m_camera.GetRotation() * Maths::Vector3::Forward, origin, end, m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC, m_is2D};
        DrawRectTool(shape, *selected, view, snap);
        return;
    }

    const SceneHandleView view{viewProjection, {viewport.width, viewport.height}, m_camera.GetRotation(), m_camera.GetPosition(), m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC};
    if (m_transformDrag)
    {
        if (!EDITOR_CONTEXT(inputManager)->HasFocusedWindow() || !IsFocused() || !m_gizmoEditSession || !m_gizmoEditState
            || ShouldCancelSceneHandleDrag(input.mouse[0], input.mouseReleased[0], false, false))
        {
            CancelGizmoEditSession();
            return;
        }
        const auto& drag = *m_transformDrag;
        const auto grid = SceneGrid::FromSettings(tools, m_is2D);
        const auto move = tools.MoveSteps();
        const bool absolute = tools.gridSnapping && !modifier;
        const auto candidate = UpdateSceneHandleDrag(drag, mouse, snap ? GetSnapValue(drag.operation) : 0.0f, absolute ? &grid : nullptr, snap || absolute ? &move : nullptr);
        if (candidate)
        {
            m_gizmoEditState->pendingModelMatrix = ToGizmoMatrix(*candidate);
            if (undo->PreviewEditSession(*m_gizmoEditSession).state != UndoRequestState::Completed)
            {
                CancelGizmoEditSession();
                return;
            }
        }
        if (ShouldCommitSceneHandleDrag(input.mouseReleased[0], false, false))
        {
            const auto commit = undo->CommitEditSession(*m_gizmoEditSession);
            if (commit.state == UndoRequestState::Completed || !undo->HasActiveEditSession())
            {
                m_gizmoEditSession.reset();
                CancelGizmoEditSession();
            }
        }
        m_gizmoInteraction.isUsing = m_transformDrag.has_value();
    }

    const auto model = objects.size() > 1
        ? BuildSceneSelectionGizmoMatrix(objects, *selected, m_currentPivot, m_currentSpace)
        : FromGizmoMatrix(GetGameObjectWorldGizmoMatrix(*selected, m_currentPivot));
    const auto basis = m_currentSpace == SceneViewGizmoSpace::Local || m_currentOperation == EGizmoOperation::SCALE ? selected->GetTransform()->GetWorldRotation() : Maths::Quaternion::Identity;
    const auto frame = BuildSceneHandleFrame(view, model, basis, m_currentOperation, false);
    if (!frame)
        return;

    std::optional<size_t> hovered;
    if (!m_transformDrag && !m_gizmoInteraction.isViewUsing && !m_gizmoInteraction.isViewHovered && !m_activeDraggedPrefabPayload
        && !GetEditorInputState(EditorInputAction::SceneSuspendSelection).actuated && IsMouseHoveringView(pointer))
    {
        hovered = HitTestSceneHandles(*frame, mouse);
        m_gizmoInteraction.isHovered = hovered.has_value();
        if (hovered && input.mousePressed[0] && input.mouse[0])
        {
            const auto drag = BeginSceneHandleDrag(*frame, *hovered, mouse);
            if (BeginGizmoEditSession(*selected, drag.operation))
            {
                Focus();
                m_transformDrag = drag;
                m_gizmoInteraction.isUsing = true;
                CancelSceneSelectionGesture(false);
            }
        }
    }
    DrawSceneHandles(shape, *frame, hovered, m_transformDrag ? &*m_transformDrag : nullptr);
}

void SceneView::ApplyValidationCameraForwardStep(const float step)
{
    if (m_camera.transform == nullptr)
        return;

    m_validationCameraMotionActive = true;
    m_camera.SetPosition(
        m_camera.GetPosition() +
        m_camera.transform->GetWorldForward() * step);
    m_camera.CacheViewMatrix();
    m_cameraMovedForPresentation = true;
}

void SceneView::SetValidationCameraMotionActive(const bool active)
{
    m_validationCameraMotionActive = active;
}

bool SceneView::IsCameraNavigationActive() const
{
    return IsCameraControlActive();
}

bool SceneView::IsCameraControlActive() const
{
    return m_validationCameraMotionActive || m_cameraController.IsCameraControlActive();
}

void SceneView::EnsureCameraFocus()
{
    m_cameraFocus = EnsureSceneCameraFocus(
        m_cameraFocus,
        m_camera.GetPosition(),
        m_camera.GetRotation() * Maths::Vector3::Forward,
        kSceneViewDefaultFocusDistance);
}

bool IsResizing()
{
    const auto cursor = EDITOR_CONTEXT(window)->GetCursorShape();
    return cursor == Cursor::ECursorShape::HRESIZE || cursor == Cursor::ECursorShape::VRESIZE;
}

std::vector<Engine::GameObject*> SceneView::QueryMarqueeObjects(
    const std::optional<SceneSelectionRect>& rectangle)
{
    std::vector<Engine::GameObject*> result;
    auto* scene = GetScene();
    if (!scene) return result;
    auto matrices = GetViewportOverlayCameraMatrices();
    matrices.view = m_camera.GetViewMatrix();
    matrices.projection = m_camera.GetProjectionMatrix();
    const auto viewProjection = matrices.projection * matrices.view;
    const SceneSelectionRect viewport{GetViewportImageMin(), GetViewportImageMax()};
    const auto& settings = EditorSettings::GetSceneViewSettingsObject();
    const auto collect = [&](auto&& self, Engine::GameObject& object) -> void
    {
        if (object.IsEditorTransient()) return;
        if (object.IsActive() && m_camera.IsLayerVisible(object.GetLayer()) && object.GetTag() != "EditorOnly" &&
            (!settings.sceneVisibility || !IsObjectHidden(object)) && !IsObjectPickingDisabled(object))
        {
            bool hit = false;
            std::array objects{&object};
            if (auto bounds = GetSceneSelectionBounds(objects, false))
            {
                if (!rectangle) hit = true;
                else if (auto projected = ProjectSceneSelectionBounds(*bounds, viewProjection, viewport))
                    hit = projected->Intersects(*rectangle);
            }
            const bool hasIcon = settings.showGizmos && ((settings.showCameraIcons && object.GetComponent<Engine::CameraComponent>()) || (settings.showLightIcons && object.GetComponent<Engine::LightComponent>()));
            if (!hit && hasIcon && object.GetTransform())
            {
                if (!rectangle) hit = true;
                else
                {
                    const auto position = object.GetTransform()->GetWorldPosition();
                    if (auto projected = ProjectSceneSelectionBounds({position, position}, viewProjection, viewport))
                    {
                        const float radius = 18.0f * settings.lightBillboardScale;
                        projected->min.x -= radius; projected->min.y -= radius;
                        projected->max.x += radius; projected->max.y += radius;
                        hit = projected->Intersects(*rectangle);
                    }
                }
            }
            if (hit) result.push_back(&object);
        }
        for (auto* child : object.GetChildren()) if (child) self(self, *child);
    };
    for (auto* object : scene->GetGameObjects()) if (object && !object->HasParent()) collect(collect, *object);
    return result;
}

void SceneView::SelectAll()
{
    CancelSceneSelectionGesture(false);
    EDITOR_EXEC(SelectGameObjects(QueryMarqueeObjects(std::nullopt)));
}

void SceneView::FocusSelection()
{
    const auto objects = EDITOR_EXEC(GetSelectedGameObjects());
    if (objects.empty()) return;
    auto bounds = GetSceneSelectionBounds(objects);
    if (!bounds)
    {
        for (const auto* object : objects)
            if (object->GetTransform())
            {
                const auto position = object->GetTransform()->GetWorldPosition();
                if (!bounds) bounds = SceneSelectionBounds{position, position};
                else for (int axis = 0; axis < 3; ++axis)
                { bounds->min[axis] = (std::min)(bounds->min[axis], position[axis]); bounds->max[axis] = (std::max)(bounds->max[axis], position[axis]); }
            }
    }
    if (!bounds) return;
    const auto center = (bounds->min + bounds->max) * .5f;
    const auto size = bounds->max - bounds->min;
    const float radius = (std::max)(1.f, std::sqrt(size.x * size.x + size.y * size.y + size.z * size.z) * .5f);
    const float distance = radius / (std::max)(.1f, std::sin(m_camera.GetFov() * .00872664626f));
    if (m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC) m_camera.SetSize(radius * 1.2f);
    m_cameraController.MoveToPoint(center, distance * 1.2f);
}

void SceneView::CancelSceneSelectionGesture(const bool restore)
{
    if (restore && m_selectionGesture && GetScene() &&
        m_selectionGesture->scope == BuildSceneViewUndoScope(*GetScene()) &&
        NLS::Editor::EditorSelectionService::Get().GetSelection().revision == m_selectionGesture->expectedRevision)
        NLS::Editor::EditorSelectionService::Get().SetSelection(m_selectionGesture->before);
    m_selectionCapture.Reset();
    m_selectionGesture.reset();
    m_pendingClickPickRenderPos.reset(); m_pendingClickPickingSignature.reset(); m_pendingClickMinReadablePickingFrameSerial = 0;
}

bool SceneView::HasActiveInputGesture() const
{
    return m_rectDrag.has_value() || m_gizmoEditSession.has_value() || m_selectionGesture.has_value();
}

void SceneView::CancelInputGesture()
{
    CancelGizmoEditSession();
    CancelSceneSelectionGesture(true);
}

void SceneView::CompleteSceneClickSelection(Engine::GameObject* object)
{
    if (!m_selectionGesture || !m_selectionGesture->waitingForPick) return;
    auto& service = NLS::Editor::EditorSelectionService::Get();
    const auto gesture = *m_selectionGesture;
    if (!GetScene() || gesture.scope != BuildSceneViewUndoScope(*GetScene()) || service.GetSelection().revision != gesture.expectedRevision)
    { CancelSceneSelectionGesture(false); return; }
    NLS::Editor::InspectorTargetSet picked;
    if (object && object->GetScene() == GetScene() && !object->IsEditorTransient())
        picked.targets.push_back(NLS::Editor::InspectorTargetHandle::FromObject(*object, NLS::Editor::InspectorTargetKind::GameObject));
    auto operation = NLS::Editor::SelectionOperation::Replace;
    if (gesture.action) operation = NLS::Editor::SelectionOperation::Toggle;
    else if (gesture.shift)
    {
        operation = NLS::Editor::SelectionOperation::Add;
        if (!picked.Empty() && gesture.before.Active() && *gesture.before.Active() == picked.targets.front())
            operation = NLS::Editor::SelectionOperation::Remove;
    }
    const auto before = FilterSceneSelection(gesture.before, *GetScene());
    service.SetSelection(NLS::Editor::ComposeSelection(before, std::move(picked), operation));
    CancelSceneSelectionGesture(false);
}

void SceneView::DrawSceneSelectionGesture(UI::Shape& shape, const Maths::Rect viewport)
{
    auto& service = NLS::Editor::EditorSelectionService::Get();
    const auto inputFrame = Scripting::GameInputFrame::Capture(*EDITOR_CONTEXT(inputManager));
    auto* scene = GetScene();
    if (m_selectionGesture && (!scene || !EDITOR_CONTEXT(inputManager)->HasFocusedWindow() || !IsOpened() ||
        m_selectionGesture->scope != BuildSceneViewUndoScope(*scene) ||
        service.GetSelection().revision != m_selectionGesture->expectedRevision ||
        GetEditorInputState(EditorInputAction::SceneSuspendSelection).actuated ||
        GetEditorInputState(EditorInputAction::CameraFly).actuated ||
        GetEditorInputState(EditorInputAction::CameraPan).actuated ||
        GetEditorInputState(EditorInputAction::CameraOrbit).actuated || IsCameraControlActive() || IsToolbarInteractionActive()))
    { CancelSceneSelectionGesture(true); return; }
    if (m_selectionGesture && GetEditorInputState(EditorInputAction::SceneCancel).pressed) return;
    const auto mouse = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(inputFrame.position);
    if (m_selectionCapture.CanBegin(inputFrame.mousePressed[0]) && scene && HasViewportImageBounds() && IsMouseHoveringView(mouse) && !IsPointerOverSceneOverlay(mouse) && !GetEditorInputState(EditorInputAction::SceneSuspendSelection).actuated && !IsCameraControlActive() && !IsToolbarInteractionActive() && !ShouldSuppressScenePicking(m_gizmoInteraction) && !m_activeDraggedPrefabPayload && !m_popupCoversViewport)
    {
        CancelSceneSelectionGesture(false);
        SelectionGesture gesture;
        gesture.drag.start = gesture.drag.current = mouse;
        gesture.before = service.GetSelection(); gesture.expectedRevision = gesture.before.revision;
        gesture.scope = BuildSceneViewUndoScope(*scene);
        m_selectionGesture = std::move(gesture);
        m_selectionCapture.Begin();
    }
    if (!m_selectionGesture) return;
    auto& gesture = *m_selectionGesture;
    if (gesture.waitingForPick)
    {
        if (!m_pendingClickPickRenderPos) CancelSceneSelectionGesture(false);
        return;
    }
    // The gesture stays alive through hot-control mouse ownership; requiring panel focus here
    // aborted every click and drag before it could pick or draw a marquee.
    const auto captureState = m_selectionCapture.Poll(inputFrame.mouse[0], inputFrame.mouseReleased[0]);
    if (captureState == SceneViewSelectionCaptureState::Lost)
    { CancelSceneSelectionGesture(true); return; }
    // Movement past a couple of pixels starts a box selection.
    gesture.drag.Update(mouse, 2.0f);
    gesture.action = GetEditorInputState(EditorInputAction::SceneToggleSelection).actuated;
    gesture.shift = GetEditorInputState(EditorInputAction::SceneAddSelection).actuated;
    if (gesture.drag.marquee)
    {
        const auto min = GetViewportImageMin(), max = GetViewportImageMax();
        const Maths::Vector2 clipped{std::clamp(mouse.x, min.x, max.x), std::clamp(mouse.y, min.y, max.y)};
        const auto rectangle = MakeSceneSelectionRect(gesture.drag.start, clipped);
        const auto objects = QueryMarqueeObjects(rectangle);
        NLS::Editor::InspectorTargetSet candidates;
        for (auto* object : objects) candidates.targets.push_back(NLS::Editor::InspectorTargetHandle::FromObject(*object, NLS::Editor::InspectorTargetKind::GameObject));
        // Control subtracts, Shift adds, otherwise replace.
        const auto selectionType = SceneViewRectSelection::TypeForModifiers(gesture.shift, gesture.action);
        const auto operation = selectionType == RectSelectionType::Subtractive ? NLS::Editor::SelectionOperation::Remove
            : selectionType == RectSelectionType::Additive ? NLS::Editor::SelectionOperation::Add
            : NLS::Editor::SelectionOperation::Replace;
        service.SetSelection(NLS::Editor::ComposeSelection(FilterSceneSelection(gesture.before, *scene), std::move(candidates), operation, true));
        gesture.expectedRevision = service.GetSelection().revision;
        // The selection rect is in window pixels; the overlay shape draws in viewport-local
        // layout units. Convert directly from the presented image rect: clamping the drag to
        // the image edge made GetLocalViewPosition return nullopt and skipped the draw.
        const auto imageMin = GetCurrentViewportImageMin();
        const auto imageMax = GetCurrentViewportImageMax();
        const float imageWidth = (std::max)(1.0f, imageMax.x - imageMin.x);
        const float imageHeight = (std::max)(1.0f, imageMax.y - imageMin.y);
        const float sx = viewport.width / imageWidth;
        const float sy = viewport.height / imageHeight;
        const auto topLeft = Maths::Vector2{(rectangle.min.x - imageMin.x) * sx ,
            (rectangle.min.y - imageMin.y) * sy };
        const auto bottomRight = Maths::Vector2{(rectangle.max.x - imageMin.x) * sx ,
            (rectangle.max.y - imageMin.y) * sy };
        const std::vector<Maths::Vector2> corners{
            topLeft, {bottomRight.x, topLeft.y}, bottomRight, {topLeft.x, bottomRight.y}, topLeft};
        shape.AddShapePolygon(std::vector<Maths::Vector2>(corners.begin(), corners.end() - 1), {0.27f, 0.56f, 0.92f, 0.15f});
        shape.AddShapePolyline(corners, 1.0f, {0.35f, 0.67f, 1.0f, 0.9f});
    }
    if (captureState != SceneViewSelectionCaptureState::Released) return;
    m_selectionCapture.Reset();
    if (gesture.drag.marquee) { m_selectionGesture.reset(); return; }
    const auto local = GetLocalViewPosition(gesture.drag.start);
    auto* renderer = dynamic_cast<DebugSceneRenderer*>(m_renderer.get());
    if (!local || !renderer) { CancelSceneSelectionGesture(false); return; }
    auto& picking = renderer->GetPass<PickingRenderPass>("Picking");
    if (!picking.SupportsPickingReadback()) { CancelSceneSelectionGesture(false); return; }
    const auto [width,height] = GetSafeSize();
    m_pendingClickPickRenderPos = Maths::Vector2{std::clamp(local->x, 0.f, (std::max)(0.f, float(width) - 1)),
        Render::GetRenderSurfaceConvention(EDITOR_CONTEXT(driver)->GetNativeDeviceInfo().backend).UsesBottomLeftRenderTargetOrigin()
            ? std::clamp(float(height) - 1 - local->y, 0.f, (std::max)(0.f, float(height) - 1))
            : std::clamp(local->y, 0.f, (std::max)(0.f, float(height) - 1))};
    m_pendingClickPickingSignature.reset(); m_pendingClickMinReadablePickingFrameSerial = picking.GetSubmittedPickingFrameSerial() + 1;
    m_hasPickingSample = false; gesture.waitingForPick = true;
}

bool SceneView::ShouldRequestPickingFrame() const
{
    if (DoesShortcutSettingsWindowBlockSceneInput())
        return false;
    // A native popup above the viewport owns the pointer; picking under it would select the object
    // the user is aiming at through the menu.
    if (m_popupCoversViewport)
        return false;

    const bool pickingSuppressedByGizmo = ShouldSuppressScenePicking(m_gizmoInteraction);
    if (pickingSuppressedByGizmo && !m_pendingClickPickRenderPos.has_value())
    {
        if (EDITOR_CONTEXT(inputManager)->IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT) ||
            m_pendingClickPickRenderPos.has_value())
        {
            std::ostringstream stream;
            stream << "request blocked by gizmo"
                << " leftPressed=" << EDITOR_CONTEXT(inputManager)->IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT)
                << " pendingClick=" << m_pendingClickPickRenderPos.has_value()
                << " hover=" << m_gizmoInteraction.isHovered
                << " using=" << m_gizmoInteraction.isUsing
                << " viewHover=" << m_gizmoInteraction.isViewHovered
                << " viewUsing=" << m_gizmoInteraction.isViewUsing;
            LogScenePickingDiagnostics(stream.str());
        }
        return false;
    }

    auto& inputManager = *EDITOR_CONTEXT(inputManager);
    const Maths::Vector2 screenMousePos = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(inputManager.GetMousePosition());
    const bool mouseOverView = IsMouseHoveringView(screenMousePos) && !IsPointerOverSceneOverlay(screenMousePos);
    if ((!mouseOverView && !m_pendingClickPickRenderPos.has_value()) || IsResizing())
    {
        if (inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT) ||
            m_pendingClickPickRenderPos.has_value())
        {
            std::ostringstream stream;
            stream << "request blocked by bounds"
                << " mouseOverView=" << mouseOverView
                << " resizing=" << IsResizing()
                << " mouse=(" << screenMousePos.x << "," << screenMousePos.y << ")"
                << " hasBounds=" << HasViewportImageBounds();
            LogScenePickingDiagnostics(stream.str());
        }
        return false;
    }

    const auto localMousePos = GetLocalViewPosition(screenMousePos);
    if (!localMousePos.has_value() && !m_pendingClickPickRenderPos.has_value())
        return false;

    auto mousePos = m_pendingClickPickRenderPos.has_value() ? *m_pendingClickPickRenderPos : *localMousePos;
    const auto [safeWidth, safeHeight] = GetSafeSize();
    const float maxRenderX = std::max(0.0f, static_cast<float>(safeWidth) - 1.0f);
    const float maxRenderY = std::max(0.0f, static_cast<float>(safeHeight) - 1.0f);

    if (!m_pendingClickPickRenderPos.has_value())
    {
        mousePos.x = std::clamp(mousePos.x, 0.0f, maxRenderX);
        mousePos.y = Render::GetRenderSurfaceConvention(EDITOR_CONTEXT(driver)->GetNativeDeviceInfo().backend).UsesBottomLeftRenderTargetOrigin()
            ? std::clamp(static_cast<float>(safeHeight) - 1.0f - mousePos.y, 0.0f, maxRenderY)
            : std::clamp(mousePos.y, 0.0f, maxRenderY);
    }

    const auto now = std::chrono::steady_clock::now();
    const bool mouseMoved =
        std::fabs(mousePos.x - m_lastPickingMousePos.x) > 0.5f ||
        std::fabs(mousePos.y - m_lastPickingMousePos.y) > 0.5f;
    constexpr int kHoverPickingIntervalMs = 120;
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastPickingSampleTime).count();
    const bool sampleExpired =
        !m_hasPickingSample ||
        elapsedMs >= kHoverPickingIntervalMs;
    const bool leftClicked = inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT);
    const bool cameraControlActive = IsCameraControlActive();
    if (!ShouldRequestHitProxyPickingFrameWhileClickReadbackPending(
        leftClicked,
        m_pendingClickPickRenderPos.has_value(),
        m_pendingClickPickingSignature.has_value()))
    {
        return false;
    }
    if (ShouldCancelScenePickingWhileCameraControlIsActive(
        cameraControlActive,
        m_pendingClickPickRenderPos.has_value()))
    {
        LogScenePickingDiagnostics("request cancelled pending click while camera control is active");
        return false;
    }

    const bool request = ShouldRenderScenePickingFrame(
        mouseOverView || m_pendingClickPickRenderPos.has_value(),
        false,
        false,
        m_pendingClickPickRenderPos.has_value() && !m_pendingClickPickingSignature.has_value(),
        leftClicked,
        cameraControlActive,
        m_cameraMovedForPresentation,
        sampleExpired,
        mouseMoved,
        m_hasPickingSample);
    const bool clickPickingFrame = ShouldRequestHitProxyPickingFrameForClick(
        leftClicked,
        m_pendingClickPickRenderPos.has_value(),
        m_pendingClickPickingSignature.has_value());
    if (request && !clickPickingFrame)
    {
        const auto* sceneRenderer = dynamic_cast<const Engine::BaseSceneRenderer*>(m_renderer.get());
        const auto visiblePickableSources =
            sceneRenderer != nullptr
                ? sceneRenderer->GetLastVisiblePickablePrimitiveDrawSources()
                : nullptr;
        if (sceneRenderer != nullptr &&
            sceneRenderer->HasLastVisiblePickablePrimitiveDrawSources() &&
            visiblePickableSources != nullptr &&
            ShouldSkipSceneHoverPickingForVisibleDrawBudget(
                false,
                static_cast<uint64_t>(visiblePickableSources->size()),
                kSceneViewHoverPickingVisibleDrawBudget))
        {
            NLS_PROFILE_NAMED_SCOPE("SceneView::PickingSkipped::HoverVisibleDrawBudget");
            return false;
        }
    }
    if (leftClicked || m_pendingClickPickRenderPos.has_value())
    {
        std::ostringstream stream;
        stream << "request"
            << " result=" << request
            << " leftClicked=" << leftClicked
            << " pendingClick=" << m_pendingClickPickRenderPos.has_value()
            << " cameraControl=" << cameraControlActive
            << " sampleExpired=" << sampleExpired
            << " mouseMoved=" << mouseMoved
            << " hasSample=" << m_hasPickingSample
            << " local=(" << mousePos.x << "," << mousePos.y << ")";
        LogScenePickingDiagnostics(stream.str());
    }
    return request;
}

void SceneView::HandleGameObjectPicking()
{
    if (DoesShortcutSettingsWindowBlockSceneInput() || IsToolbarInteractionActive())
    {
        m_highlightedGameObject = nullptr;
        m_hasPickingSample = false;
        return;
    }

    auto* debugRenderer = dynamic_cast<DebugSceneRenderer*>(m_renderer.get());
    if (debugRenderer == nullptr)
    {
        m_highlightedGameObject = nullptr;
        m_hasPickingSample = false;
        return;
    }


    auto& inputManager = *EDITOR_CONTEXT(inputManager);
    const Maths::Vector2 screenMousePos = EditorUiScale::FromWindow(*EDITOR_CONTEXT(window)).ToPoints(inputManager.GetMousePosition());
    // Hover picking must not treat an overlay as the viewport: the same press that lands on a
    // toolbar would otherwise also queue a scene pick behind it.
    const bool mouseOverView = IsMouseHoveringView(screenMousePos) && !IsPointerOverSceneOverlay(screenMousePos);

    if (inputManager.IsMouseButtonReleased(Windowing::EMouseButton::MOUSE_BUTTON_LEFT))
    {
        m_gizmoInteraction.isUsing = false;
    }

    if (ShouldSuppressScenePicking(m_gizmoInteraction) && !m_pendingClickPickRenderPos.has_value())
    {
        if (inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT) ||
            m_pendingClickPickRenderPos.has_value())
        {
            std::ostringstream stream;
            stream << "handle blocked by gizmo"
                << " leftPressed=" << inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT)
                << " leftReleased=" << inputManager.IsMouseButtonReleased(Windowing::EMouseButton::MOUSE_BUTTON_LEFT)
                << " pendingClick=" << m_pendingClickPickRenderPos.has_value()
                << " hover=" << m_gizmoInteraction.isHovered
                << " using=" << m_gizmoInteraction.isUsing
                << " viewHover=" << m_gizmoInteraction.isViewHovered
                << " viewUsing=" << m_gizmoInteraction.isViewUsing;
            LogScenePickingDiagnostics(stream.str());
        }
        return;
    }

    if ((mouseOverView || m_pendingClickPickRenderPos.has_value()) && !IsResizing())
    {
        auto& gameObjectPickingFeature = debugRenderer->GetPass<PickingRenderPass>("Picking");
        if (!gameObjectPickingFeature.SupportsPickingReadback())
        {
            m_highlightedGameObject = nullptr;
            m_hasPickingSample = false;
            return;
        }

        if (m_pendingClickPickRenderPos.has_value() && m_pendingClickPickingSignature.has_value() &&
            gameObjectPickingFeature.GetSubmittedPickingFrameSerial() < m_pendingClickMinReadablePickingFrameSerial)
        {
            LogScenePickingDiagnostics("retry pending click after picking frame publication failed");
            m_pendingClickPickingSignature.reset();
        }

        const auto localMousePos = GetLocalViewPosition(screenMousePos);
        if (!localMousePos.has_value() && !m_pendingClickPickRenderPos.has_value())
        {
            m_highlightedGameObject = nullptr;
            m_hasPickingSample = false;
            return;
        }

        auto mousePos = m_pendingClickPickRenderPos.has_value() ? *m_pendingClickPickRenderPos : *localMousePos;
        const auto [safeWidth, safeHeight] = GetSafeSize();
        const float maxRenderX = std::max(0.0f, static_cast<float>(safeWidth) - 1.0f);
        const float maxRenderY = std::max(0.0f, static_cast<float>(safeHeight) - 1.0f);

        if (!m_pendingClickPickRenderPos.has_value())
        {
            mousePos.x = std::clamp(mousePos.x, 0.0f, maxRenderX);
            mousePos.y = Render::GetRenderSurfaceConvention(EDITOR_CONTEXT(driver)->GetNativeDeviceInfo().backend).UsesBottomLeftRenderTargetOrigin()
                ? std::clamp(static_cast<float>(safeHeight) - 1.0f - mousePos.y, 0.0f, maxRenderY)
                : std::clamp(mousePos.y, 0.0f, maxRenderY);
        }

        const auto now = std::chrono::steady_clock::now();
        const bool mouseMoved =
            std::fabs(mousePos.x - m_lastPickingMousePos.x) > 0.5f ||
            std::fabs(mousePos.y - m_lastPickingMousePos.y) > 0.5f;
        constexpr int kHoverPickingIntervalMs = 120;
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastPickingSampleTime).count();
        const bool sampleExpired =
            !m_hasPickingSample ||
            elapsedMs >= kHoverPickingIntervalMs;
        const bool leftClicked = inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT);
        const bool cameraControlActive = IsCameraControlActive();
        if (ShouldCancelScenePickingWhileCameraControlIsActive(
            cameraControlActive,
            m_pendingClickPickRenderPos.has_value()))
        {
            LogScenePickingDiagnostics("handle cancelled pending click while camera control is active");
            m_pendingClickPickRenderPos.reset();
            m_pendingClickPickingSignature.reset();
            m_pendingClickMinReadablePickingFrameSerial = 0u;
        }
        if (m_pendingClickPickRenderPos.has_value() &&
            !m_pendingClickPickingSignature.has_value() &&
            m_pendingClickMinReadablePickingFrameSerial > 0u &&
            gameObjectPickingFeature.GetSubmittedPickingFrameSerial() >= m_pendingClickMinReadablePickingFrameSerial)
        {
            m_pendingClickPickingSignature = gameObjectPickingFeature.GetSubmittedPickingFrameSignature();
        }

        const bool shouldRepick = ShouldRenderScenePickingFrame(
            mouseOverView || m_pendingClickPickRenderPos.has_value(),
            false,
            false,
            m_pendingClickPickRenderPos.has_value(),
            leftClicked,
            cameraControlActive,
            m_cameraMovedForPresentation,
            sampleExpired,
            mouseMoved,
            m_hasPickingSample);
        if (shouldRepick)
        {
            m_highlightedGameObject = nullptr;

            const bool pickingFrameReadable = gameObjectPickingFeature.HasReadablePickingFrame();
            const uint64_t readablePickingFrameSerial = gameObjectPickingFeature.GetReadablePickingFrameSerial();
            const bool resolvePendingClickPick =
                m_pendingClickPickRenderPos.has_value() &&
                !cameraControlActive &&
                m_pendingClickPickingSignature.has_value() &&
                gameObjectPickingFeature.CanResolvePickingRequest(
                    HitProxyPickingRequestKind::Click,
                    m_pendingClickMinReadablePickingFrameSerial,
                    m_pendingClickPickingSignature.value());
            if (m_pendingClickPickRenderPos.has_value())
            {
                std::ostringstream stream;
                stream << "repick"
                    << " shouldRepick=" << shouldRepick
                    << " readable=" << pickingFrameReadable
                    << " readableSerial=" << readablePickingFrameSerial
                    << " minReadableSerial=" << m_pendingClickMinReadablePickingFrameSerial
                    << " hasSignature=" << m_pendingClickPickingSignature.has_value()
                    << " resolvePending=" << resolvePendingClickPick
                    << " requestThisFrame=" << m_requestPickingFrame;
                LogScenePickingDiagnostics(stream.str());
            }
            if (!cameraControlActive && pickingFrameReadable)
            {
                const bool resolveClickPick = resolvePendingClickPick;
                if (!m_pendingClickPickRenderPos || resolveClickPick)
                {
                    const auto kind = resolveClickPick ? HitProxyPickingRequestKind::Click : HitProxyPickingRequestKind::Hover;
                    const PickingPoint requested{static_cast<uint32_t>(mousePos.x), static_cast<uint32_t>(mousePos.y)};
                    const auto sample = gameObjectPickingFeature.TryPickAtRenderCoordinate(requested, kind);
                    if (!sample)
                    {
                        // A cached viewport must submit the queued copy before it can be polled.
                        m_hasPickingSample = false;
                        return;
                    }
                    if (sample->position.x == requested.x && sample->position.y == requested.y)
                        m_highlightedGameObject = sample->object;
                    else
                        mousePos = {static_cast<float>(sample->position.x), static_cast<float>(sample->position.y)};
                }
                if (m_highlightedGameObject != nullptr &&
                    m_activeDraggedPrefabRoot != nullptr &&
                    (m_highlightedGameObject == m_activeDraggedPrefabRoot ||
                        m_highlightedGameObject->IsDescendantOf(m_activeDraggedPrefabRoot) ||
                        m_highlightedGameObject->IsEditorTransient()))
                {
                    m_highlightedGameObject = nullptr;
                }
                if (m_highlightedGameObject != nullptr &&
                    IsObjectPickingDisabled(*m_highlightedGameObject))
                {
                    m_highlightedGameObject = nullptr;
                }
                if (resolveClickPick)
                {
                    std::ostringstream stream;
                    stream << "resolved click"
                        << " hit=" << (m_highlightedGameObject != nullptr)
                        << " actor=" << (m_highlightedGameObject != nullptr ? m_highlightedGameObject->GetName() : std::string("<none>"));
                    LogScenePickingDiagnostics(stream.str());
                }
            }
            else if (m_pendingClickPickRenderPos.has_value() && !pickingFrameReadable)
            {
                NLS_PROFILE_NAMED_SCOPE("EditorPicking::WaitReadback");
            }

            if (pickingFrameReadable)
            {
                m_lastPickingMousePos = mousePos;
                m_lastPickingSampleTime = now;
                m_hasPickingSample = true;
            }
        }
        else if (cameraControlActive)
        {
            m_highlightedGameObject = {};
        }

        const uint64_t readablePickingFrameSerial = gameObjectPickingFeature.GetReadablePickingFrameSerial();
        const bool resolvePendingClickPick =
            m_pendingClickPickRenderPos.has_value() &&
            !cameraControlActive &&
            m_pendingClickPickingSignature.has_value() &&
            gameObjectPickingFeature.CanResolvePickingRequest(
                HitProxyPickingRequestKind::Click,
                m_pendingClickMinReadablePickingFrameSerial,
                m_pendingClickPickingSignature.value());
        if (resolvePendingClickPick)
        {
            CompleteSceneClickSelection(m_highlightedGameObject);
            m_pendingClickPickRenderPos.reset();
            m_pendingClickPickingSignature.reset();
            m_pendingClickMinReadablePickingFrameSerial = 0u;
        }
        else if (m_pendingClickPickRenderPos.has_value() &&
            m_pendingClickPickingSignature.has_value() &&
            m_pendingClickMinReadablePickingFrameSerial > 0u &&
            readablePickingFrameSerial >= m_pendingClickMinReadablePickingFrameSerial)
        {
            LogScenePickingDiagnostics("cancel pending click because readable picking signature changed");
            m_pendingClickPickRenderPos.reset();
            m_pendingClickPickingSignature.reset();
            m_pendingClickMinReadablePickingFrameSerial = 0u;
        }
    }
    else
    {
        if (inputManager.IsMouseButtonPressed(Windowing::EMouseButton::MOUSE_BUTTON_LEFT) ||
            m_pendingClickPickRenderPos.has_value())
        {
            std::ostringstream stream;
            stream << "handle blocked by bounds"
                << " mouseOverView=" << mouseOverView
                << " resizing=" << IsResizing()
                << " mouse=(" << screenMousePos.x << "," << screenMousePos.y << ")"
                << " hasBounds=" << HasViewportImageBounds();
            LogScenePickingDiagnostics(stream.str());
        }
        m_highlightedGameObject = nullptr;
        m_hasPickingSample = false;
        m_pendingClickPickRenderPos.reset();
        m_pendingClickPickingSignature.reset();
        m_pendingClickMinReadablePickingFrameSerial = 0u;
    }
}


SceneVisibilityState& SceneView::GetSceneVisibilityState(Engine::Scene& scene)
{
    auto& state = m_sceneVisibilityByScene[scene.GetInstanceID()];
    m_sceneVisibilityRevision = state.Revision();
    return state;
}

const SceneVisibilityState* SceneView::FindSceneVisibilityState(const Engine::Scene& scene) const
{
    const auto iterator = m_sceneVisibilityByScene.find(scene.GetInstanceID());
    return iterator == m_sceneVisibilityByScene.end() ? nullptr : &iterator->second;
}

const Engine::Scene* SceneView::GetScene() const
{
    return const_cast<SceneView*>(this)->GetScene();
}

bool SceneView::HasActiveCameraView() const
{
    return m_cameraView.Active();
}

bool SceneView::CanToggleCameraView() const
{
    return HasActiveCameraView() || (!m_is2D && GetCameraPreviewTarget() != nullptr);
}

void SceneView::ToggleCameraView()
{
    if (HasActiveCameraView())
    {
        m_cameraView.Exit(m_camera, m_cameraFocus);
    }
    else
    {
        auto* target = GetCameraPreviewTarget();
        if (m_is2D || !target || !m_cameraView.Enter(*target, m_camera, m_cameraFocus))
            return;
    }
    m_cameraController.ResetMouseInteractionState();
    m_cameraMovedForPresentation = true;
    InvalidateStaticFrameCache();
}

void SceneView::UpdateActiveCameraView()
{
    if (!HasActiveCameraView())
        return;
    m_cameraView.Update(GetScene(), m_camera, m_cameraFocus);
    if (!HasActiveCameraView())
        InvalidateStaticFrameCache();
}

void SceneView::UpdateCameraAfterUi(float deltaTime, bool uiConsumedPointer)
{
    if (HasActiveCameraView())
        UpdateActiveCameraView();
    else
        m_cameraController.HandleInputs(deltaTime, !uiConsumedPointer);
}

void SceneView::StartValidationGizmoDragReplay()
{
    m_validationGizmoReplayRequested = true;
    m_validationGizmoReplayStep = ValidationGizmoReplayStep::Idle;
    m_validationGizmoReplayWaitFrames = 0u;
}

Engine::GameObject* SceneView::GetCameraPreviewTarget() const
{
    const auto* scene = GetScene();
    if (!scene || HasActiveCameraView())
        return nullptr;
    const auto& cameras = scene->GetFastAccessComponents().cameras;
    if (cameras.empty())
        return nullptr;
    Engine::GameObject* first = nullptr;
    for (auto* camera : cameras)
    {
        auto* owner = camera ? camera->gameobject() : nullptr;
        if (!owner || !owner->IsAlive() || owner->IsEditorTransient())
            continue;
        if (owner->GetInstanceID() == m_previewCameraId)
            return owner;
        if (!first || (!first->IsActive() && owner->IsActive()))
            first = owner;
    }
    for (auto* selected : EDITOR_EXEC(GetSelectedGameObjects()))
        if (selected && selected->GetScene() == scene && selected->IsAlive() && !selected->IsEditorTransient() && selected->GetComponent<Engine::CameraComponent>())
            return selected;
    return first;
}

std::unique_ptr<UI::UIElement> SceneView::BuildCameraPreviewContent(const Maths::Rect imageRect)
{
    auto* target = GetCameraPreviewTarget();
    auto* scene = GetScene();
    if (target == nullptr || scene == nullptr || imageRect.width < 1.0f || imageRect.height < 1.0f)
        return nullptr;
    if (!m_cameraPreviewRenderer)
        m_cameraPreviewRenderer = std::make_unique<SceneViewCameraPreviewRenderer>();
    if (m_cameraPreviewContentSize.x != imageRect.width || m_cameraPreviewContentSize.y != imageRect.height)
        m_previewFrameCounter = 0;
    m_cameraPreviewContentSize = {imageRect.width, imageRect.height};

    // The texture is produced in AfterRenderFrame, so a build only ever shows a
    // previously submitted preview frame instead of rendering inside the UI pass.
    if (!m_cameraPreviewTextureId.IsValid() || m_renderedPreviewCameraId != target->GetInstanceID())
        return nullptr;
    auto* driver = Render::TryGetLocatedDriver();
    if (driver == nullptr || m_cameraPreviewRenderer->GetOutputView() == nullptr) return nullptr;
    auto image = std::make_unique<UI::Image>("camera-preview-image");
    UI::ImageOptions options;
    options.textureId = m_cameraPreviewTextureId.value;
    options.textureGeneration = m_cameraPreviewTextureId.generation;
    options.textureWidth = static_cast<uint16_t>((std::min)(imageRect.width, 4096.0f));
    options.textureHeight = static_cast<uint16_t>((std::min)(imageRect.height, 4096.0f));
    const auto convention = Render::GetRenderSurfaceConvention(driver->GetNativeDeviceInfo().backend);
    if (convention.RequiresPresentedTextureVerticalFlip())
    {
        options.hasTextureUv = true;
        options.uvTopLeft = {0, 1};
        options.uvBottomRight = {1, 0};
    }
    (void)image->Synchronize(options);
    return image;
}

void SceneView::OnFocusChanged(bool focused)
{
    if (!focused)
    {
        // Overlay drags and scene gestures are cancelled when the view loses focus; leaving a
        // pressed overlay behind made OverlayCanvas report an active interaction forever and
        // blocked every later scene click.
        m_overlayCanvas.CancelInteraction();
        CancelSceneSelectionGesture(false);
    }
    RefreshCameraInputAfterUi();
    InvalidateStaticFrameCache();
}

}
