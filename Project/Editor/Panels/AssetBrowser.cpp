#include "Shortcuts/EditorShortcutService.h"
#include "Core/Filesystem/FileSystem.h"
#include "Assets/AssetWatcherReimport.h"
#include "Assets/AssetSearchQuery.h"
#include "Assets/AssetIconResolver.h"
#include <array>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <chrono>
#include <cstdint>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string_view>
#include <exception>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <system_error>
#include <type_traits>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <ShellAPI.h>
#endif

#include <Json/json.hpp>

#include "Assets/ArtifactLoadTelemetry.h"
#include "Assets/ScriptAssetUtility.h"
#include "Debug/ExternalCodeEditor.h"
#include "Debug/VSCodeConfigurationGenerator.h"
#include "Debug/VisualStudioConfigurationGenerator.h"
#include "Debug/EditorDebugEndpoint.h"
#include "Scripting/ManagedScriptDebugSession.h"
#include "Scripting/ManagedScriptProjectPaths.h"


#include <Windowing/Dialogs/MessageBox.h>
#include <Windowing/Dialogs/SaveFileDialog.h>
#include <Windowing/Dialogs/OpenFileDialog.h>
#include <Windowing/Window.h>
#include <Platform/Process/Process.h>
#include <Utils/SystemCalls.h>
#include <Utils/PathParser.h>
#include <Utils/String.h>
#include <Jobs/BackgroundJobQueue.h>
#include <Jobs/JobSystem.h>

#include <ServiceLocator.h>
#include <ResourceManagement/MeshManager.h>
#include <ResourceManagement/TextureManager.h>
#include <ResourceManagement/ShaderManager.h>

#include <Debug/Logger.h>
#include <Image.h>
#include <Profiling/Profiler.h>
#include <VFX/Authoring/VfxAuthoring.h>

#include "Panels/AssetBrowser.h"
#include "Panels/AssetBrowserLayout.h"
#include "Panels/EditorPanelPrimitives.h"
#include <cstdio>
#include "Assets/AssetDocumentEditor.h"
#include "Materials/MaterialEditingService.h"
#include "Scripting/StaticPreviewThumbnailRenderer.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/GenericMenuElement.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Image.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/RectMask2D.h>
#include <UI/Controls/Scroller.h>
#include <UI/Controls/Shape.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/PanelTreeBuilders.h>
#include <UI/Controls/Slider.h>
#include <UI/Controls/TextField.h>
#include <UI/Text/UITextMeasure.h>
#include <UI/Core/IdentityScope.h>
#include "Core/EditorInputFrame.h"
#include "Shortcuts/EditorCommandInvocation.h"
#include "Panels/AssetView.h"
#include "Panels/Hierarchy.h"
#include "Panels/Inspector.h"
#include "Panels/SceneView.h"
#include "Panels/EditorTopBar.h"
#include "Panels/MenuBar.h"
#include "SceneSystem/Scene.h"
#include "Serialize/ObjectGraphSerializer.h"
#include "Serialize/ObjectGraphWriter.h"
#include "Core/EditorResources.h"
#include "Icons/EditorIconCatalog.h"
#include "Icons/Generated/IconIds.generated.h"
#include "Icons/EditorTheme.h"
#include "Icons/IconPainter.h"
#include "MaterialCompiler/MaterialGraph.h"
#include "Assets/AssetBrowserPresentation.h"
#include "Assets/AssetThumbnailPool.h"
#include "Assets/AssetDatabaseRetirementScheduler.h"
#include "Assets/AssetDatabase.h"
#include "Assets/ArtifactDatabasePatch.h"
#include "Assets/EditorThumbnailPreviewRenderer.h"
#include "Assets/ThumbnailRendererRegistry.h"
#include "Assets/ThumbnailScenePreview.h"
#include "Assets/EditorAssetDragDropBridge.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Assets/EditorAssetPath.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/AssetMeta.h"
#include "Assets/AssetImporterFacade.h"
#include "Assets/EditorAssetDatabase.h"
#include "Core/EditorActions.h"
#include "Core/Context.h"
#include "Inspector/EditorSelectionService.h"
#include "Inspector/InspectorUndo.h"
#include "Inspector/NativeReflectionAdapter.h"
#include "Assets/AssetDragDropWorkflow.h"
#include "Assets/ShaderLabMaterialDefaults.h"
#include "Assets/PrefabUtilityFacade.h"
#include "Core/EditorResources.h"
#include "Undo/AssetFileUndo.h"
#include "Undo/EditorUndoMutationContext.h"
#include "Undo/EditorUndoService.h"
#include "Undo/PrefabSaveUndoSupport.h"
#include "Undo/SceneObjectUndoTarget.h"
#include "UI/UIDocumentDesignerModel.h"
#include "GameObject.h"
#include "Rendering/Context/DriverAccess.h"
#include "SceneSystem/SceneManager.h"
#include <UI/Layout/UIScrollRange.h>
#include <UI/Layout/UISelectionRange.h>
#include <UI/Rendering/UiDrawDataSnapshot.h>
#include <Rendering/RHI/Core/RHIRenderSurfaceConvention.h>
#include "Rendering/Context/Driver.h"
#include "Rendering/Resources/Loaders/MaterialLoader.h"
#include "Rendering/Resources/Texture2D.h"
#include "Core/Filesystem/FileSystemQuery.h"

using namespace NLS;
using namespace NLS::Editor;
using namespace NLS::UI;

#define FILENAMES_CHARS AssetBrowser::__FILENAMES_CHARS

const std::string FILENAMES_CHARS = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-_=+ 0123456789()[]";

namespace
{
void* RegisterThumbnailView(const std::shared_ptr<NLS::Render::RHITextureView>& view)
{
    auto* driver = NLS::Render::TryGetLocatedDriver();
    if (!driver || !view) return nullptr;
    const auto id = NLS::Render::DriverUIAccess::RegisterUiTextureView(*driver, view,
        NLS::UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
    return id.IsValid() ? reinterpret_cast<void*>(static_cast<std::uintptr_t>(NLS::UI::PackUiTextureId(id))) : nullptr;
}

void ReleaseThumbnailView(const std::shared_ptr<NLS::Render::RHITextureView>& view)
{
    if (auto* driver = NLS::Render::TryGetLocatedDriver(); driver && view)
        NLS::Render::DriverUIAccess::ReleaseUiTextureView(*driver, view);
}
constexpr size_t kMaxAssetBrowserThumbnailDrawOutcomePaths = 64u;
constexpr int kAssetBrowserThumbnailDrawOutcomeSamplePeriodFrames = 15;
constexpr size_t kAssetBrowserThumbnailVisibleSetStableFrames = 3u;
constexpr auto kAssetBrowserThumbnailInitialVisibleTimeout = std::chrono::seconds(30);
constexpr auto kAssetBrowserUndoWatcherSuppressionDuration = std::chrono::seconds(3);
constexpr double kAssetBrowserSceneLoadThumbnailEscapeSeconds = 2.0;
constexpr double kAssetBrowserVisiblePendingPresentationRecoveryIntervalSeconds = 0.25;
constexpr size_t kMaxAssetBrowserVisiblePendingPresentationProbesPerPump = 2u;
constexpr const char* kTransactionalReferenceSnapshotRequired =
	"requires transactional reference snapshot";

std::optional<std::string> LoadScriptTemplate(
	const std::filesystem::path& editorAssetFolder,
	const std::string_view templateFileName,
	const std::string_view scriptName)
{
	const auto templatePath = editorAssetFolder / "ScriptTemplates" / templateFileName;
	std::ifstream input(templatePath, std::ios::binary);
	if (!input)
		return std::nullopt;

	std::string contents {
		std::istreambuf_iterator<char>(input),
		std::istreambuf_iterator<char>() };
	constexpr std::string_view scriptNameToken = "#SCRIPTNAME#";
	for (size_t position = contents.find(scriptNameToken);
		position != std::string::npos;
		position = contents.find(scriptNameToken, position + scriptName.size()))
	{
		contents.replace(position, scriptNameToken.size(), scriptName);
	}
	return contents;
}

std::optional<std::string> ReadAssetTemplateContents(const std::filesystem::path& templatePath)
{
	std::ifstream input(templatePath, std::ios::binary);
	if (!input)
		return std::nullopt;
	return std::string {
		std::istreambuf_iterator<char>(input),
		std::istreambuf_iterator<char>() };
}

NLS::Render::TextureColorSpace CachedThumbnailTextureColorSpace(
	const NLS::Editor::AssetThumbnailKind kind)
{
	return kind == NLS::Editor::AssetThumbnailKind::Texture
		? NLS::Render::TextureColorSpace::Linear
		: NLS::Render::TextureColorSpace::SRGB;
}

NLS::Render::TextureColorSpace CachedThumbnailTextureColorSpace(
	const NLS::Editor::AssetThumbnailServiceResult& result)
{
	return CachedThumbnailTextureColorSpace(
		static_cast<NLS::Editor::AssetThumbnailKind>(result.requestKind));
}

struct AssetBrowserThumbnailDrawOutcomeTelemetryState
{
    std::array<size_t, 3u> counts {};
    size_t droppedPathCount = 0u;
    std::unordered_map<std::string, size_t> pathCounts;
    std::unordered_map<std::string, size_t> requestBuildFailurePathCounts;
    bool initialVisibleSetStarted = false;
    bool initialVisibleMeasurementClosed = false;
    size_t initialVisibleThumbnailCount = 0u;
    size_t initialVisiblePendingAfter30SecondsCount = 0u;
    bool initialVisibleTimedOut = false;
    std::chrono::steady_clock::time_point initialVisibleSetStartedAt {};
    uint64_t initialVisibleSetFingerprint = 0u;
    std::chrono::steady_clock::time_point candidateStartedAt{};
    uint64_t candidateVisibleSetFingerprint = 0u;
    size_t candidateVisibleSetStableFrameCount = 0u;
    std::vector<std::string> candidateVisibleItemKeys;
    std::unordered_set<std::string> initialVisibleItemKeys;
    std::unordered_set<std::string> explicitTypeFallbackItemKeys;
    std::unordered_set<std::string> canonicalVisiblePaths;
    std::unordered_map<
        std::string,
        NLS::Editor::ThumbnailPresentationState> initialVisiblePresentationStates;
    std::unordered_map<std::string, std::string> initialVisiblePresentationDetails;
    std::optional<double> firstCanonicalDrawMs;
    std::optional<double> canonical90PercentFillMs;
    std::mutex mutex;
};

AssetBrowserThumbnailDrawOutcomeTelemetryState& ThumbnailDrawOutcomeTelemetryState()
{
    static AssetBrowserThumbnailDrawOutcomeTelemetryState state;
    return state;
}

size_t CountInitialVisibleLoadingItems(
    const AssetBrowserThumbnailDrawOutcomeTelemetryState& state)
{
    using NLS::Editor::ThumbnailPresentationState;
    size_t loadingCount = 0u;
    for (const auto& [_, presentationState] : state.initialVisiblePresentationStates)
    {
        if (presentationState == ThumbnailPresentationState::Loading ||
            presentationState == ThumbnailPresentationState::StaleRefreshing)
        {
            ++loadingCount;
        }
    }

    if (state.initialVisiblePresentationStates.empty() &&
        state.initialVisibleThumbnailCount > state.canonicalVisiblePaths.size())
    {
        loadingCount = state.initialVisibleThumbnailCount - state.canonicalVisiblePaths.size();
    }
    return loadingCount;
}

void CloseInitialVisibleMeasurementIfExpired(
    AssetBrowserThumbnailDrawOutcomeTelemetryState& state,
    const std::chrono::steady_clock::time_point now)
{
    if (!state.initialVisibleSetStarted || state.initialVisibleMeasurementClosed ||
        now - state.initialVisibleSetStartedAt < kAssetBrowserThumbnailInitialVisibleTimeout)
    {
        return;
    }

    state.initialVisibleMeasurementClosed = true;
    state.initialVisiblePendingAfter30SecondsCount = CountInitialVisibleLoadingItems(state);
    state.initialVisibleTimedOut = state.initialVisiblePendingAfter30SecondsCount != 0u;
}

size_t ThumbnailDrawOutcomeIndex(const NLS::Editor::AssetBrowserThumbnailDrawOutcome outcome)
{
    return static_cast<size_t>(outcome);
}

}

void NLS::Editor::RecordAssetBrowserThumbnailDrawOutcomeTelemetry(
    const std::string_view assetPath,
    const AssetBrowserThumbnailDrawOutcome outcome)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled())
        return;

    const char* suffix = "|draw=thumbnail";
    switch (outcome)
    {
    case AssetBrowserThumbnailDrawOutcome::Thumbnail:
        suffix = "|draw=thumbnail";
        break;
    case AssetBrowserThumbnailDrawOutcome::Fallback:
        suffix = "|draw=fallback";
        break;
    case AssetBrowserThumbnailDrawOutcome::TypeFallback:
        suffix = "|draw=type-fallback";
        break;
    }

    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    ++state.counts[ThumbnailDrawOutcomeIndex(outcome)];

    std::string path;
    path.reserve(assetPath.size() + std::char_traits<char>::length(suffix));
    path.append(assetPath.data(), assetPath.size());
    path += suffix;
    if (auto found = state.pathCounts.find(path); found != state.pathCounts.end())
    {
        ++found->second;
        return;
    }
    if (state.pathCounts.size() >= kMaxAssetBrowserThumbnailDrawOutcomePaths)
    {
        ++state.droppedPathCount;
        return;
    }
    state.pathCounts.emplace(std::move(path), 1u);
}

NLS::Editor::AssetBrowserThumbnailDrawOutcomeTelemetrySnapshot
NLS::Editor::SnapshotAssetBrowserThumbnailDrawOutcomeTelemetry()
{
    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    CloseInitialVisibleMeasurementIfExpired(state, std::chrono::steady_clock::now());

    AssetBrowserThumbnailDrawOutcomeTelemetrySnapshot snapshot;
    snapshot.thumbnailDrawCount = state.counts[ThumbnailDrawOutcomeIndex(AssetBrowserThumbnailDrawOutcome::Thumbnail)];
    snapshot.fallbackDrawCount = state.counts[ThumbnailDrawOutcomeIndex(AssetBrowserThumbnailDrawOutcome::Fallback)];
    snapshot.typeFallbackDrawCount = state.counts[ThumbnailDrawOutcomeIndex(AssetBrowserThumbnailDrawOutcome::TypeFallback)];
    snapshot.droppedPathCount = state.droppedPathCount;
    snapshot.requestBuildFailurePathTotals.reserve(state.requestBuildFailurePathCounts.size());
    for (const auto& [path, count] : state.requestBuildFailurePathCounts)
        snapshot.requestBuildFailurePathTotals.push_back({ path, count });
    snapshot.initialVisibleThumbnailCount = state.initialVisibleThumbnailCount;
    snapshot.canonicalVisibleThumbnailCount = state.canonicalVisiblePaths.size();
    snapshot.initialVisibleSetFingerprint = state.initialVisibleSetFingerprint;
    for (const auto& [_, presentationState] : state.initialVisiblePresentationStates)
    {
        using NLS::Editor::ThumbnailPresentationState;
        switch (presentationState)
        {
        case ThumbnailPresentationState::Loading:
        case ThumbnailPresentationState::StaleRefreshing:
            ++snapshot.initialVisibleLoadingCount;
            break;
        case ThumbnailPresentationState::Ready:
            ++snapshot.initialVisibleReadyCount;
            break;
        case ThumbnailPresentationState::FailedRetained:
            ++snapshot.initialVisibleFailedCount;
            break;
        case ThumbnailPresentationState::Fallback:
            ++snapshot.initialVisibleFallbackCount;
            break;
        }
    }
    snapshot.initialVisibleAllTerminal =
        !state.initialVisiblePresentationStates.empty() &&
        snapshot.initialVisibleLoadingCount == 0u;
    snapshot.initialVisibleTimedOut = state.initialVisibleTimedOut;
    snapshot.initialVisiblePendingAfter30SecondsCount =
        state.initialVisiblePendingAfter30SecondsCount;
    snapshot.firstCanonicalDrawMs = state.firstCanonicalDrawMs;
    snapshot.canonical90PercentFillMs = state.canonical90PercentFillMs;
    snapshot.initialVisiblePresentationDetails.reserve(
        state.initialVisiblePresentationDetails.size());
    for (const auto& [_, detail] : state.initialVisiblePresentationDetails)
        snapshot.initialVisiblePresentationDetails.push_back(detail);
    std::sort(
        snapshot.initialVisiblePresentationDetails.begin(),
        snapshot.initialVisiblePresentationDetails.end());
    snapshot.pathTotals.reserve(state.pathCounts.size());
    snapshot.initialVisibleCanonicalEligibleCount = 0u;
    for (const auto& entry : state.initialVisiblePresentationStates)
    {
        const auto& itemKey = entry.first;
        if (state.explicitTypeFallbackItemKeys.find(itemKey) ==
            state.explicitTypeFallbackItemKeys.end())
            ++snapshot.initialVisibleCanonicalEligibleCount;
    }
    if (state.initialVisiblePresentationStates.empty())
        snapshot.initialVisibleCanonicalEligibleCount = state.initialVisibleThumbnailCount;
    for (const auto& [path, count] : state.pathCounts)
        snapshot.pathTotals.push_back({ path, count });
    return snapshot;
}

void NLS::Editor::RecordAssetBrowserThumbnailRequestBuildFailureTelemetry(
    const std::string_view itemIdentity)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled() || itemIdentity.empty())
        return;

    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    if (!state.initialVisibleSetStarted ||
        state.initialVisibleItemKeys.find(std::string(itemIdentity)) == state.initialVisibleItemKeys.end())
    {
        return;
    }
    auto found = state.requestBuildFailurePathCounts.find(std::string(itemIdentity));
    if (found != state.requestBuildFailurePathCounts.end())
    {
        ++found->second;
        return;
    }
    if (state.requestBuildFailurePathCounts.size() >= kMaxAssetBrowserThumbnailDrawOutcomePaths)
        return;
    state.requestBuildFailurePathCounts.emplace(std::string(itemIdentity), 1u);
}

void NLS::Editor::BeginAssetBrowserThumbnailVisibleSetTelemetry(const size_t thumbnailCount)
{
    BeginAssetBrowserThumbnailVisibleSetTelemetry(
        thumbnailCount,
        {});
}

void NLS::Editor::BeginAssetBrowserThumbnailVisibleSetTelemetry(
    const size_t thumbnailCount,
    const std::vector<std::string>& itemKeys)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled() || thumbnailCount == 0u)
        return;

    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    if (state.initialVisibleSetStarted)
        return;

    state.initialVisibleSetStarted = true;
    state.initialVisibleMeasurementClosed = false;
    state.initialVisibleThumbnailCount = thumbnailCount;
    state.initialVisiblePendingAfter30SecondsCount = 0u;
    state.initialVisibleTimedOut = false;
    state.initialVisibleItemKeys.clear();
    state.initialVisibleItemKeys.insert(itemKeys.begin(), itemKeys.end());
    state.initialVisiblePresentationStates.clear();
    state.initialVisiblePresentationDetails.clear();
    for (const auto& itemKey : itemKeys)
    {
        if (!itemKey.empty())
        {
            state.initialVisiblePresentationStates.emplace(
                itemKey,
                NLS::Editor::ThumbnailPresentationState::Loading);
        }
    }
    state.initialVisibleSetStartedAt = std::chrono::steady_clock::now();
}

void NLS::Editor::BeginAssetBrowserThumbnailVisibleSetTelemetry(
    const size_t thumbnailCount,
    const std::vector<std::string>& itemKeys,
    const uint64_t visibleSetFingerprint)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled() || thumbnailCount == 0u)
        return;

    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    if (state.initialVisibleSetStarted)
        return;

    // Folder enumeration and generated-subasset disclosure arrive asynchronously.
    // Freeze only after the same visible collection has survived several UI frames,
    // otherwise matched editor trials can measure different initial sets.
    if (state.candidateVisibleSetFingerprint == visibleSetFingerprint &&
        state.candidateVisibleItemKeys == itemKeys)
    {
        ++state.candidateVisibleSetStableFrameCount;
    }
    else
    {
        state.candidateVisibleSetFingerprint = visibleSetFingerprint;
        state.candidateVisibleItemKeys = itemKeys;
        state.candidateVisibleSetStableFrameCount = 1u;
        state.candidateStartedAt = std::chrono::steady_clock::now();
    }
    if (state.candidateVisibleSetStableFrameCount < kAssetBrowserThumbnailVisibleSetStableFrames)
        return;

    state.initialVisibleSetStarted = true;
    state.initialVisibleMeasurementClosed = false;
    state.initialVisibleThumbnailCount = thumbnailCount;
    state.initialVisibleSetFingerprint = visibleSetFingerprint;
    state.initialVisiblePendingAfter30SecondsCount = 0u;
    state.initialVisibleTimedOut = false;
    state.initialVisibleItemKeys.clear();
    state.initialVisibleItemKeys.insert(itemKeys.begin(), itemKeys.end());
    state.initialVisiblePresentationStates.clear();
    state.initialVisiblePresentationDetails.clear();
    for (const auto& itemKey : itemKeys)
    {
        if (!itemKey.empty())
        {
            state.initialVisiblePresentationStates.emplace(
                itemKey,
                NLS::Editor::ThumbnailPresentationState::Loading);
        }
    }
    state.initialVisibleSetStartedAt = state.candidateStartedAt;
}

void NLS::Editor::RecordAssetBrowserThumbnailCanonicalDrawTelemetry(const std::string_view itemIdentity)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled())
        return;

    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    CloseInitialVisibleMeasurementIfExpired(state, std::chrono::steady_clock::now());
    if (!state.initialVisibleSetStarted)
        return;

    std::string path(itemIdentity);
    if (path.empty())
        path = "<anonymous-thumbnail>";
    if (!state.initialVisibleItemKeys.empty() &&
        state.initialVisibleItemKeys.find(path) == state.initialVisibleItemKeys.end())
    {
        return;
    }
    if (!state.canonicalVisiblePaths.insert(std::move(path)).second)
        return;

    if (state.initialVisibleMeasurementClosed)
        return;

    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - state.initialVisibleSetStartedAt);
    const double elapsedMs = static_cast<double>(elapsed.count()) / 1000.0;
    if (!state.firstCanonicalDrawMs.has_value())
        state.firstCanonicalDrawMs = elapsedMs;

    size_t canonicalEligibleCount = 0u;
    for (const auto& [itemKey, _] : state.initialVisiblePresentationStates)
    {
        if (state.explicitTypeFallbackItemKeys.find(itemKey) ==
            state.explicitTypeFallbackItemKeys.end())
            ++canonicalEligibleCount;
    }
    if (canonicalEligibleCount == 0u)
        canonicalEligibleCount = state.initialVisibleThumbnailCount;
    const size_t targetCount = (std::max<size_t>)(
        1u,
        static_cast<size_t>(std::ceil(
            static_cast<double>(canonicalEligibleCount) * 0.9)));
    if (!state.canonical90PercentFillMs.has_value() &&
        state.canonicalVisiblePaths.size() >= targetCount)
    {
        state.canonical90PercentFillMs = elapsedMs;
    }
}

void NLS::Editor::RecordAssetBrowserThumbnailPresentationStateTelemetry(
    const std::string_view itemIdentity,
    const NLS::Editor::ThumbnailPresentationState presentationState,
    const NLS::Editor::AssetThumbnailServiceResult* result)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled() || itemIdentity.empty())
        return;

    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    CloseInitialVisibleMeasurementIfExpired(state, std::chrono::steady_clock::now());
    if (!state.initialVisibleSetStarted ||
        state.initialVisibleItemKeys.find(std::string(itemIdentity)) == state.initialVisibleItemKeys.end())
    {
        return;
    }
    const std::string itemKey(itemIdentity);
    state.initialVisiblePresentationStates[itemKey] = presentationState;
    if (result != nullptr)
    {
        std::string detail = itemKey;
        detail += "|status=" + std::to_string(static_cast<unsigned int>(result->status));
        detail += "|presentation=" +
            std::to_string(static_cast<unsigned int>(result->presentationState));
        detail += "|quality=" +
            std::to_string(static_cast<unsigned int>(result->previewQuality));
        detail += "|presentationKey=" + result->presentationKey;
        detail += "|revision=" + std::to_string(result->requestRevision);
        detail += "|refresh=" + std::to_string(result->refreshPending ? 1u : 0u);
        detail += "|image=" + std::to_string(result->imagePath.empty() ? 0u : 1u);
        detail += "|retained=" + std::to_string(result->retainedImage.has_value() ? 1u : 0u);
        detail += "|gpu=" + std::to_string(result->gpuTexture.IsValid() ? 1u : 0u);
        detail += "|cacheKey=";
        if (result->cacheEntry.has_value())
            detail += result->cacheEntry->cacheKey;
        if (!result->diagnostic.empty())
            detail += "|diagnostic=" + result->diagnostic;
        state.initialVisiblePresentationDetails.insert_or_assign(itemKey, std::move(detail));
    }
    if (state.initialVisibleMeasurementClosed)
        return;

    if (!state.canonical90PercentFillMs.has_value())
    {
        size_t canonicalEligibleCount = 0u;
        for (const auto& [itemKey, _] : state.initialVisiblePresentationStates)
        {
            if (state.explicitTypeFallbackItemKeys.find(itemKey) ==
                state.explicitTypeFallbackItemKeys.end())
                ++canonicalEligibleCount;
        }
        if (canonicalEligibleCount == 0u)
            canonicalEligibleCount = state.initialVisibleThumbnailCount;
        const size_t targetCount = (std::max<size_t>)(
            1u,
            static_cast<size_t>(std::ceil(
                static_cast<double>(canonicalEligibleCount) * 0.9)));
        if (state.canonicalVisiblePaths.size() >= targetCount)
        {
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - state.initialVisibleSetStartedAt);
            state.canonical90PercentFillMs =
                static_cast<double>(elapsed.count()) / 1000.0;
        }
    }
}

void NLS::Editor::RecordAssetBrowserThumbnailTypeFallbackTelemetry(
    const std::string_view itemIdentity)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled() || itemIdentity.empty())
        return;

    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    if (!state.initialVisibleSetStarted ||
        state.initialVisibleItemKeys.find(std::string(itemIdentity)) == state.initialVisibleItemKeys.end())
    {
        return;
    }
    state.explicitTypeFallbackItemKeys.emplace(itemIdentity);
}

#if defined(NLS_ENABLE_TEST_HOOKS)
void NLS::Editor::ClearAssetBrowserThumbnailDrawOutcomeTelemetryForTesting()
{
    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    state.counts = {};
    state.droppedPathCount = 0u;
    state.pathCounts.clear();
    state.requestBuildFailurePathCounts.clear();
    state.initialVisibleSetStarted = false;
    state.initialVisibleMeasurementClosed = false;
    state.initialVisibleThumbnailCount = 0u;
    state.initialVisiblePendingAfter30SecondsCount = 0u;
    state.initialVisibleTimedOut = false;
    state.initialVisibleSetStartedAt = {};
    state.initialVisibleSetFingerprint = 0u;
    state.candidateVisibleSetFingerprint = 0u;
    state.candidateVisibleSetStableFrameCount = 0u;
    state.candidateVisibleItemKeys.clear();
    state.initialVisibleItemKeys.clear();
    state.explicitTypeFallbackItemKeys.clear();
    state.canonicalVisiblePaths.clear();
    state.initialVisiblePresentationStates.clear();
    state.initialVisiblePresentationDetails.clear();
    state.firstCanonicalDrawMs.reset();
    state.canonical90PercentFillMs.reset();
}

void NLS::Editor::ExpireAssetBrowserThumbnailVisibleSetTelemetryForTesting()
{
    auto& state = ThumbnailDrawOutcomeTelemetryState();
    std::lock_guard lock(state.mutex);
    if (state.initialVisibleSetStarted)
    {
        state.initialVisibleSetStartedAt =
            std::chrono::steady_clock::now() - kAssetBrowserThumbnailInitialVisibleTimeout;
    }
}
#endif

template <typename Function, typename CancelFunction>
auto ScheduleAssetBrowserJobFuture(
	const char* debugName,
	Function&& function,
	CancelFunction&& cancelFunction)
{
	using Result = std::invoke_result_t<std::decay_t<Function>&>;

	struct JobState
	{
		std::promise<Result> promise;
		std::decay_t<Function> function;
		std::decay_t<CancelFunction> cancelFunction;
	};

	auto state = std::make_unique<JobState>(JobState {
		std::promise<Result> {},
		std::forward<Function>(function),
		std::forward<CancelFunction>(cancelFunction),
	});
	auto future = state->promise.get_future();
	auto* statePtr = state.release();

	NLS::Base::BackgroundJobDesc desc {};
	desc.userData = statePtr;
	desc.debugName = debugName;
	desc.function = [](void* userData)
	{
		std::unique_ptr<JobState> ownedState(static_cast<JobState*>(userData));
		try
		{
			if constexpr (std::is_void_v<Result>)
			{
				ownedState->function();
				ownedState->promise.set_value();
			}
			else
			{
				ownedState->promise.set_value(ownedState->function());
			}
		}
		catch (...)
		{
			ownedState->promise.set_exception(std::current_exception());
		}
	};
	desc.cancelUserData = statePtr;
	desc.cancelFunction = [](void* userData)
	{
		std::unique_ptr<JobState> ownedState(static_cast<JobState*>(userData));
		auto failure = std::make_exception_ptr(
			std::runtime_error("asset browser background job cancelled before execution"));
		try { ownedState->cancelFunction(); }
		catch (...) { failure = std::current_exception(); }
		ownedState->promise.set_exception(std::move(failure));
	};

	const auto handle = NLS::Base::ScheduleBackgroundJob(desc);
	if (handle.id == 0u)
	{
		std::unique_ptr<JobState> ownedState(statePtr);
		throw std::runtime_error(NLS::Base::IsJobSystemInitialized()
			? "asset browser background job scheduling rejected"
			: "asset browser background job scheduling requires initialized JobSystem");
	}

	return future;
}

template <typename Function>
auto ScheduleAssetBrowserJobFuture(const char* debugName, Function&& function)
{
	return ScheduleAssetBrowserJobFuture(
		debugName,
		std::forward<Function>(function),
		[] {});
}

std::map<std::string, std::string> ReadAssetBrowserGitStatus(const std::string& projectRoot)
{
	if (projectRoot.empty() || projectRoot.find('"') != std::string::npos)
		return {};
	const std::string command = "git -C \"" + projectRoot +
		"\" -c status.relativePaths=true status --porcelain=v1 --untracked-files=normal"
#if defined(_WIN32)
		" 2>nul";
	FILE* pipe = _popen(command.c_str(), "r");
#else
		" 2>/dev/null";
	FILE* pipe = popen(command.c_str(), "r");
#endif
	if (pipe == nullptr)
		return {};
	std::string output;
	char buffer[4096];
	while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr)
		output += buffer;
#if defined(_WIN32)
	_pclose(pipe);
#else
	pclose(pipe);
#endif
	return ParseAssetBrowserGitStatus(output);
}

std::filesystem::path ProjectRootFromAssetsFolder(const std::string& projectAssetsFolder)
{
	auto assetsPath = std::filesystem::path(projectAssetsFolder).lexically_normal();
	while (!assetsPath.empty() && !assetsPath.has_filename())
		assetsPath = assetsPath.parent_path();
	return assetsPath.parent_path();
}

template <typename T>
void AbandonAssetBrowserFuture(std::future<T>& future)
{
	if (!future.valid())
		return;
	if (future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
	{
		try
		{
			(void)future.get();
		}
		catch (...)
		{
		}
		return;
	}

	try
	{
		(void)future.get();
	}
	catch (...)
	{
	}
}

std::filesystem::path EditorAssetFolderFromAbsolutePath(
	const std::string& projectAssetsFolder,
	const std::string& absoluteFolderPath)
{
	const auto projectRoot = ProjectRootFromAssetsFolder(projectAssetsFolder);
	auto relative = std::filesystem::path(absoluteFolderPath).lexically_normal().lexically_relative(projectRoot);
	if (relative.empty() || relative.is_absolute())
		return {};

	for (const auto& part : relative)
	{
		if (part == "..")
			return {};
	}

	return relative;
}

std::filesystem::path EditorAssetPathFromAbsolutePath(
	const std::string& projectAssetsFolder,
	const std::string& absolutePath)
{
	return EditorAssetFolderFromAbsolutePath(projectAssetsFolder, absolutePath);
}

std::string NormalizeProjectBrowserPath(std::string path)
{
	return NLS::Editor::NormalizeAssetBrowserProjectRelativePath(std::move(path));
}

std::string NormalizeProjectBrowserPath(const std::filesystem::path& path)
{
	const auto text = path.lexically_normal().generic_u8string();
	return NLS::Editor::NormalizeAssetBrowserProjectRelativePath(
		{ reinterpret_cast<const char*>(text.data()), text.size() });
}

bool IsProjectBrowserAncestorOf(
	const std::string& ancestor,
	const std::string& descendant)
{
	const auto normalizedAncestor = NormalizeProjectBrowserPath(ancestor);
	const auto normalizedDescendant = NormalizeProjectBrowserPath(descendant);
	return normalizedDescendant == normalizedAncestor ||
		(normalizedDescendant.size() > normalizedAncestor.size() &&
		 normalizedDescendant.compare(0u, normalizedAncestor.size(), normalizedAncestor) == 0 &&
		 normalizedDescendant[normalizedAncestor.size()] == '/');
}

void AddProjectBrowserAncestorFolders(
	std::unordered_set<std::string>& expandedFolders,
	const std::string& projectRelativePath)
{
	const auto normalized = NormalizeProjectBrowserPath(projectRelativePath);
	std::string current;
	size_t offset = 0u;
	while (offset <= normalized.size())
	{
		const auto separator = normalized.find('/', offset);
		const auto end = separator == std::string::npos ? normalized.size() : separator;
		const auto length = end - offset;
		if (length > 0u)
		{
			if (!current.empty())
				current += '/';
			current.append(normalized, offset, length);
			const auto currentText = NormalizeProjectBrowserPath(current);
			if (currentText != normalized)
				expandedFolders.insert(currentText);
		}

		if (separator == std::string::npos)
			break;
		offset = separator + 1u;
	}
}

double BrowserSeconds()
{
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
constexpr size_t kMaxResidentAssetBrowserThumbnailTextures = 256u;
constexpr size_t kMaxAssetBrowserThumbnailTextureLoadsPerFrame = 8u;
constexpr size_t kMaxAssetBrowserThumbnailTextureDecodesInFlight = 8u;
constexpr size_t kMaxAssetBrowserThumbnailTextureUploadsPerFrame = 4u;
constexpr size_t kMaxAssetBrowserInteractiveThumbnailTextureUploadsPerFrame = 2u;
constexpr size_t kMaxAssetBrowserThumbnailTextureUploadPollsPerFrame = 128u;
constexpr size_t kMaxAssetBrowserInteractiveThumbnailTextureUploadPollsPerFrame = 32u;
constexpr uint64_t kAssetBrowserThumbnailTextureRetryDelayFrames = 30u;
constexpr uint64_t kMaxAssetBrowserThumbnailTextureUploadMicrosecondsPerFrame = 2000u;
constexpr size_t kMaxAssetBrowserThumbnailRequestsPerFrame = 8u;
constexpr size_t kMaxAssetBrowserInteractiveThumbnailStartsPerFrame = 2u;
constexpr uint64_t kMaxAssetBrowserThumbnailRequestMicrosecondsPerFrame = 2000u;
constexpr size_t kMaxAssetBrowserCompletedThumbnailConsumesPerPump = 8u;
constexpr uint32_t kMaxAssetBrowserCachedThumbnailTextureDimension = 512u;
constexpr uint32_t kAssetBrowserStaticThumbnailSize = 128u;
constexpr double kAssetBrowserHeavyGpuThumbnailIntervalSeconds = 0.25;
// Resource readiness checks can synchronously inspect renderer dependencies.
// Resource continuations are already limited to one scheduler slot per frame;
// keep their retry cadence short so a large prefab can advance through many
// small dependency stages without waiting behind the normal heavy-preview gate.
constexpr double kAssetBrowserHeavyGpuThumbnailResourcePendingIntervalSeconds = 0.05;
constexpr double kAssetBrowserHeavyGpuThumbnailIdleDelaySeconds = 0.25;
constexpr double kAssetBrowserScrollIdleDelaySeconds = 0.75;
constexpr double kAssetBrowserRefreshDebounceSeconds = 0.20;
constexpr double kAssetBrowserInlineRenamePendingMaxSeconds = 1.0;
constexpr auto kAssetBrowserThumbnailUiDrawTelemetryMinimum = std::chrono::microseconds(1000);

struct AssetBrowserArtifactTelemetryScope
{
	NLS::Core::ArtifactLoadTelemetryStage stage;
	std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now();
	const std::string* path = nullptr;
	const size_t* byteCount = nullptr;
	std::chrono::microseconds minimumElapsed {};

	~AssetBrowserArtifactTelemetryScope()
	{
		const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - begin);
		if (elapsed < minimumElapsed)
			return;

		NLS::Core::RecordArtifactLoadTelemetry({
			stage,
			elapsed,
			byteCount != nullptr ? *byteCount : 0u,
			path != nullptr ? *path : std::string {}
		});
	}
};

struct AssetBrowserArtifactTelemetryAccumulatorScope
{
	std::chrono::microseconds& elapsed;
	std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now();

	~AssetBrowserArtifactTelemetryAccumulatorScope()
	{
		elapsed += std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - begin);
	}
};

void RecordAssetBrowserArtifactTelemetryStage(
	const NLS::Core::ArtifactLoadTelemetryStage stage,
	const std::chrono::microseconds elapsed,
	const std::string& path,
	const size_t itemCount,
	const std::chrono::microseconds minimumElapsed)
{
	if (elapsed < minimumElapsed)
		return;

	NLS::Core::RecordArtifactLoadTelemetry({
		stage,
		elapsed,
		itemCount,
		path
	});
}

void RecordAssetBrowserThumbnailResultTelemetry(
    const NLS::Editor::AssetThumbnailServiceResult& result,
    const NLS::Core::ArtifactLoadTelemetryStage stage =
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiPostDrawPumpConsumeCompleted)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled())
        return;

    std::string path = "thumbnail-result|source=" + result.sourceAssetPath;
    path += "|sub=" + result.subAssetKey;
    path += "|artifact=" + result.artifactPath;
    path += "|kind=" + std::to_string(static_cast<unsigned int>(result.requestKind));
    path += "|status=" + std::to_string(static_cast<unsigned int>(result.status));
    path += "|presentation=" +
        std::to_string(static_cast<unsigned int>(result.presentationState));
    path += "|quality=" +
        std::to_string(static_cast<unsigned int>(result.previewQuality));
    path += "|refresh=" + std::to_string(result.refreshPending ? 1u : 0u);
    path += "|retained=" + std::to_string(result.retainedImage.has_value() ? 1u : 0u);
    path += "|gpu=" + std::to_string(result.gpuTexture.IsValid() ? 1u : 0u);
    if (!result.diagnostic.empty())
        path += "|diagnostic=" + result.diagnostic;

    NLS::Core::RecordArtifactLoadTelemetry({
        stage,
        {},
        result.imagePath.empty() ? 0u : 1u,
        std::move(path)
    });
}

NLS::Editor::AssetThumbnailRequestBuildContext MakeAssetBrowserThumbnailRequestBuildContext(
	const NLS::Editor::AssetThumbnailFeatureConfig& featureConfig = {})
{
	NLS::Editor::AssetThumbnailRequestBuildContext context;
	context.deferManifestLookups = true;
	context.featureConfig = featureConfig;
	return context;
}

uint32_t AssetBrowserThumbnailRequestSize(const float thumbnailSize)
{
	(void)thumbnailSize;
	return kAssetBrowserStaticThumbnailSize;
}

uint64_t HashAssetBrowserItemFingerprint(
	const NLS::Editor::AssetBrowserItem& item)
{
	uint64_t hash = 1469598103934665603ull;
	auto mixByte = [&hash](unsigned char value)
	{
		hash ^= static_cast<uint64_t>(value);
		hash *= 1099511628211ull;
	};
	auto mixString = [&mixByte](const std::string& text)
	{
		for (const unsigned char ch : text)
			mixByte(ch);
		mixByte(0u);
	};
	auto mixUInt64 = [&mixByte](uint64_t value)
	{
		for (size_t index = 0u; index < sizeof(uint64_t); ++index)
			mixByte(static_cast<unsigned char>((value >> (index * 8u)) & 0xffu));
	};

	mixString(item.projectRelativePath);
	mixString(item.sourceAssetPath);
	mixString(item.subAssetKey);
	mixString(item.dragResourcePath);
	mixString(item.selectionResourcePath);
	mixUInt64(static_cast<uint64_t>(item.kind));
	mixUInt64(static_cast<uint64_t>(item.type));
	mixUInt64(static_cast<uint64_t>(item.artifactType));
	for (const auto byte : item.assetId.GetGuid().GetBytes())
		mixByte(byte);
	mixUInt64(item.generatedReadOnly ? 1ull : 0ull);
	mixUInt64(item.previewableInAssetView ? 1ull : 0ull);
	mixUInt64(item.hasGeneratedSubAssets ? 1ull : 0ull);
	return hash;
}

uint64_t HashVisibleThumbnailItems(
	const std::vector<NLS::Editor::AssetBrowserItem>& items,
	const uint32_t requestedSize,
	const std::string& selectedFolder)
{
	uint64_t hash = 1469598103934665603ull;
	auto mixByte = [&hash](unsigned char value)
	{
		hash ^= static_cast<uint64_t>(value);
		hash *= 1099511628211ull;
	};
	auto mixUInt64 = [&mixByte](uint64_t value)
	{
		for (size_t index = 0u; index < sizeof(uint64_t); ++index)
			mixByte(static_cast<unsigned char>((value >> (index * 8u)) & 0xffu));
	};
	auto mixString = [&mixByte](const std::string& text)
	{
		for (const unsigned char ch : text)
			mixByte(ch);
		mixByte(0u);
	};

	mixString(NormalizeProjectBrowserPath(selectedFolder));
	mixUInt64(requestedSize);
	mixUInt64(static_cast<uint64_t>(items.size()));
	for (const auto& item : items)
		mixUInt64(HashAssetBrowserItemFingerprint(item));
	return hash;
}

std::string LowerAscii(std::string text)
{
	std::transform(
		text.begin(),
		text.end(),
		text.begin(),
		[](const unsigned char ch)
		{
			return static_cast<char>(std::tolower(ch));
		});
	return text;
}

std::string TrimAscii(const std::string& text)
{
	size_t begin = 0u;
	while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])) != 0)
		++begin;
	size_t end = text.size();
	while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1u])) != 0)
		--end;
	return text.substr(begin, end - begin);
}

bool MatchesProjectAssetDisplayFilter(
	const NLS::Editor::AssetBrowserItem& item,
	const NLS::Editor::AssetBrowserItemType typeFilter,
	const std::string& normalizedQuery)
{
	if (typeFilter != NLS::Editor::AssetBrowserItemType::All &&
		item.type != typeFilter)
	{
		return false;
	}
	if (normalizedQuery.empty())
		return true;
	return LowerAscii(item.displayName).find(normalizedQuery) != std::string::npos;
}

std::string EnsureTrailingPathSeparator(std::filesystem::path path)
{
	auto text = path.lexically_normal().string();
	if (!text.empty() && text.back() != '\\' && text.back() != '/')
		text += Utils::PathParser::Separator();
	return text;
}

std::string ProjectBrowserLegacyResourcePath(std::string projectRelativePath)
{
	projectRelativePath = NormalizeProjectBrowserPath(std::move(projectRelativePath));
	const std::string assetsPrefix = "Assets/";
	if (projectRelativePath == "Assets")
		return {};
	if (projectRelativePath.compare(0u, assetsPrefix.size(), assetsPrefix) == 0)
		return projectRelativePath.substr(assetsPrefix.size());
	return projectRelativePath;
}

std::string ProjectBrowserResourcePathForItem(
	const NLS::Editor::AssetBrowserItem& item)
{
	if (!item.dragResourcePath.empty())
		return ProjectBrowserLegacyResourcePath(item.dragResourcePath);
	const auto& sourcePath = item.sourceAssetPath.empty()
		? item.projectRelativePath
		: item.sourceAssetPath;
	return ProjectBrowserLegacyResourcePath(sourcePath);
}

std::string ProjectBrowserSelectionPathForItem(
	const NLS::Editor::AssetBrowserItem& item)
{
	const auto& sourcePath = item.sourceAssetPath.empty()
		? item.projectRelativePath
		: item.sourceAssetPath;
	auto legacyPath = ProjectBrowserLegacyResourcePath(sourcePath);
	if (item.kind == NLS::Editor::AssetBrowserItemKind::GeneratedSubAsset &&
		!item.subAssetKey.empty())
	{
		legacyPath += "#";
		legacyPath += item.subAssetKey;
	}
	return legacyPath;
}

InspectorTargetHandle ProjectBrowserSelectionTarget(const AssetBrowserItem& item)
{
    return InspectorTargetHandle::FromAsset(
        item.type == AssetBrowserItemType::Material ? InspectorTargetKind::Material : InspectorTargetKind::AssetImporter,
        ProjectBrowserSelectionPathForItem(item),
        item.assetId.IsValid() ? item.assetId.ToString() : std::string{},
        AssetBrowserItemTypeDisplayLabel(item.type));
}

std::filesystem::path ProjectBrowserAbsolutePathForResourcePath(
	const std::string& projectAssetsFolder,
	std::string resourcePath)
{
	if (resourcePath.empty())
		return {};
	if (resourcePath.front() == ':')
		return std::filesystem::path(EDITOR_EXEC(GetRealPath(resourcePath))).lexically_normal();
	if (std::filesystem::path(resourcePath).is_absolute())
		return std::filesystem::path(resourcePath).lexically_normal();

	resourcePath = NormalizeProjectBrowserPath(std::move(resourcePath));
	const auto projectRoot = ProjectRootFromAssetsFolder(projectAssetsFolder);
	if (resourcePath == "Assets" || resourcePath.compare(0u, 7u, "Assets/") == 0)
		return (projectRoot / resourcePath).lexically_normal();
	return std::filesystem::path(EDITOR_EXEC(GetRealPath(resourcePath))).lexically_normal();
}

std::string SanitizeAssetBrowserName(std::string value)
{
	value.erase(std::remove_if(value.begin(), value.end(), [](const auto& c)
	{
		return std::find(FILENAMES_CHARS.begin(), FILENAMES_CHARS.end(), c) == FILENAMES_CHARS.end();
	}), value.end());
	return value;
}

std::filesystem::path BuildUniqueAssetPath(
    const std::filesystem::path& folder,
    const std::string& requestedName,
    const std::string& extension)
{
    size_t suffix = 0u;
    for (;;)
    {
        const auto name = suffix == 0u ? requestedName : requestedName + " (" + std::to_string(suffix) + ")";
        auto candidate = folder / (name + extension);
        if (!NLS::Core::FilesystemQuery::Exists(candidate).value && !NLS::Core::FilesystemQuery::Exists(NLS::Core::GetAssetMetaPath(candidate)).value)
            return candidate.lexically_normal();
        ++suffix;
    }
}

bool IsPathInsideOrEqual(
	const std::filesystem::path& candidate,
	const std::filesystem::path& root)
{
	const auto normalizedCandidate = candidate.lexically_normal();
	const auto normalizedRoot = root.lexically_normal();
	if (normalizedCandidate == normalizedRoot)
		return true;
	const auto relative = normalizedCandidate.lexically_relative(normalizedRoot);
	if (relative.empty() || relative.is_absolute())
		return false;
	for (const auto& part : relative)
	{
		if (part == "..")
			return false;
	}
	return true;
}

std::vector<std::filesystem::path> ParseClipboardPathText(const std::string& text)
{
	std::vector<std::filesystem::path> paths;
	std::istringstream stream(text);
	std::string line;
	while (std::getline(stream, line))
	{
		line = TrimAscii(line);
		if (line.empty())
			continue;
		if ((line.front() == '"' && line.back() == '"') || (line.front() == '\'' && line.back() == '\''))
			line = line.substr(1u, line.size() - 2u);
		paths.emplace_back(line);
	}
	return paths;
}

#ifdef _WIN32
std::vector<std::filesystem::path> ReadWindowsClipboardFilePaths()
{
	std::vector<std::filesystem::path> paths;
	if (!OpenClipboard(nullptr))
		return paths;

	const HANDLE fileDropHandle = GetClipboardData(CF_HDROP);
	if (fileDropHandle != nullptr)
	{
		const auto dropHandle = static_cast<HDROP>(fileDropHandle);
		if (dropHandle != nullptr)
		{
			const UINT count = DragQueryFileW(dropHandle, 0xFFFFFFFF, nullptr, 0);
			paths.reserve(count);
			for (UINT index = 0; index < count; ++index)
			{
				const UINT length = DragQueryFileW(dropHandle, index, nullptr, 0);
				if (length == 0)
					continue;
				std::wstring buffer(length + 1u, L'\0');
				DragQueryFileW(dropHandle, index, buffer.data(), static_cast<UINT>(buffer.size()));
				buffer.resize(length);
				paths.emplace_back(buffer);
			}
		}
	}

	CloseClipboard();
	return paths;
}
#endif

NLS::Editor::UndoScopeId MakeAssetBrowserUndoScope(
	const NLS::Editor::AssetBrowserItem& item)
{
	const auto resourcePath = !item.sourceAssetPath.empty()
		? item.sourceAssetPath
		: item.selectionResourcePath;
	return NLS::Editor::MakeInspectorAssetUndoScope(
		resourcePath,
		item.assetId.IsValid() ? item.assetId.ToString() : std::string {});
}

void InvalidateAssetBrowserUndoScope(
	const NLS::Editor::UndoScopeId& scope,
	NLS::Editor::UndoInvalidationReason reason);

std::string NormalizeAssetWatcherPathKey(const std::filesystem::path& path)
{
	if (path.empty())
		return {};

	const auto normalized = path.lexically_normal().generic_u8string();
	std::string key(reinterpret_cast<const char*>(normalized.data()), normalized.size());
#if defined(_WIN32)
	std::transform(
		key.begin(),
		key.end(),
		key.begin(),
		[](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
#endif
	return key;
}

bool IsAssetMetaPath(const std::filesystem::path& path)
{
	auto extension = path.extension().string();
	std::transform(
		extension.begin(),
		extension.end(),
		extension.begin(),
		[](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
	return extension == ".meta";
}

std::filesystem::path SourceAssetPathForWatcherChange(std::filesystem::path path)
{
	path = path.lexically_normal();
	if (IsAssetMetaPath(path))
		path.replace_extension();
	return path;
}

NLS::Editor::AssetBrowserWatcherSuppressionRecord CaptureAssetWatcherSuppressionRecord(
	const std::filesystem::path& path)
{
	NLS::Editor::AssetBrowserWatcherSuppressionRecord record;
	std::error_code error;
	record.exists = NLS::Core::FilesystemQuery::Exists(path).value;
	if (!record.exists)
		return record;

	error.clear();
	// `&& !error` is what `.value` already expresses; `error` stays declared for the file_size call below.
	record.directory = NLS::Core::FilesystemQuery::IsDirectory(path).value;
	if (!record.directory)
	{
		error.clear();
		record.size = std::filesystem::file_size(path, error);
		if (error)
			record.size = 0u;
	}
	error.clear();
	record.lastWriteTime = std::filesystem::last_write_time(path, error);
	if (error)
		record.lastWriteTime = {};
	// SaveAndReimport may rewrite the same metadata after an asynchronous Apply.
	// Compare its content so this timestamp change does not invalidate its own
	// pending Undo command. Source-file changes retain the strict stamp check.
	if (!record.directory && IsAssetMetaPath(path) && record.size <= 1024u * 1024u)
	{
		std::ifstream input(path, std::ios::binary);
		const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
		if (input && bytes.size() == record.size)
			record.metadataHash = NLS::Core::ToHexString(
				NLS::Core::ComputeSha256(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
	}
	return record;
}

bool MatchesAssetWatcherSuppressionRecord(
	const NLS::Editor::AssetBrowserWatcherSuppressionRecord& expected,
	const NLS::Editor::AssetBrowserWatcherSuppressionRecord& actual)
{
	if (expected.exists != actual.exists)
		return false;
	if (!expected.exists)
		return true;
	return expected.directory == actual.directory &&
		(expected.directory || expected.size == actual.size) &&
		(!expected.metadataHash.empty() && !actual.metadataHash.empty()
			? expected.metadataHash == actual.metadataHash
			: expected.lastWriteTime == actual.lastWriteTime);
}

void RecordAssetBrowserUndoWatcherSuppression(
	std::unordered_map<std::string, NLS::Editor::AssetBrowserWatcherSuppressionRecord>& suppressions,
	const std::filesystem::path& path)
{
	if (path.empty() || !path.is_absolute())
		return;

	const auto key = NormalizeAssetWatcherPathKey(path);
	if (key.empty())
		return;

	auto record = CaptureAssetWatcherSuppressionRecord(path);
	record.expiresAt = std::chrono::steady_clock::now() + kAssetBrowserUndoWatcherSuppressionDuration;
	suppressions.insert_or_assign(key, std::move(record));
}

void RecordAssetBrowserUndoWatcherSuppressions(
	std::unordered_map<std::string, NLS::Editor::AssetBrowserWatcherSuppressionRecord>& suppressions,
	const NLS::Editor::UndoCommandInfo& command)
{
	for (const auto& affected : command.affected)
	{
		const std::filesystem::path path(affected);
		if (!path.is_absolute())
			continue;

		RecordAssetBrowserUndoWatcherSuppression(suppressions, path);
		if (!IsAssetMetaPath(path))
		{
			RecordAssetBrowserUndoWatcherSuppression(
				suppressions,
				NLS::Core::GetAssetMetaPath(path));
		}
	}
}

void PruneExpiredAssetBrowserUndoWatcherSuppressions(
	std::unordered_map<std::string, NLS::Editor::AssetBrowserWatcherSuppressionRecord>& suppressions,
	const std::chrono::steady_clock::time_point now)
{
	for (auto entry = suppressions.begin(); entry != suppressions.end();)
	{
		if (entry->second.expiresAt <= now)
			entry = suppressions.erase(entry);
		else
			++entry;
	}
}

bool IsSelfIssuedAssetBrowserWatcherChange(
	std::unordered_map<std::string, NLS::Editor::AssetBrowserWatcherSuppressionRecord>& suppressions,
	const std::filesystem::path& changedPath,
	const std::chrono::steady_clock::time_point now)
{
	const auto key = NormalizeAssetWatcherPathKey(changedPath);
	const auto found = suppressions.find(key);
	if (key.empty() || found == suppressions.end())
		return false;

	const auto actual = CaptureAssetWatcherSuppressionRecord(changedPath);
	if (MatchesAssetWatcherSuppressionRecord(found->second, actual))
		return true;

	// An external writer superseded the result of the command. Do not let an
	// older suppression record hide that modification for the rest of its TTL.
	suppressions.erase(found);
	return false;
}

std::vector<std::string> CollectExternalAssetWatcherUndoScopeKeys(
	const std::string& projectAssetsFolder,
	const std::shared_ptr<const NLS::Editor::EditorAssetSnapshotIndex>& snapshotIndex,
	const std::vector<std::filesystem::path>& changedPaths)
{
	std::unordered_set<std::string> scopeKeys;
	for (const auto& changedPath : changedPaths)
	{
		const auto sourcePath = SourceAssetPathForWatcherChange(changedPath);
		if (!sourcePath.is_absolute())
			continue;

		const auto projectRelativePath = EditorAssetPathFromAbsolutePath(
			projectAssetsFolder,
			sourcePath.string());
		const auto canonicalPath = NLS::Editor::NormalizeEditorProjectAssetPath(projectRelativePath);
		if (canonicalPath.empty() || canonicalPath == "Assets")
			continue;

		std::string assetId;
		if (snapshotIndex != nullptr)
		{
			if (const auto found = snapshotIndex->assetIndexByCanonicalSourcePath.find(canonicalPath);
				found != snapshotIndex->assetIndexByCanonicalSourcePath.end() &&
				found->second < snapshotIndex->assets.size())
			{
				const auto& snapshotAssetId = snapshotIndex->assets[found->second].assetId;
				if (snapshotAssetId.IsValid())
					assetId = snapshotAssetId.ToString();
			}
		}
		if (assetId.empty())
		{
			const auto metadata = NLS::Core::AssetMeta::Load(
				NLS::Core::GetAssetMetaPath(sourcePath));
			if (metadata.has_value() && metadata->id.IsValid())
				assetId = metadata->id.ToString();
		}

		const auto scope = NLS::Editor::MakeInspectorAssetUndoScope(canonicalPath, assetId);
		if (scope.IsValid())
			scopeKeys.insert(scope.stableKey);
	}

	std::vector<std::string> result(scopeKeys.begin(), scopeKeys.end());
	std::sort(result.begin(), result.end());
	return result;
}

void AppendUniqueExternalAssetWatcherScopeKeys(
	std::vector<std::string>& destination,
	std::vector<std::string> source)
{
	destination.insert(
		destination.end(),
		std::make_move_iterator(source.begin()),
		std::make_move_iterator(source.end()));
	destination.erase(
		std::remove(destination.begin(), destination.end(), std::string {}),
		destination.end());
	std::sort(destination.begin(), destination.end());
	destination.erase(std::unique(destination.begin(), destination.end()), destination.end());
}

void InvalidateExternalAssetWatcherUndoScopes(const std::vector<std::string>& scopeKeys)
{
	for (const auto& scopeKey : scopeKeys)
	{
		InvalidateAssetBrowserUndoScope(
			{NLS::Editor::UndoScopeKind::Asset, scopeKey, 0u},
			NLS::Editor::UndoInvalidationReason::ExternalModification);
	}
}

void InvalidateAssetBrowserUndoScope(
	const NLS::Editor::UndoScopeId& scope,
	const NLS::Editor::UndoInvalidationReason reason)
{
	if (!scope.IsValid() ||
		!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
	{
		return;
	}

	auto& undo = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
	undo.InvalidateScope(scope, reason);
	undo.MarkSaved(scope);
}

void InvalidateAssetBrowserUndoScope(
	const NLS::Editor::AssetBrowserItem& item,
	const NLS::Editor::UndoInvalidationReason reason)
{
	InvalidateAssetBrowserUndoScope(MakeAssetBrowserUndoScope(item), reason);
}

bool ReimportProjectAssetAsync(
	const std::string& projectAssetsFolder,
	const NLS::Editor::AssetBrowserItem& item)
{
	const auto absolutePath = item.absolutePath.string();
	const auto projectRoot = ProjectRootFromAssetsFolder(projectAssetsFolder);
	const auto assetPath = EditorAssetPathFromAbsolutePath(projectAssetsFolder, absolutePath);
	if (projectRoot.empty() || assetPath.empty())
	{
		NLS_LOG_ERROR("Failed to resolve project asset path for reimport: " + absolutePath);
		return false;
	}

	if (NLS::Editor::AssetImporterFacade::IsReimportInProgress(assetPath.generic_string()))
		return false;
	auto reimportGuard = std::make_shared<NLS::Editor::AssetImporterFacade::ScopedReimportInProgress>(
		assetPath.generic_string());
	auto& tracker = EDITOR_CONTEXT(importProgressTracker);
	auto residentPrefabPreviewRegistry = EDITOR_CONTEXT(residentPrefabPreviewRegistry);
	const auto undoScope = MakeAssetBrowserUndoScope(item);
	const auto queued = EDITOR_EXEC(TrackBackgroundTask([
		projectRoot,
		assetPath = assetPath.generic_string(),
		reimportGuard = std::move(reimportGuard),
		undoScope,
		residentPrefabPreviewRegistry = std::move(residentPrefabPreviewRegistry),
		&tracker]
	{
		NLS::Editor::AssetImporterFacade importer(
			NLS::Editor::MakeProjectEditorAssetRoots(projectRoot));
		importer.SetResidentPrefabPreviewRegistry(residentPrefabPreviewRegistry);
		const auto imported = importer.SaveAndReimport(assetPath, tracker);
		EDITOR_EXEC(DelayAction([assetPath, undoScope, imported]
		{
			EDITOR_PANEL(NLS::Editor::AssetBrowser, "Asset Browser").Refresh();
			EDITOR_PANEL(NLS::Editor::Inspector, "Inspector").Refresh();
			if (imported)
			{
					EDITOR_CONTEXT(RequestRuntimeAssetDatabaseRefresh)();
				InvalidateAssetBrowserUndoScope(
					undoScope,
					NLS::Editor::UndoInvalidationReason::AssetReimported);
				NLS_LOG_INFO("Reimported asset: " + assetPath);
			}
			else
				NLS_LOG_ERROR("Failed to reimport asset: " + assetPath);
		}));
	}));
	if (!queued)
		NLS_LOG_ERROR("Failed to queue asset reimport because the editor background task queue is at capacity: " + assetPath.generic_string());
	return queued;
}

#if defined(NLS_ENABLE_TEST_HOOKS)
NLS::Editor::AssetBrowserWatcherSuppressionRecord
NLS::Editor::TestHooks::CaptureAssetBrowserWatcherStateForTesting(const std::filesystem::path& path)
{
	return CaptureAssetWatcherSuppressionRecord(path);
}

bool NLS::Editor::TestHooks::MatchesAssetBrowserWatcherStateForTesting(
	const AssetBrowserWatcherSuppressionRecord& expected, const std::filesystem::path& path)
{
	return MatchesAssetWatcherSuppressionRecord(expected, CaptureAssetWatcherSuppressionRecord(path));
}

void NLS::Editor::TestHooks::NotifyAssetBrowserReimportedForTesting(
	const NLS::Editor::AssetBrowserItem& item)
{
	InvalidateAssetBrowserUndoScope(item, NLS::Editor::UndoInvalidationReason::AssetReimported);
}

void NLS::Editor::TestHooks::NotifyAssetBrowserReloadedForTesting(
	const NLS::Editor::AssetBrowserItem& item)
{
	InvalidateAssetBrowserUndoScope(item, NLS::Editor::UndoInvalidationReason::Reloaded);
}

void NLS::Editor::TestHooks::NotifyAssetBrowserExternalModificationForTesting(
	const NLS::Editor::AssetBrowserItem& item)
{
	InvalidateAssetBrowserUndoScope(item, NLS::Editor::UndoInvalidationReason::ExternalModification);
}
#endif

const char* AssetPreimportReasonLabel(const NLS::Editor::AssetPreimportReason reason)
{
	using NLS::Editor::AssetPreimportReason;
	switch (reason)
	{
	case AssetPreimportReason::EditorStartup:
		return "editor startup";
	case AssetPreimportReason::FileWatcherChanged:
		return "file watcher change";
	case AssetPreimportReason::AssetCopiedOrMoved:
		return "asset copy or move";
	default:
		return "asset preimport";
	}
}

const char* AssetDiagnosticSeverityLabel(const NLS::Core::AssetDiagnosticSeverity severity)
{
	using NLS::Core::AssetDiagnosticSeverity;
	switch (severity)
	{
	case AssetDiagnosticSeverity::Error:
		return "error";
	case AssetDiagnosticSeverity::Warning:
		return "warning";
	case AssetDiagnosticSeverity::Info:
	default:
		return "info";
	}
}

const char* ImportJobTerminalStatusLabel(const NLS::Editor::ImportJobTerminalStatus status)
{
	using NLS::Editor::ImportJobTerminalStatus;
	switch (status)
	{
	case ImportJobTerminalStatus::Succeeded:
		return "succeeded";
	case ImportJobTerminalStatus::Failed:
		return "failed";
	case ImportJobTerminalStatus::Cancelled:
		return "cancelled";
	case ImportJobTerminalStatus::None:
	default:
		return "running";
	}
}

void AppendUniqueDiagnostics(
	NLS::Core::AssetDiagnostics& diagnostics,
	const NLS::Core::AssetDiagnostics& incoming)
{
	for (const auto& diagnostic : incoming)
	{
		const auto duplicate = std::find_if(
			diagnostics.begin(),
			diagnostics.end(),
			[&diagnostic](const NLS::Core::AssetDiagnostic& existing)
			{
				return existing.severity == diagnostic.severity &&
					existing.code == diagnostic.code &&
					existing.path == diagnostic.path &&
					existing.message == diagnostic.message;
			});
		if (duplicate == diagnostics.end())
			diagnostics.push_back(diagnostic);
	}
}

void LogAssetPreimportFailureDetails(
	const NLS::Editor::AssetPreimportReason reason,
	const std::vector<std::filesystem::path>& changedPaths,
	const std::vector<NLS::Editor::ImportProgressEvent>& events,
	const NLS::Core::AssetDiagnostics& diagnostics)
{
	NLS_LOG_ERROR(std::string("Asset preimport failed after ") + AssetPreimportReasonLabel(reason));
	for (const auto& changedPath : changedPaths)
		NLS_LOG_ERROR("  changed path: " + changedPath.generic_string());

	for (const auto& event : events)
	{
		if (event.terminalStatus == NLS::Editor::ImportJobTerminalStatus::None)
			continue;

		NLS_LOG_ERROR(
			"  job " +
			std::to_string(event.jobId.value) +
			" " +
			ImportJobTerminalStatusLabel(event.terminalStatus) +
			": " +
			event.sourcePath +
			" - " +
			event.message);
	}

	for (const auto& diagnostic : diagnostics)
	{
		NLS_LOG_ERROR(
			std::string("  diagnostic [") +
			AssetDiagnosticSeverityLabel(diagnostic.severity) +
			"] " +
			diagnostic.code +
			" path=" +
			diagnostic.path.generic_string() +
			" message=" +
			diagnostic.message);
	}
}

NLS::Editor::AssetPreimportReason MergeAssetPreimportReasons(
	const NLS::Editor::AssetPreimportReason current,
	const NLS::Editor::AssetPreimportReason incoming)
{
	using NLS::Editor::AssetPreimportReason;
	if (current == AssetPreimportReason::FileWatcherChanged ||
		incoming == AssetPreimportReason::FileWatcherChanged)
	{
		return AssetPreimportReason::FileWatcherChanged;
	}
	if (current == AssetPreimportReason::AssetCopiedOrMoved ||
		incoming == AssetPreimportReason::AssetCopiedOrMoved)
	{
		return AssetPreimportReason::AssetCopiedOrMoved;
	}
	return AssetPreimportReason::EditorStartup;
}

NLS::Editor::AssetPreimportRequest MergeAssetPreimportRequests(
	NLS::Editor::AssetPreimportRequest current,
	const NLS::Editor::AssetPreimportRequest& incoming)
{
	current.reason = MergeAssetPreimportReasons(current.reason, incoming.reason);
	current.changedPaths.insert(
		current.changedPaths.end(),
		incoming.changedPaths.begin(),
		incoming.changedPaths.end());
	for (auto& path : current.changedPaths)
		path = path.lexically_normal();
	std::sort(current.changedPaths.begin(), current.changedPaths.end());
	current.changedPaths.erase(
		std::unique(current.changedPaths.begin(), current.changedPaths.end()),
		current.changedPaths.end());
	return current;
}

[[nodiscard]] bool RequiresTransactionalReferenceSnapshot(const std::filesystem::path& path)
{
	switch (Utils::PathParser::GetFileType(path.string()))
	{
	case Utils::PathParser::EFileType::MODEL:
	case Utils::PathParser::EFileType::TEXTURE:
	case Utils::PathParser::EFileType::SHADER:
	case Utils::PathParser::EFileType::MATERIAL:
	case Utils::PathParser::EFileType::SOUND:
	case Utils::PathParser::EFileType::SCENE:
	case Utils::PathParser::EFileType::PREFAB:
		return true;
	default:
		return false;
	}
}

[[nodiscard]] bool CanDeleteProjectFileThroughUndo(
	const NLS::Editor::AssetBrowserItem& item)
{
	return !item.absolutePath.empty() &&
		(NLS::Core::FilesystemQuery::IsRegularFile(item.absolutePath).value || NLS::Core::FilesystemQuery::IsDirectory(item.absolutePath).value);
}

[[nodiscard]] bool CanRenameProjectFileThroughUndo(
	const NLS::Editor::AssetBrowserItem& item)
{
	return !item.absolutePath.empty() &&
		(NLS::Core::FilesystemQuery::IsRegularFile(item.absolutePath).value || NLS::Core::FilesystemQuery::IsDirectory(item.absolutePath).value);
}

bool ExecuteAssetBrowserUndoCommand(
	NLS::Editor::UndoCommandPtr command,
	const std::string_view operation)
{
	if (!command)
	{
		NLS_LOG_WARNING(std::string("Asset ") + std::string(operation) +
			" was rejected because a reversible command could not be created.");
		return false;
	}
	if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
	{
		NLS_LOG_WARNING(std::string("Asset ") + std::string(operation) +
			" was rejected because the global Undo service is unavailable.");
		return false;
	}

	const auto result = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>()
		.Execute(std::move(command));
	if (result.Succeeded())
		return true;

	NLS_LOG_WARNING(
		std::string("Asset ") + std::string(operation) + " was rejected by the global Undo service: " +
		(result.message.empty() ? std::string("Unknown error.") : result.message));
	return false;
}

template <typename TPrefabOperationResult>
std::string DescribePrefabOperationFailure(
	const TPrefabOperationResult& operation,
	const std::string_view fallback)
{
	if (!operation.diagnostics.empty() && !operation.diagnostics.front().message.empty())
		return operation.diagnostics.front().message;
	return std::string(fallback);
}

void MarkPrefabRootSceneDirty(NLS::Engine::GameObject& root)
{
	if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>())
	{
		NLS::Core::ServiceLocator::Get<NLS::Editor::EditorActions>().MarkOwningSceneDirty(root);
		return;
	}

	if (NLS::Core::ServiceLocator::Contains<NLS::Editor::Context>())
	{
		auto& context = NLS::Core::ServiceLocator::Get<NLS::Editor::Context>();
		if (context.sceneManager.GetCurrentScene() == root.GetScene())
			context.sceneManager.MarkCurrentSceneDirty();
	}
}

bool IsConnectedPrefabRoot(const NLS::Editor::PrefabInstanceRecord* instance)
{
    return instance != nullptr && !instance->unpacked && instance->prefabAssetId.IsValid();
}

class SaveHierarchyPrefabUndoCommand final : public NLS::Editor::IEditorUndoCommand
{
public:
	SaveHierarchyPrefabUndoCommand(
		NLS::Editor::UndoCommandInfo info,
		NLS::Editor::SceneObjectUndoTarget root,
		NLS::Core::AssetId prefabAssetId,
		NLS::Core::AssetId sceneAssetId,
		std::string prefabSubAssetKey,
		NLS::Engine::PrefabArtifact artifact,
		NLS::Editor::UndoCommandPtr fileCommand)
		: m_info(std::move(info))
		, m_root(std::move(root))
		, m_prefabAssetId(prefabAssetId)
		, m_sceneAssetId(sceneAssetId)
		, m_prefabSubAssetKey(std::move(prefabSubAssetKey))
		, m_artifact(std::move(artifact))
		, m_fileCommand(std::move(fileCommand))
	{
	}

	[[nodiscard]] NLS::Editor::UndoCommandInfo GetInfo() const override
	{
		return m_info;
	}

	[[nodiscard]] NLS::Editor::UndoValidationResult Validate(
		const NLS::Editor::UndoDirection direction,
		const NLS::Editor::UndoExecutionContext& context) const override
	{
		const auto* root = m_root.Resolve();
		if (root == nullptr)
			return NLS::Editor::UndoValidationResult::Stale(
				"The GameObject used to save this Prefab no longer exists.");
		if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::Context>())
			return NLS::Editor::UndoValidationResult::Failed(
				"The editor context required to update the Prefab instance is unavailable.");
		if (!m_fileCommand)
			return NLS::Editor::UndoValidationResult::Failed(
				"The Prefab asset command is incomplete.");

		const auto& editorContext = NLS::Core::ServiceLocator::Get<NLS::Editor::Context>();
		const auto* instance = editorContext.prefabInstanceRegistry.FindRootInstance(*root);
		if (direction == NLS::Editor::UndoDirection::Undo)
		{
			if (instance == nullptr)
				return NLS::Editor::UndoValidationResult::Conflict(
					"The saved Prefab instance was disconnected outside the Undo timeline.");
			if (!NLS::Editor::MatchesInstanceIdentity(
					*instance,
					m_prefabAssetId,
					m_prefabSubAssetKey,
					m_sceneAssetId))
				return NLS::Editor::UndoValidationResult::Conflict(
					"The GameObject Prefab connection changed outside the Undo timeline.");
		}
        else if (IsConnectedPrefabRoot(instance))
        {
            return NLS::Editor::UndoValidationResult::Conflict(
                "The GameObject was connected to a Prefab outside the Undo timeline.");
        }

        return m_fileCommand->Validate(direction, context);
    }

	NLS::Editor::UndoStartResult Apply(
		const NLS::Editor::UndoDirection direction,
		const NLS::Editor::UndoExecutionContext& context,
		NLS::Editor::UndoCompletion) override
	{
		NLS_EDITOR_UNDO_REQUIRE_MUTATION_CONTEXT("saving or restoring a Prefab asset");
		auto* root = m_root.Resolve();
		if (root == nullptr)
		{
			return NLS::Editor::UndoStartResult::Failed(
				"The GameObject used to save this Prefab no longer exists.");
		}
		if (!NLS::Core::ServiceLocator::Contains<NLS::Editor::Context>())
		{
			return NLS::Editor::UndoStartResult::Failed(
				"The editor context required to update the Prefab instance is unavailable.");
		}

		auto& editorContext = NLS::Core::ServiceLocator::Get<NLS::Editor::Context>();
		if (direction == NLS::Editor::UndoDirection::Undo)
		{
			if (!editorContext.prefabInstanceRegistry.RemoveRootInstance(*root))
			{
				return NLS::Editor::UndoStartResult::Failed(
					"The saved Prefab instance was disconnected outside the Undo timeline.");
			}

			const auto fileResult = m_fileCommand->Apply(direction, context, {});
			if (fileResult.state == NLS::Editor::UndoStartState::Completed)
			{
                if (m_previousInstance)
                {
                    editorContext.prefabInstanceRegistry.Register(std::move(*m_previousInstance));
                    m_previousInstance.reset();
                }
                MarkPrefabRootSceneDirty(*root);
                return fileResult;
            }

			std::string reconnectError;
			const bool reconnected = ConnectRoot(*root, editorContext, reconnectError);
			const auto message = fileResult.message.empty()
				? std::string("The Prefab asset could not be moved to UndoTrash.")
				: fileResult.message;
			return NLS::Editor::UndoStartResult::Failed(
				message,
				fileResult.rollbackFailed || !reconnected);
		}

		const auto fileResult = m_fileCommand->Apply(direction, context, {});
		if (fileResult.state != NLS::Editor::UndoStartState::Completed)
			return fileResult;

        if (const auto* previous = editorContext.prefabInstanceRegistry.FindRootInstance(*root); previous && !IsConnectedPrefabRoot(previous))
            m_previousInstance = *previous;

        std::string connectError;
        if (ConnectRoot(*root, editorContext, connectError))
        {
			MarkPrefabRootSceneDirty(*root);
			return NLS::Editor::UndoStartResult::Completed();
		}

		const auto rollback = m_fileCommand->Apply(NLS::Editor::UndoDirection::Undo, context, {});
		return NLS::Editor::UndoStartResult::Failed(
			connectError.empty() ? std::string("The saved Prefab could not be connected to the GameObject.") : connectError,
			rollback.state != NLS::Editor::UndoStartState::Completed || rollback.rollbackFailed);
	}

	bool TryMergeFrom(const NLS::Editor::IEditorUndoCommand&) override
	{
		// Saving a Prefab creates a file/scene cross-scope boundary and must never
		// time-merge with another operation.
		return false;
	}

private:
	[[nodiscard]] bool ConnectRoot(
		NLS::Engine::GameObject& root,
		NLS::Editor::Context& editorContext,
		std::string& error) const
	{
		auto connected = NLS::Editor::PrefabEditorWorkflow().ConnectExistingPrefabInstance({
			nullptr,
			m_prefabAssetId,
			m_prefabSubAssetKey,
			m_sceneAssetId,
			false,
			&m_artifact
		}, root);
		if (connected.status != NLS::Editor::PrefabEditorOperationStatus::Committed ||
			!connected.instance.has_value())
		{
			error = DescribePrefabOperationFailure(
				connected,
				"The saved Prefab could not be connected to the GameObject.");
			return false;
		}

		editorContext.prefabInstanceRegistry.Register(std::move(*connected.instance));
		return true;
	}

	NLS::Editor::UndoCommandInfo m_info;
	NLS::Editor::SceneObjectUndoTarget m_root;
	NLS::Core::AssetId m_prefabAssetId;
	NLS::Core::AssetId m_sceneAssetId;
	std::string m_prefabSubAssetKey;
	NLS::Engine::PrefabArtifact m_artifact;
    std::optional<NLS::Editor::PrefabInstanceRecord> m_previousInstance;
    NLS::Editor::UndoCommandPtr m_fileCommand;
};

NLS::Editor::UndoCommandPtr MakeSaveHierarchyPrefabUndoCommand(
	NLS::Engine::GameObject& gameObject,
	const NLS::Editor::UndoScopeId& sceneScope,
	const std::filesystem::path& projectRoot,
	const std::filesystem::path& prefabPath,
	const std::string& prefabResourcePath,
	const NLS::Core::AssetId prefabAssetId,
	const NLS::Core::AssetId sceneAssetId)
{
	auto rootTarget = NLS::Editor::SceneObjectUndoTarget::Capture(gameObject, sceneScope);
	if (!rootTarget.has_value() || !prefabAssetId.IsValid())
		return {};

	auto saved = NLS::Editor::PrefabUtilityFacade().SaveAsPrefabAsset(
		gameObject,
		prefabAssetId,
		std::filesystem::path(prefabResourcePath));
	if (saved.status != NLS::Editor::PrefabOperationStatus::Committed ||
		!saved.artifact.has_value() || saved.prefabSourceText.empty())
	{
		NLS_LOG_WARNING(
			"Save As Prefab was rejected: " +
			DescribePrefabOperationFailure(saved, "The GameObject could not be serialized as a Prefab."));
		return {};
	}

	auto fileCommand = NLS::Editor::MakeCreateFileCommand(
		projectRoot,
		prefabPath,
		saved.prefabSourceText,
		prefabAssetId.ToString(),
		"Save As Prefab",
		prefabAssetId);
	if (!fileCommand)
		return {};

	NLS::Editor::UndoCommandInfo info;
	info.label = "Save As Prefab";
	info.sourceModule = "Asset Browser";
	info.scopes = {
		sceneScope,
		NLS::Editor::MakeInspectorAssetUndoScope(prefabResourcePath, prefabAssetId.ToString())};
	info.affected = {
		rootTarget->GetAffectedKey(),
		prefabPath.lexically_normal().string(),
		NLS::Core::GetAssetMetaPath(prefabPath).lexically_normal().string()};
	info.writeThroughScopes = {info.scopes.back()};
	info.estimatedBytes = sizeof(SaveHierarchyPrefabUndoCommand) +
		prefabResourcePath.size() + saved.prefabSourceText.size() +
		rootTarget->GetAffectedKey().size();

    return std::make_unique<SaveHierarchyPrefabUndoCommand>(
        std::move(info),
        std::move(*rootTarget),
        prefabAssetId,
        sceneAssetId,
        "prefab:" + prefabPath.stem().generic_string(),
        std::move(*saved.artifact),
        std::move(fileCommand));
}


bool AssetBrowser::QueueProjectAssetReimport(const std::string& assetPath)
{
    const auto database = GetAssetDatabaseSnapshot();
    if (!database || !assetPath.starts_with("Assets/") || NLS::Editor::AssetDatabase::AssetPathToGUID(*database, assetPath).empty())
        return false;
    AssetBrowserItem item;
    item.sourceAssetPath = assetPath;
    item.selectionResourcePath = assetPath;
    item.absolutePath = ProjectRootFromAssetsFolder(m_projectAssetFolder) / assetPath;
    // Reimport must work when the published artifact is stale or missing.
    const auto meta = NLS::Core::AssetMeta::Load(item.absolutePath.string() + ".meta");
    if (!meta) return false;
    item.assetId = meta->id;
    return ReimportProjectAssetAsync(m_projectAssetFolder, item);
}

bool NLS::Editor::CanSaveHierarchyObjectAsNewPrefab(
    const bool hasUndoContext,
    const PrefabInstanceRecord* instance,
    const bool hasSceneUndoScope)
{
    return hasUndoContext && !IsConnectedPrefabRoot(instance) && hasSceneUndoScope;
}

namespace
{
std::vector<AssetBrowser*> g_assetBrowserInstances;
AssetBrowser* g_activeAssetBrowser = nullptr;
}

AssetBrowser* AssetBrowser::GetActiveInstance()
{
	if (g_activeAssetBrowser != nullptr &&
		std::find(g_assetBrowserInstances.begin(), g_assetBrowserInstances.end(), g_activeAssetBrowser) !=
			g_assetBrowserInstances.end())
	{
		return g_activeAssetBrowser;
	}
	return g_assetBrowserInstances.empty() ? nullptr : g_assetBrowserInstances.front();
}

AssetBrowser* AssetBrowser::GetFocusedInstance()
{
	for (auto* instance : g_assetBrowserInstances)
		if (instance != nullptr && instance->HasCurrentKeyboardFocus())
			return instance;
	return nullptr;
}

void AssetBrowser::OnFocusChanged(const bool focused)
{
	if (focused)
		g_activeAssetBrowser = this;
}

AssetBrowser::AssetBrowser
(
	const std::string& p_title,
	bool p_opened,
	const std::string& p_engineAssetFolder,
	const std::string& p_projectAssetFolder,
	const std::string& p_editorAssetFolder,
	NLS::Editor::AssetThumbnailFeatureConfig thumbnailFeatureConfig
) :
	UI::Panel({.name = p_title, .identity = p_title == "Asset Browser" ? "asset-browser" : p_title, .dock = UI::EPanelDock::Bottom, .opened = p_opened, .minSize = {230.0f, 250.0f}}),
	m_engineAssetFolder(p_engineAssetFolder),
	m_projectAssetFolder(p_projectAssetFolder),
	m_editorAssetFolder(p_editorAssetFolder),
	m_thumbnailFeatureConfig(std::move(thumbnailFeatureConfig)),
	m_thumbnailService(m_thumbnailFeatureConfig)
{
	// The Inspector's object reference Ping publishes an asset selection here so
	// the browser can reveal it instead of leaving the request unconsumed.
	m_editorSelectionListener =
		NLS::Editor::EditorSelectionService::Get().SelectionChangedEvent +=
		[this](const NLS::Editor::InspectorTargetSet& targets)
		{
			HandleEditorSelectionChanged(targets);
		};
	m_thumbnailRenderScheduler.SetAdaptiveBudgetEnabled(
		m_thumbnailFeatureConfig.adaptiveBudget);
	if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorActions>() &&
		EDITOR_CONTEXT(residentPrefabPreviewRegistry) != nullptr)
	{
		m_residentPrefabPreviewRegistry = EDITOR_CONTEXT(residentPrefabPreviewRegistry);
	}
	else
	{
		m_residentPrefabPreviewRegistry =
			NLS::Editor::ResidentPrefabPreviewRegistry::Create();
	}
	m_lastResidentPrefabThumbnailWakeRevision =
		m_residentPrefabPreviewRegistry->GetThumbnailWakeRevision();
	NLS::Editor::SetObjectReferencePickerAssetRoots(
		NLS::Editor::MakeProjectEditorAssetRoots(ProjectRootFromAssetsFolder(m_projectAssetFolder)));
    g_assetBrowserInstances.push_back(this);
    g_activeAssetBrowser = this;
    if (g_assetBrowserInstances.size() == 1u)
    {
        NLS::Editor::SetObjectReferencePickerEntriesProvider([]()
        {
            auto* active = AssetBrowser::GetActiveInstance();
            return active != nullptr && active->m_projectAssetDatabaseReady && active->m_projectAssetDatabaseSnapshot
                ? NLS::Editor::BuildObjectReferencePickerEntries(*active->m_projectAssetDatabaseSnapshot)
                : std::vector<NLS::Editor::ObjectReferencePickerEntry>{};
        });
    }

    if (!NLS::Core::FilesystemQuery::Exists(m_projectAssetFolder).value)
	{
		// Fail-fast preserved: the throwing create_directories aborted here, and the rewrite still does.
		{
			std::string directoryDiagnostics;
			if (!NLS::Core::GetFileSystem().CreatePath(m_projectAssetFolder, &directoryDiagnostics))
				throw std::runtime_error("the Assets folder could not be created: " +
					m_projectAssetFolder + " (" + directoryDiagnostics + ")");
		}

		NLS::Dialogs::MessageBox message
		(
			"Assets folder not found",
			"The \"Assets/\" folders hasn't been found in your project directory.\nIt has been automatically generated",
            NLS::Dialogs::MessageBox::EMessageType::WARNING,
            NLS::Dialogs::MessageBox::EButtonLayout::OK
		);
	}

	m_assetThumbnailPool = std::make_shared<NLS::Editor::AssetThumbnailPool>();
	m_assetThumbnailPool->SetTextureCallbacks(
		RegisterThumbnailView,
		[](const auto& view, bool) { ReleaseThumbnailView(view); });

	if (EDITOR_CONTEXT(window) != nullptr)
	{
		m_windowDroppedFilesListener = EDITOR_CONTEXT(window)->DroppedFilesEvent.AddListener(
			[this](std::vector<std::string> paths)
			{
				NLS::Editor::EnqueueAssetBrowserExternalDroppedFiles(
					m_pendingExternalDroppedFiles,
					std::move(paths));
			});
	}

	if (NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
	{
		auto& undoService = NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>();
		m_assetUndoHistoryListener = undoService.SubscribeHistoryChanged([this](const NLS::Editor::UndoHistoryEvent& event)
		{
			if (!event.command.has_value())
				return;
			const bool importerApply = event.command->sourceModule == "Inspector" &&
				event.command->mergeKey == "Importer.Settings";
			const bool importerStarted = importerApply &&
				event.kind == NLS::Editor::UndoHistoryEventKind::PendingStarted;
			const bool commandApplied = event.kind == NLS::Editor::UndoHistoryEventKind::CommandApplied &&
				(importerApply || event.command->sourceModule == "Asset Browser");
			if (!importerStarted && !commandApplied)
			{
				return;
			}

			RecordAssetBrowserUndoWatcherSuppressions(
				m_assetBrowserUndoWatcherSuppressions,
				*event.command);
			if (importerStarted)
				return;
			if (importerApply)
			{
				RequestRefresh();
				return;
			}

			std::unordered_set<std::string> changedProjectPaths;
			for (const auto& affected : event.command->affected)
			{
				const std::filesystem::path affectedPath(affected);
				if (!affectedPath.is_absolute())
					continue;

				const auto projectPath = EditorAssetPathFromAbsolutePath(
					m_projectAssetFolder,
					affectedPath.string());
				if (!projectPath.empty())
					changedProjectPaths.insert(NormalizeProjectBrowserPath(projectPath));
			}
            ApplyCommittedPrefabChanges(changedProjectPaths);
            if (!changedProjectPaths.empty())
            {
                ScheduleProjectAssetPreimport({AssetPreimportReason::AssetCopiedOrMoved,
                                               std::vector<std::filesystem::path>(changedProjectPaths.begin(), changedProjectPaths.end())});
            }
            else
                RequestRefresh();
		});
	}

	Fill();
}

AssetBrowser::~AssetBrowser()
{
	StopBackgroundWork();
	if (m_editorSelectionListener != NLS::InvalidListenerID)
	{
		NLS::Editor::EditorSelectionService::Get().SelectionChangedEvent.RemoveListener(
			m_editorSelectionListener);
		m_editorSelectionListener = NLS::InvalidListenerID;
	}

	if (EDITOR_CONTEXT(window) != nullptr && m_windowDroppedFilesListener != 0u)
		EDITOR_CONTEXT(window)->DroppedFilesEvent.RemoveListener(m_windowDroppedFilesListener);
	if (m_assetUndoHistoryListener != 0u &&
		NLS::Core::ServiceLocator::Contains<NLS::Editor::EditorUndoService>())
	{
		NLS::Core::ServiceLocator::Get<NLS::Editor::EditorUndoService>()
			.UnsubscribeHistoryChanged(m_assetUndoHistoryListener);
	}

	if (m_projectAssetDatabaseRefresh.has_value())
		AbandonProjectAssetDatabaseRefreshFuture(m_projectAssetDatabaseRefresh->future);
	for (auto& refresh : m_retiredProjectAssetDatabaseRefreshes)
		AbandonProjectAssetDatabaseRefreshFuture(refresh.future);
	m_projectAssetDatabaseRefresh.reset();
	m_retiredProjectAssetDatabaseRefreshes.clear();
	RetireCurrentProjectAssetDatabase();

	if (m_currentFolderItemsRefresh.has_value())
		AbandonAssetBrowserFuture(m_currentFolderItemsRefresh->future);
	m_currentFolderItemsRefresh.reset();
	m_pendingCurrentFolderItemsRefresh.reset();
	NLS::Editor::CloseAssetBrowserLatestRequestCoordinator(m_currentFolderItemsRefreshCoordinator);

	if (m_projectFolderTreeRefresh.has_value())
		AbandonAssetBrowserFuture(m_projectFolderTreeRefresh->future);
	for (auto& refresh : m_retiredProjectFolderTreeRefreshes)
		AbandonAssetBrowserFuture(refresh.future);
	m_projectFolderTreeRefresh.reset();
	m_retiredProjectFolderTreeRefreshes.clear();

	if (m_objectReferencePickerRefresh.has_value())
		AbandonAssetBrowserFuture(m_objectReferencePickerRefresh->future);
	m_objectReferencePickerRefresh.reset();
	m_pendingObjectReferencePickerRefresh.reset();
	NLS::Editor::CloseAssetBrowserLatestRequestCoordinator(m_objectReferencePickerRefreshCoordinator);

	AbandonAssetBrowserFuture(m_watcherStartup);
	AbandonAssetBrowserFuture(m_standardPbrShaderPassPrewarm);
    AbandonAssetBrowserFuture(m_previewShaderRefresh);

	std::erase(g_assetBrowserInstances, this);
	if (g_activeAssetBrowser == this)
		g_activeAssetBrowser = g_assetBrowserInstances.empty() ? nullptr : g_assetBrowserInstances.back();
	if (g_assetBrowserInstances.empty())
	{
		NLS::Editor::SetObjectReferencePickerEntriesProvider({});
		NLS::Editor::SetObjectReferencePickerEntries({});
	}
}

void AssetBrowser::StartVcsStatusRefresh()
{
	if (m_vcsStatusFutureValid)
		return;
	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder).generic_string();
	if (projectRoot.empty())
		return;
	try
	{
		m_vcsStatusFuture = ScheduleAssetBrowserJobFuture(
			"AssetBrowser.VcsStatus",
			[projectRoot] { return ReadAssetBrowserGitStatus(projectRoot); });
		m_vcsStatusFutureValid = true;
		m_vcsStatusFutureGeneration = ++m_vcsStatusGeneration;
	}
	catch (...)
	{
		m_vcsStatusFutureValid = false;
	}
}

void AssetBrowser::PumpVcsStatusRefresh()
{
	if (!m_vcsStatusLoaded && !m_vcsStatusFutureValid)
		StartVcsStatusRefresh();
	if (!m_vcsStatusFutureValid)
		return;
	if (m_vcsStatusFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;
	try
	{
		if (m_vcsStatusFutureGeneration == m_vcsStatusGeneration)
        {
            auto next = m_vcsStatusFuture.get();
            if (next != m_vcsStatus)
            {
                m_vcsStatus = std::move(next);
                MarkContentDirty();
            }
        }
	}
	catch (...)
	{
	}
	m_vcsStatusFutureValid = false;
	m_vcsStatusLoaded = true;
}

void AssetBrowser::Fill()
{
    LoadBrowserPreferences();
    StartVcsStatusRefresh();
    RebuildProjectAssetPresentation(NLS::Editor::BuildAssetBrowserRefreshPlan(
        NLS::Editor::AssetBrowserRefreshReason::InitialBuild));
}

void AssetBrowser::Clear()
{
	DestroyCachedThumbnailTextures(false);
	m_thumbnailResultsByItemKey.clear();
	m_thumbnailItemKeyByCacheKey.clear();
	m_thumbnailItemKeyByPresentationKey.clear();
	m_assetThumbnailsByCacheKey.clear();
	m_lastThumbnailGenerationScopeKey.clear();
	m_thumbnailGenerationScopeDirty = true;
	m_pendingThumbnailScopeItems.clear();
	m_pendingThumbnailScopeOffset = 0u;
	m_pendingThumbnailRequestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
	m_pendingThumbnailRequestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
	m_thumbnailScopeBuildInProgress = false;
	m_thumbnailService.ClearQueuedRequests();
    MarkContentDirty();
}

void AssetBrowser::Refresh()
{
	RefreshPreservingExpandedFolders();
}

void AssetBrowser::PumpPresentation()
{
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PumpPresentation");
	EnsureThumbnailTextureDeviceIdentity();
	if (m_residentPrefabPreviewRegistry != nullptr)
	{
		const auto wakeRevision =
			m_residentPrefabPreviewRegistry->GetThumbnailWakeRevision();
		if (wakeRevision != m_lastResidentPrefabThumbnailWakeRevision)
		{
			m_lastResidentPrefabThumbnailWakeRevision = wakeRevision;
			m_thumbnailGenerationScopeDirty = true;
		}
	}
	const double now = BrowserSeconds();
	bool deleteActionDown = false;
	if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
	{
	    const auto* user = NLS_SERVICE(EditorShortcutService).GetInputUser();
	    static const auto action = Guid::NewDeterministic("editor.action.asset-browser.delete");
	    if (user) deleteActionDown = user->GetActionState(user->FindAction(action)).actuated;
	}
    const auto pointer = NLS::Editor::CaptureEditorInputFrame(*EDITOR_CONTEXT(inputManager));
    const bool deleteActionInputsReleased = !deleteActionDown && !pointer.mouse[0] && !pointer.mouse[1];
	if (m_projectDeleteActionAwaitingRelease &&
		deleteActionInputsReleased &&
		now >= m_projectDeleteActionSuppressedUntil)
	{
		m_projectDeleteActionAwaitingRelease = false;
	}
	if (m_projectBrowserInlineRename.pending &&
		now - m_projectBrowserInlineRename.pendingSince > kAssetBrowserInlineRenamePendingMaxSeconds)
	{
		m_projectBrowserInlineRename.pending = false;
	}
    const bool pointerInputPending = IsHovered() && (pointer.mouse[0] || pointer.mouse[1] || pointer.mouse[2]);
	if (pointerInputPending)
		PrioritizeAssetBrowserUiFeedback();
	const bool uiFeedbackPriorityActive = IsAssetBrowserUiFeedbackPriorityActive();
	const bool interactive = IsAssetBrowserInteractive();
	const bool editorWindowClosing = IsEditorWindowClosing();
	const bool sceneReadbackValidationActive = IsEditorSceneReadbackValidationActive();
	if (editorWindowClosing)
	{
		ShutdownThumbnailPipeline();
		return;
	}
	PumpStandardPbrShaderPassPrewarm();
	ProcessPendingAssetPing();
	if (!editorWindowClosing &&
		!sceneReadbackValidationActive &&
		!interactive &&
		m_thumbnailPreviewRenderer == nullptr)
	{
		(void)EnsureThumbnailPreviewRenderer();
	}
    if (!m_thumbnailTextureRetryAfterFrameByPath.empty())
    {
        std::vector<std::string> due;
        std::erase_if(m_thumbnailTextureRetryAfterFrameByPath, [&](const auto& entry)
                      {
            if (!IsThumbnailImageRequested(entry.first))
                return true;
            if (entry.second > m_thumbnailTextureFrameSerial)
                return false;
            due.push_back(entry.first);
            return true; });
        for (const auto& path : due)
        {
            const auto color = m_thumbnailTextureColorSpacesByPath.find(path);
            if (color != m_thumbnailTextureColorSpacesByPath.end())
                QueueCachedThumbnailTextureLoad(path, color->second);
        }
    }
    const AssetBrowserCachedThumbnailTexturePumpInput texturePumpInput{
        interactive,
        m_thumbnailTextureLoadQueue.size(),
        m_thumbnailTextureDecodes.size(),
        m_pendingThumbnailTextureUploadsByPath.size(),
        0u,
        kMaxAssetBrowserThumbnailTextureLoadsPerFrame,
    };
    const auto texturePumpDecision = PlanAssetBrowserCachedThumbnailTexturePump(texturePumpInput);
    if (texturePumpDecision.shouldPump)
	{
		const std::string texturePumpTelemetryPath = m_selectedProjectFolder + "|texture-pump";
		const size_t texturePumpTelemetryItemCount =
			m_thumbnailTextureLoadQueue.size() +
			m_thumbnailTextureDecodes.size() +
			m_pendingThumbnailTextureUploadsByPath.size();
		AssetBrowserArtifactTelemetryScope texturePumpTelemetry {
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePump,
			std::chrono::steady_clock::now(),
			&texturePumpTelemetryPath,
			&texturePumpTelemetryItemCount,
			kAssetBrowserThumbnailUiDrawTelemetryMinimum
		};
        PumpQueuedCachedThumbnailTextureLoads(kMaxAssetBrowserThumbnailTextureLoadsPerFrame);
    }
	PumpRetiredProjectAssetDatabaseRefreshes();
	PumpProjectFolderTreeRefresh();
	PumpCurrentFolderItemsRefresh();
	if (m_projectAssetDatabaseRefresh.has_value())
	{
		auto& refresh = *m_projectAssetDatabaseRefresh;
		if (!refresh.future.valid())
		{
			const auto diagnostic = std::string("Asset Browser database refresh future became invalid for project root \"") +
				refresh.root.generic_string() + "\".";
			NLS::Editor::FailAssetBrowserAsyncRefresh(m_projectAssetDatabaseRefreshState, diagnostic);
			NLS_LOG_ERROR(diagnostic);
			m_projectAssetDatabaseRefresh.reset();
		}
		else if (refresh.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			AssetDatabaseRefreshResult result;
			try
			{
				result = refresh.future.get();
			}
			catch (const std::exception& exception)
			{
				result.diagnostic = std::string("Asset Browser database refresh worker failed for project root \"") +
					refresh.root.generic_string() + "\": " + exception.what();
			}
			catch (...)
			{
				result.diagnostic = std::string("Asset Browser database refresh worker failed for project root \"") +
					refresh.root.generic_string() + "\": unknown error.";
			}

			const auto refreshRoot = refresh.root.lexically_normal();
			m_projectAssetDatabaseRefresh.reset();
			const bool currentRefresh =
				!refreshRoot.empty() &&
				refreshRoot == m_projectAssetDatabaseRoot.lexically_normal();
            if (currentRefresh && result.snapshot)
            {
                PublishProjectAssetSnapshot(std::move(result.snapshot));
            }
            else if (currentRefresh)
            {
                if (result.diagnostic.empty())
                {
                    result.diagnostic = std::string("Asset Browser database refresh produced no usable snapshot for project root \"") + refreshRoot.generic_string() + "\".";
                }
                NLS::Editor::FailAssetBrowserAsyncRefresh(
                    m_projectAssetDatabaseRefreshState,
                    result.diagnostic);
                NLS_LOG_ERROR(result.diagnostic);
            }
            RetireProjectAssetDatabaseResult(std::move(result));
            if (m_projectAssetDatabaseRefreshQueuedAfterInFlight)
            {
                m_projectAssetDatabaseRefreshQueuedAfterInFlight = false;
                RebuildProjectAssetPresentation(NLS::Editor::BuildAssetBrowserRefreshPlan(
                    NLS::Editor::AssetBrowserRefreshReason::AssetDatabaseMutation));
            }
        }
    }
    PumpObjectReferencePickerEntriesRefresh();
    if (!uiFeedbackPriorityActive && !editorWindowClosing && !sceneReadbackValidationActive)
    {
        const bool sceneViewCameraNavigationActive = EDITOR_PANEL(NLS::Editor::SceneView, "Scene View").IsCameraNavigationActive();
        const auto thumbnailPumpPermissions = NLS::Editor::PlanAssetBrowserPostDrawThumbnailPump({interactive,
                                                                                                  sceneViewCameraNavigationActive,
                                                                                                  now,
                                                                                                  m_lightGpuThumbnailGenerationDeferredUntil,
                                                                                                  m_heavyGpuThumbnailGenerationDeferredUntil});
        PumpThumbnailGeneration(
            thumbnailPumpPermissions.allowGpuPreviewStart,
            thumbnailPumpPermissions.allowHeavyGpuPreview,
            true,
            sceneViewCameraNavigationActive);
    }

    const bool canApplyRequestedRefresh = !interactive && m_refreshRequested && BrowserSeconds() >= m_refreshRequestedAfter && !m_projectBrowserInlineRename.active && !m_projectBrowserInlineRename.pending;
    if (canApplyRequestedRefresh)
    {
        m_refreshRequested = false;
        m_refreshRequestedAfter = 0.0;
        m_projectFolderTreeRefreshRequested = false;
        RefreshPreservingExpandedFolders();
    }
    else if (!interactive && m_projectFolderTreeRefreshRequested)
    {
        m_projectFolderTreeRefreshRequested = false;
        RebuildProjectFolderTreePresentation();
    }
}

void AssetBrowser::PumpFileWatchers()
{
    // Only the primary browser receives this tick, including when a tab is hidden.
    if (!IsEditorWindowClosing())
    {
        for (auto* browser : g_assetBrowserInstances)
            browser->PumpFolderMoves();
    }
    const auto effectsRevision = Engine::ScenePreviewEffectsRevision();
    if (effectsRevision != m_previewEffectsRevision)
    {
        m_previewEffectsRevision = effectsRevision;
        m_thumbnailGenerationScopeDirty = true;
        MarkContentDirty();
    }
    const auto now = BrowserSeconds();
    // A retained workspace can skip panel preparation while its cached frame is displayed.
    const bool idleViewport = IsOpened() && m_visibleThumbnailItemsKnown && !m_visibleThumbnailItems.empty() && now - m_previousFrameAt >= 0.1;
    if (idleViewport && !m_thumbnailPipelineShutdown && !IsEditorWindowClosing())
    {
        const bool textureWork = !m_thumbnailTextureLoadQueue.empty() || !m_thumbnailTextureDecodes.empty() || !m_pendingThumbnailTextureUploadsByPath.empty() || !m_thumbnailTextureRetryAfterFrameByPath.empty();
        const bool generationWork = m_thumbnailGenerationScopeDirty || m_thumbnailScopeBuildInProgress || m_thumbnailService.GetQueuedRequestCount() != 0u || m_thumbnailService.HasInFlightRequest();
        const bool pending = textureWork || generationWork || m_thumbnailService.HasQueuedGpuPreviewReadback() || m_thumbnailService.HasQueuedGpuPreviewResourceContinuation();
        if (pending)
            (void)SynchronizeContent();
    }

    const bool checkSources = !m_thumbnailPipelineShutdown && now >= m_nextPreviewShaderRefresh;
    if (checkSources && (!m_previewShaderRefresh.valid() || m_previewShaderRefresh.wait_for(std::chrono::seconds(0)) == std::future_status::ready))
    {
        m_nextPreviewShaderRefresh = now + 1.0;
        try
        {
            if (m_previewShaderRefresh.valid())
                (void)m_previewShaderRefresh.get();
            m_previewShaderRefresh = ScheduleAssetBrowserJobFuture("AssetBrowser.RefreshPreviewShaders", []
                                                                   { return Engine::RefreshScenePreviewShaders(); });
        }
        catch (const std::exception& error)
        {
            NLS_LOG_WARNING(std::string("Preview shader refresh failed: ") + error.what());
        }
    }

	if (!m_watchersStartupQueued)
		StartWatchersAsync();

	CompleteWatcherStartupIfReady();
	if (m_startupWatcherPreimportGateOpen)
		ConsumeWatcherChangesAndSchedulePreimport();
}

void AssetBrowser::PrepareStartupWatchers()
{
	if (!m_watchersStartupQueued)
		StartWatchersSynchronously();

	if (m_watcherStartup.valid() &&
		m_watcherStartup.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
	{
		m_watcherStartup.wait();
	}

	CompleteWatcherStartupIfReady();
	ConsumeWatcherChangesAndSchedulePreimport();
	RequestRefresh();
}

void AssetBrowser::AdoptStartupWatchers(
	AssetFileWatcher engineAssetsWatcher,
	AssetFileWatcher projectAssetsWatcher)
{
	CompleteWatcherStartupIfReady();
	if (m_watcherStartup.valid())
		AbandonAssetBrowserFuture(m_watcherStartup);

	m_engineAssetsWatcher = std::move(engineAssetsWatcher);
	m_projectAssetsWatcher = std::move(projectAssetsWatcher);
	m_watchersStartupQueued = true;
	m_watchersReadyRefreshQueued = true;
    m_startupWatcherPreimportGateOpen = false;
    if (!m_engineAssetsWatcher.IsReady() || !m_projectAssetsWatcher.IsReady())
        RequestRefresh();
}

NLS::Editor::StartupWatcherPreimportResult AssetBrowser::RunStartupWatcherPreimport(
	const NLS::Editor::StartupAssetPreimportProgressSink& progressSink)
{
	using namespace NLS::Editor;

	CompleteWatcherStartupIfReady();
	StartupWatcherPreimportResult result;
	result.succeeded = true;
	for (;;)
	{
		const auto projectAssetChanges = m_projectAssetsWatcher.ConsumeChangedPaths();
		const auto engineAssetChanges = m_engineAssetsWatcher.ConsumeChangedPaths();
		if (!engineAssetChanges.empty())
		{
			NLS_LOG_INFO(
				"[Startup] Asset watcher engine changes during startup count=" +
				std::to_string(engineAssetChanges.size()) +
				" first=" +
				engineAssetChanges.front().string());
			RequestRefresh();
		}
		if (projectAssetChanges.empty())
			return result;
		NLS_LOG_INFO(
			"[Startup] Asset watcher project changes during startup count=" +
			std::to_string(projectAssetChanges.size()) +
			" first=" +
			projectAssetChanges.front().string());
		result.requiresRuntimeAssetRefresh = true;

		std::vector<std::filesystem::path> relativeChanges;
		relativeChanges.reserve(projectAssetChanges.size());
		const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
		for (const auto& changedPath : projectAssetChanges)
		{
			auto relative = changedPath.lexically_relative(projectRoot);
			if (relative.empty() || relative.is_absolute())
				relative = changedPath;
			relativeChanges.push_back(relative.lexically_normal());
		}

        const auto databaseRoots = MakeProjectEditorAssetRoots(projectRoot);
        NLS::Editor::AssetDatabase::SetResidentPrefabPreviewRegistry(m_residentPrefabPreviewRegistry, databaseRoots);
        ImportProgressTracker tracker;
		if (progressSink)
			tracker.Subscribe(progressSink);
		AssetPreimportScheduler preimportScheduler;
        const auto imported = preimportScheduler.Run(
            databaseRoots,
            tracker,
            {AssetPreimportReason::FileWatcherChanged, std::move(relativeChanges)});
        result.succeeded = result.succeeded && imported;
	}
}

NLS::Editor::StartupWatcherPreimportResult AssetBrowser::CompleteStartupWatcherPreimportGate(
	const NLS::Editor::StartupAssetPreimportProgressSink& progressSink)
{
	const auto imported = RunStartupWatcherPreimport(progressSink);
	if (!imported.succeeded)
		return imported;

    m_startupWatcherPreimportGateOpen = true;
    if (imported.requiresRuntimeAssetRefresh)
        RequestRefresh();
    return imported;
}

void AssetBrowser::OpenStartupWatcherPreimportGateDeferred()
{
	// A background startup import is still running: open the gate now so
	// later watcher changes flow through the normal per-frame path (which
	// defers assets whose import is in progress) instead of blocking here.
	CompleteWatcherStartupIfReady();
	m_startupWatcherPreimportGateOpen = true;
	RequestRefresh();
}

void AssetBrowser::CompleteWatcherStartupIfReady()
{
	if (m_watcherStartup.valid() &&
		m_watcherStartup.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
	{
		auto startup = m_watcherStartup.get();
		m_engineAssetsWatcher = std::move(startup.engineAssetsWatcher);
		m_projectAssetsWatcher = std::move(startup.projectAssetsWatcher);
		for (const auto& diagnostic : startup.diagnostics)
			NLS_LOG_WARNING(diagnostic.message);
		if (!m_watchersReadyRefreshQueued)
		{
			m_watchersReadyRefreshQueued = true;
			RequestRefresh();
		}
	}
}

void AssetBrowser::ConsumeWatcherChangesAndSchedulePreimport()
{
	if (!m_startupWatcherPreimportGateOpen)
		return;

	auto engineAssetChanges = m_engineAssetsWatcher.ConsumeChangedPaths();
	auto projectAssetChanges = m_projectAssetsWatcher.ConsumeChangedPaths();
    engineAssetChanges.insert(engineAssetChanges.end(),m_deferredEngineWatcherChanges.begin(),m_deferredEngineWatcherChanges.end());
    projectAssetChanges.insert(projectAssetChanges.end(),m_deferredProjectWatcherChanges.begin(),m_deferredProjectWatcherChanges.end());
    m_deferredEngineWatcherChanges.clear(); m_deferredProjectWatcherChanges.clear();
	NLS::Editor::DeferInProgressAssetWatcherChanges(
		projectAssetChanges,m_deferredProjectWatcherChanges,[this](const std::filesystem::path& path)
		{
			const auto source=SourceAssetPathForWatcherChange(path);
			const auto relative=EditorAssetPathFromAbsolutePath(m_projectAssetFolder,source.string());
			return NLS::Editor::AssetImporterFacade::IsReimportInProgress(relative.generic_string());
		});
	const bool engineAssetsChanged = !engineAssetChanges.empty();
	const bool projectAssetsChanged = !projectAssetChanges.empty();
	const bool csharpSourceChanged = std::any_of(
		projectAssetChanges.begin(),
		projectAssetChanges.end(),
		[](const std::filesystem::path& path)
		{
			auto extension = path.extension().string();
			std::transform(
				extension.begin(),
				extension.end(),
				extension.begin(),
				[](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return extension == ".cs";
		});
	const bool scriptSourceChanged = std::any_of(
		projectAssetChanges.begin(),
		projectAssetChanges.end(),
		[](const std::filesystem::path& path)
		{
			auto extension = path.extension().string();
			std::transform(
				extension.begin(),
				extension.end(),
				extension.begin(),
				[](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return extension == ".cs" || extension == ".lua";
		});
    if (scriptSourceChanged && EDITOR_EXEC(GetPlayModeController()).IsActive())
    {
        EDITOR_EXEC(StopPlaying());
        EDITOR_EXEC(PumpPlayRequests());
        if (EDITOR_EXEC(GetPlayModeController()).IsActive())
        {
            m_deferredEngineWatcherChanges=std::move(engineAssetChanges);
            m_deferredProjectWatcherChanges.insert(m_deferredProjectWatcherChanges.end(),
                std::make_move_iterator(projectAssetChanges.begin()),std::make_move_iterator(projectAssetChanges.end()));
            return;
        }
    }
	if (projectAssetsChanged)
	{
		std::vector<std::filesystem::path> relativeChanges;
		relativeChanges.reserve(projectAssetChanges.size());
		const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
		const auto now = std::chrono::steady_clock::now();
        PruneExpiredAssetBrowserUndoWatcherSuppressions(m_assetBrowserUndoWatcherSuppressions, now);
        std::vector<std::filesystem::path> externalProjectAssetChanges;
        externalProjectAssetChanges.reserve(projectAssetChanges.size());
        for (const auto& changedPath : projectAssetChanges)
        {
            if (IsSelfIssuedAssetBrowserWatcherChange(m_assetBrowserUndoWatcherSuppressions, changedPath, now))
                continue;

            externalProjectAssetChanges.push_back(changedPath);
            auto relative = changedPath.lexically_relative(projectRoot);
            if (relative.empty() || relative.is_absolute())
                relative = changedPath;
            relativeChanges.push_back(relative.lexically_normal());
        }
        if (!relativeChanges.empty())
        {
            auto externalWatcherScopeKeys = CollectExternalAssetWatcherUndoScopeKeys(
                m_projectAssetFolder,
                m_projectAssetSubAssetSnapshotIndex,
                externalProjectAssetChanges);
            ScheduleProjectAssetPreimport({AssetPreimportReason::FileWatcherChanged, std::move(relativeChanges)}, std::move(externalWatcherScopeKeys));
        }
    }
    if (csharpSourceChanged && EDITOR_CONTEXT(managedScriptDebugSession) != nullptr)
    {
        EDITOR_CONTEXT(managedScriptDebugSession)->SetEnabled(true);
        if (!EDITOR_CONTEXT(managedScriptDebugSession)->RequestBuild())
            NLS_LOG_WARNING("C# source changed, but the managed script build session is disabled or unavailable.");
    }
    if (scriptSourceChanged)
    {
        // WorkspaceRevision is content-derived. Re-run the generator after a
        // script add/remove/move so CPS and VS Code see the same project view;
        // WriteTextIfChanged keeps idle frames free of filesystem writes.
        const auto editorExecutable = NLS::Platform::GetCurrentExecutablePath();
        const auto brokerExecutable = editorExecutable.parent_path() /
#ifdef _WIN32
                                      "NullusDebugBroker.exe";
#else
                                      "NullusDebugBroker";
#endif
        NLS::Scripting::ScriptDebugSettings debugSettings;
        if (EDITOR_CONTEXT(scriptDebugService) != nullptr)
            debugSettings = EDITOR_CONTEXT(scriptDebugService)->GetSettings();
        const auto workspace = NLS::Editor::GenerateProjectDebugWorkspace(
            ProjectRootFromAssetsFolder(m_projectAssetFolder),
            editorExecutable,
            brokerExecutable,
            debugSettings.luaPandaPort,
            debugSettings.stopOnEntry);
        if (!workspace.success)
            NLS_LOG_WARNING("Script workspace synchronization failed: " + workspace.errorMessage);
        else if (EDITOR_CONTEXT(editorDebugEndpoint) != nullptr)
            EDITOR_CONTEXT(editorDebugEndpoint)->PublishEvent({{"type", "WorkspaceChanged"}, {"workspaceRevision", workspace.manifest.workspaceRevision}, {"visualStudioSolution", workspace.manifest.visualStudioSolution.string()}, {"visualStudioProject", workspace.manifest.visualStudioProject.string()}});
    }
    if (engineAssetsChanged && !projectAssetsChanged)
        RequestRefresh();
}

void AssetBrowser::RequestRefresh()
{
    m_refreshRequested = true;
    const double now = BrowserSeconds();
    m_refreshRequestedAfter = (std::max)(
        m_refreshRequestedAfter,
        now + kAssetBrowserRefreshDebounceSeconds);
}

void AssetBrowser::ScheduleProjectAssetPreimport(
	NLS::Editor::AssetPreimportRequest request,
	std::vector<std::string> externalWatcherScopeKeys)
{
	using namespace NLS::Editor;

	AssetPreimportScheduler scheduler;
	if (!scheduler.ShouldRunForReason(request.reason))
		return;

	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
	if (projectRoot.empty())
	{
		NLS_LOG_ERROR("Failed to resolve project root for asset preimport.");
		return;
	}

	if (m_projectAssetPreimportRunning)
	{
		m_pendingProjectAssetPreimportRequest = m_pendingProjectAssetPreimportRequest.has_value()
			? MergeAssetPreimportRequests(std::move(*m_pendingProjectAssetPreimportRequest), request)
			: std::move(request);
		AppendUniqueExternalAssetWatcherScopeKeys(
			m_pendingProjectAssetPreimportExternalWatcherScopeKeys,
			std::move(externalWatcherScopeKeys));
		return;
	}
	m_projectAssetPreimportRunning = true;
	AppendUniqueExternalAssetWatcherScopeKeys(externalWatcherScopeKeys, {});

	auto& tracker = EDITOR_CONTEXT(importProgressTracker);
    auto preimport = [projectRoot,
                      request = std::move(request),
                      externalWatcherScopeKeys = std::move(externalWatcherScopeKeys),
                      residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry,
                      &tracker]() mutable
    {
        const auto databaseRoots = MakeProjectEditorAssetRoots(projectRoot);
        NLS::Editor::AssetDatabase::SetResidentPrefabPreviewRegistry(residentPrefabPreviewRegistry, databaseRoots);
        NLS::Core::AssetDiagnostics diagnostics;
        AssetPreimportScheduler preimportScheduler;
        bool imported = false;
        try
        {
            imported = preimportScheduler.Run(databaseRoots, tracker, request);
        }
        catch (const std::exception& error)
        {
            NLS_LOG_ERROR(std::string("Asset preimport failed: ") + error.what());
        }
        AppendUniqueDiagnostics(diagnostics, NLS::Editor::AssetDatabase::GetDiagnostics(databaseRoots));
        auto snapshot = imported ? AssetDatabase::GetPublishedState(databaseRoots) : nullptr;
        auto complete = [projectRoot,
                         snapshot = std::move(snapshot),
                         reason = request.reason,
                         changedPaths = request.changedPaths,
                         externalWatcherScopeKeys = std::move(externalWatcherScopeKeys),
                         imported,
                         diagnostics = std::move(diagnostics)]() mutable
        {
            auto& assetBrowser = EDITOR_PANEL(NLS::Editor::AssetBrowser, "Asset Browser");
            assetBrowser.m_projectAssetPreimportRunning = false;
            if (imported && reason == NLS::Editor::AssetPreimportReason::FileWatcherChanged)
            {
                InvalidateExternalAssetWatcherUndoScopes(externalWatcherScopeKeys);
            }
            if (assetBrowser.m_pendingProjectAssetPreimportRequest.has_value())
            {
                auto pendingRequest = std::move(*assetBrowser.m_pendingProjectAssetPreimportRequest);
                assetBrowser.m_pendingProjectAssetPreimportRequest.reset();
                auto pendingExternalWatcherScopeKeys = std::move(
                    assetBrowser.m_pendingProjectAssetPreimportExternalWatcherScopeKeys);
                assetBrowser.m_pendingProjectAssetPreimportExternalWatcherScopeKeys.clear();
                assetBrowser.ScheduleProjectAssetPreimport(
                    std::move(pendingRequest),
                    std::move(pendingExternalWatcherScopeKeys));
            }
            else
            {
                if (assetBrowser.m_folderAssetImportTask.IsRunning())
                    assetBrowser.FinishFolderAssetImport(imported ? EditorTaskState::Succeeded : EditorTaskState::Failed);
                for (auto* browser : g_assetBrowserInstances)
                {
                    if (browser->m_projectAssetDatabaseRoot != projectRoot.lexically_normal())
                        continue;
                    if (snapshot)
                    {
                        browser->DiscardProjectAssetDatabaseRefresh();
                        browser->m_projectAssetDatabaseRefreshQueuedAfterInFlight = false;
                        browser->PublishProjectAssetSnapshot(snapshot);
                    }
                    else
                    {
                        browser->MarkProjectAssetDisplayItemsDirty();
                    }
                    browser->m_projectFolderTreeRefreshRequested = true;
                    browser->MarkContentDirty();
                }
            }
            if (imported)
            {
                EDITOR_CONTEXT(RequestRuntimeAssetDatabaseRefresh)();
                NLS_LOG_INFO(std::string("Asset preimport completed after ") + AssetPreimportReasonLabel(reason));
            }
            else
            {
                LogAssetPreimportFailureDetails(reason, changedPaths, {}, diagnostics);
            }
        };
        EDITOR_EXEC(DelayAction(std::move(complete)));
    };
    const auto queued = EDITOR_EXEC(TrackBackgroundTask(std::move(preimport)));
    if (!queued)
    {
        m_projectAssetPreimportRunning = false;
        if (m_folderAssetImportTask.IsRunning())
            FinishFolderAssetImport(EditorTaskState::Failed);
        NLS_LOG_ERROR("Failed to queue project asset preimport because the editor background task queue is at capacity.");
        RequestRefresh();
    }
}

void AssetBrowser::PublishProjectAssetSnapshot(std::shared_ptr<const AssetDatabasePublishedState> snapshot)
{
    InvalidateObjectReferencePickerEntriesRefresh();
    RetireCurrentProjectAssetDatabase();
    m_projectAssetDatabaseSnapshot = std::move(snapshot);
    m_thumbnailService.SetPreviewAssetSnapshot(m_projectAssetDatabaseSnapshot);
    ReleasePickerIcons(m_pickerIcons.Clear());
    PumpSearchTextures(true);
    m_searchDeliveries.clear();
    m_projectAssetDatabaseReady = true;
    m_pendingThumbnailRequestContext.assetDatabaseSnapshot = m_projectAssetDatabaseSnapshot;
    m_thumbnailGenerationScopeDirty = true;
    NLS::Editor::CompleteAssetBrowserAsyncRefresh(m_projectAssetDatabaseRefreshState);
    RefreshProjectAssetSubAssetSnapshotCache();
    RequestObjectReferencePickerEntriesRefresh();
    RebuildProjectAssetPresentation(NLS::Editor::BuildAssetBrowserRefreshPlan(
        NLS::Editor::AssetBrowserRefreshReason::AssetDatabaseReady));
}

void AssetBrowser::RefreshPreservingExpandedFolders()
{
	RebuildProjectAssetPresentation(NLS::Editor::BuildAssetBrowserRefreshPlan(
		NLS::Editor::AssetBrowserRefreshReason::AssetDatabaseMutation));
}

void AssetBrowser::RebuildProjectFolderTreePresentation()
{
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::RebuildProjectFolderTreePresentation");
	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
	AddProjectBrowserAncestorFolders(m_expandedProjectFolders, m_selectedProjectFolder);
	NLS::Editor::AssetBrowserFolderTreeBuildOptions treeOptions;
	treeOptions.expandedFolders = m_expandedProjectFolders;
	treeOptions.selectedFolder = m_selectedProjectFolder;
	StartProjectFolderTreeRefresh(projectRoot, std::move(treeOptions));
	if (m_projectFolderTree.projectRelativePath.empty())
	{
		m_projectFolderTree.displayName = "Assets";
		m_projectFolderTree.projectRelativePath = "Assets";
		m_projectFolderTree.absolutePath = projectRoot / "Assets";
	}
}

void AssetBrowser::RebuildProjectAssetPresentation(
    const NLS::Editor::AssetBrowserRefreshPlan refreshPlan)
{
    NLS_PROFILE_NAMED_SCOPE("AssetBrowser::RebuildProjectAssetPresentation");
    ++m_projectAssetPresentationGeneration;
    const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
    const auto resolved = NLS::Editor::ResolveAssetBrowserFolderSelection(
        projectRoot,
        m_selectedProjectFolder);
    m_selectedProjectFolder = resolved.projectRelativePath;
    m_currentBreadcrumb = NLS::Editor::BuildAssetBrowserBreadcrumb(m_selectedProjectFolder);

    if (refreshPlan.rebuildFolderTree || m_projectFolderTree.projectRelativePath.empty())
    {
        RebuildProjectFolderTreePresentation();
    }

    const bool rootChanged = projectRoot.empty() || m_projectAssetDatabaseRoot.lexically_normal() != projectRoot.lexically_normal();
    if (rootChanged)
    {
        InvalidateObjectReferencePickerEntriesRefresh();
        RetireCurrentProjectAssetDatabase();
        m_projectAssetDatabaseRoot = projectRoot.lexically_normal();
        m_projectAssetDatabaseReady = false;
        m_projectAssetSubAssetSnapshotIndex.reset();
        DiscardProjectAssetDatabaseRefresh();
        m_projectAssetDatabaseRefreshQueuedAfterInFlight = false;
        NLS::Editor::SetObjectReferencePickerEntries({});
        NLS::Editor::AppendObjectReferencePickerAuthoringDocuments();
        m_objectReferencePickerRefreshRequested = false;
        NLS::Editor::ResetAssetBrowserAsyncRefresh(m_projectAssetDatabaseRefreshState);
        NLS::Editor::ResetAssetBrowserAsyncRefresh(m_currentFolderItemsRefreshState);
        NLS::Editor::ResetAssetBrowserAsyncRefresh(m_objectReferencePickerRefreshState);
        m_selectedProjectItem.reset();
        m_unfilteredCurrentFolderItems.clear();
        m_currentFolderItems.clear();
        m_projectDisplayItems.clear();
        MarkProjectAssetDisplayItemsDirty();
        m_visibleThumbnailItems.clear();
        m_visibleThumbnailItemKeys.clear();
        m_visibleThumbnailImagePaths.clear();
        m_prefetchThumbnailItems.clear();
        m_prefetchThumbnailImagePaths.clear();
        m_visibleThumbnailItemsKnown = false;
        m_thumbnailResultsByItemKey.clear();
        m_thumbnailItemKeyByCacheKey.clear();
        m_thumbnailItemKeyByPresentationKey.clear();
        m_assetThumbnailsByCacheKey.clear();
        m_thumbnailService.ClearQueuedRequests();
    }

    const auto refreshScheduling = NLS::Editor::PlanAssetDatabaseRefreshScheduling(
        projectRoot.empty(),
        refreshPlan.refreshAssetDatabase,
        m_projectAssetDatabaseReady,
        m_projectAssetDatabaseRefresh.has_value() && m_projectAssetDatabaseRefresh->root.lexically_normal() == projectRoot.lexically_normal());
    if (refreshScheduling.queueRefreshAfterInFlight)
    {
        m_projectAssetDatabaseRefreshQueuedAfterInFlight = true;
        if (!m_projectAssetDatabaseReady)
            MarkProjectAssetDisplayItemsDirty();
        return;
    }
    if (refreshScheduling.startRefresh)
    {
        NLS::Editor::BeginAssetBrowserAsyncRefresh(m_projectAssetDatabaseRefreshState);
        try
        {
            m_projectAssetDatabaseRefresh = AssetDatabaseRefresh{
                projectRoot.lexically_normal(),
                ScheduleAssetBrowserJobFuture(
                    "AssetBrowser.ProjectAssetDatabaseRefresh",
                    [projectRoot = projectRoot.lexically_normal(),
                     forceRefresh = refreshPlan.refreshAssetDatabase,
                     residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry]() -> AssetDatabaseRefreshResult
                    {
                        AssetDatabaseRefreshResult result;
                        const auto context = std::string("Asset Browser database refresh failed for project root \"") + projectRoot.generic_string() + "\"";
                        try
                        {
                            const auto roots = NLS::Editor::MakeProjectEditorAssetRoots(projectRoot);
                            NLS::Editor::AssetDatabase::SetResidentPrefabPreviewRegistry(residentPrefabPreviewRegistry, roots);
                            // Context initializes these mounts before the browser is constructed.
                            if (!forceRefresh && NLS::Editor::AssetDatabase::IsInitialized(roots))
                            {
                                auto snapshot = NLS::Editor::AssetDatabase::GetPublishedState(roots);
                                if (snapshot && snapshot->sources && snapshot->sources->ok && snapshot->snapshotIndex && snapshot->snapshotIndex->status == NLS::Editor::EditorAssetSnapshotStatus::Valid)
                                {
                                    result.snapshot = std::move(snapshot);
                                    return result;
                                }
                            }
                            if (!NLS::Editor::AssetDatabase::Refresh(roots))
                            {
                                result.diagnostic = context + ": refresh returned false.";
                                return result;
                            }
                            result.snapshot = NLS::Editor::AssetDatabase::GetPublishedState(roots);
                        }
                        catch (const std::exception& exception)
                        {
                            result.snapshot.reset();
                            result.diagnostic = context + ": " + exception.what();
                        }
                        catch (...)
                        {
                            result.snapshot.reset();
                            result.diagnostic = context + ": unknown error.";
                        }
                        return result;
                    })};
        }
        catch (const std::exception& exception)
        {
            DiscardProjectAssetDatabaseRefresh();
            const auto diagnostic = std::string("Asset Browser database refresh failed to start for project root \"") + projectRoot.generic_string() + "\": " + exception.what();
            NLS::Editor::FailAssetBrowserAsyncRefresh(m_projectAssetDatabaseRefreshState, diagnostic);
            NLS_LOG_ERROR(diagnostic);
        }
        catch (...)
        {
            DiscardProjectAssetDatabaseRefresh();
            const auto diagnostic = std::string("Asset Browser database refresh failed to start for project root \"") + projectRoot.generic_string() + "\": unknown error.";
            NLS::Editor::FailAssetBrowserAsyncRefresh(m_projectAssetDatabaseRefreshState, diagnostic);
            NLS_LOG_ERROR(diagnostic);
        }
        if (!rootChanged && refreshScheduling.retainPublishedPresentation)
        {
            if (!m_projectAssetDatabaseReady)
                MarkProjectAssetDisplayItemsDirty();
            return;
        }
    }

    if (refreshPlan.rebuildCurrentFolderItems)
    {
        auto presentationBuildOptions = CurrentFolderBuildOptions();
        if (refreshPlan.clearCurrentFolderItemsBeforeAsyncRefresh)
        {
            NLS::Editor::AssetBrowserBuildOptions fallbackBuildOptions;
            fallbackBuildOptions.includeGeneratedSubAssets = false;
            fallbackBuildOptions.verifyGeneratedSubAssetManifests = false;
            fallbackBuildOptions.loadSourceAssetMetadataWithoutDatabase = true;
            fallbackBuildOptions.searchScope = m_effectiveSearchScope;
            fallbackBuildOptions.twoColumnLayout = m_twoColumnLayout;
            fallbackBuildOptions.hiddenPackages = m_showHiddenPackages ? std::unordered_set<std::string>{} : m_hiddenPackages;
            fallbackBuildOptions.selectedFolder = m_twoColumnLayout ? m_selectedProjectFolder : std::string("Assets");
            fallbackBuildOptions.expandedFolders = m_expandedProjectFolders;
            const bool fallbackSearchActive = NLS::Editor::AssetBrowserSearchQueryIsActive(presentationBuildOptions);
            if (fallbackSearchActive && m_effectiveSearchScope == NLS::Editor::AssetBrowserSearchScope::Packages)
                m_unfilteredCurrentFolderItems = NLS::Editor::BuildPackageAssetItems(projectRoot, fallbackBuildOptions);
            else if (fallbackSearchActive && m_effectiveSearchScope == NLS::Editor::AssetBrowserSearchScope::All)
            {
                m_unfilteredCurrentFolderItems = NLS::Editor::BuildRecursiveFolderAssetItems(
                    projectRoot,
                    std::vector<std::string>{"Assets"},
                    nullptr,
                    presentationBuildOptions);
                auto fallbackPackages = NLS::Editor::BuildPackageAssetItems(projectRoot, fallbackBuildOptions);
                m_unfilteredCurrentFolderItems.insert(m_unfilteredCurrentFolderItems.end(),
                                                      std::make_move_iterator(fallbackPackages.begin()),
                                                      std::make_move_iterator(fallbackPackages.end()));
            }
            else if (fallbackSearchActive)
                m_unfilteredCurrentFolderItems = NLS::Editor::BuildRecursiveFolderAssetItems(
                    projectRoot,
                    m_effectiveSearchScope == NLS::Editor::AssetBrowserSearchScope::AllAssets ? std::vector<std::string>{"Assets"} : std::vector<std::string>{m_selectedProjectFolder},
                    nullptr,
                    presentationBuildOptions);
            else if (!m_twoColumnLayout)
                m_unfilteredCurrentFolderItems = NLS::Editor::BuildRecursiveFolderAssetItems(
                    projectRoot,
                    std::vector<std::string>{"Assets"},
                    nullptr,
                    fallbackBuildOptions);
            else
                m_unfilteredCurrentFolderItems = NLS::Editor::BuildCurrentFolderAssetItems(
                    projectRoot,
                    m_selectedProjectFolder,
                    nullptr,
                    fallbackBuildOptions);
            m_currentFolderItems = NLS::Editor::FilterAssetBrowserItems(
                m_unfilteredCurrentFolderItems,
                presentationBuildOptions);
            m_projectDisplayItems = NLS::Editor::BuildAssetBrowserDisplayItems(
                m_currentFolderItems,
                {});
            m_thumbnailGenerationScopeDirty = true;
        }
        StartCurrentFolderItemsRefresh(
            projectRoot,
            m_selectedProjectFolder,
            presentationBuildOptions);
        return;
    }
    MarkProjectAssetDisplayItemsDirty();
}

void AssetBrowser::SelectProjectFolder(const std::string& projectRelativePath, bool keepSearch)
{
    const bool clearSearch = !keepSearch && HasActiveSearch() && m_effectiveSearchScope != AssetBrowserSearchScope::CurrentFolder;
    if (clearSearch)
        ClearBrowserFilters();

    const auto requested = NormalizeProjectBrowserPath(projectRelativePath);
    if (m_selectedProjectFolder == requested)
    {
        if (clearSearch)
        {
            m_gridOffset = 0.0f;
            RebuildProjectAssetPresentation(BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::FilterChange));
        }
        return;
    }

    m_selectedProjectFolder = requested;
    if (!HasActiveSearch())
        m_lastBrowseFolder = requested;
    m_gridOffset = 0.0f;
    m_selectedProjectItem.reset();
    m_selectionAnchor.reset();
    m_revealSelectedItem = false;
    CloseContextMenu();
    CancelInlineRenameProjectItem();
    const double now = BrowserSeconds();
    m_assetBrowserInteractiveUntil = now + kAssetBrowserScrollIdleDelaySeconds;
    m_lightGpuThumbnailGenerationDeferredUntil = now + kAssetBrowserScrollIdleDelaySeconds;
    m_heavyGpuThumbnailGenerationDeferredUntil = now + kAssetBrowserHeavyGpuThumbnailIdleDelaySeconds;
    m_thumbnailRenderScheduler.DeferHeavyGpuPreviewUntil(
        m_heavyGpuThumbnailGenerationDeferredUntil);
    AddProjectBrowserAncestorFolders(m_expandedProjectFolders, m_selectedProjectFolder);
    RebuildProjectAssetPresentation(NLS::Editor::BuildAssetBrowserRefreshPlan(
        NLS::Editor::AssetBrowserRefreshReason::FolderSelection));
}

std::unordered_set<std::string> AssetBrowser::ComputeReferencingSources()
{
	std::unordered_set<std::string> result;
	if (!m_projectAssetDatabaseSnapshot)
		return result;
	for (const auto& target : m_effectiveReferencedBy)
	{
		const auto part = NLS::Editor::BuildAssetBrowserReferencingSources(
			*m_projectAssetDatabaseSnapshot, target);
		result.insert(part.begin(), part.end());
	}
	return result;
}

void AssetBrowser::RestoreBrowseLocationAfterSearchClear()
{
    if (m_selectedDuringSearch && m_selectedProjectItem.has_value() && !m_selectedProjectItem->canonicalSourcePath.empty())
    {
        const auto saved = m_selectedProjectItem;
        auto folder = NormalizeProjectBrowserPath(
            std::filesystem::path(m_selectedProjectItem->canonicalSourcePath).parent_path());
        if (folder.empty())
            folder = "Assets";
        SelectProjectFolder(folder);
        m_selectedProjectItem = saved;
        m_selectionAnchor = saved;
        m_revealSelectedItem = true;
        if (!saved->subAssetKey.empty())
            m_expandedProjectAssetItems.insert(saved->canonicalSourcePath);
    }
    else if (!m_lastBrowseFolder.empty())
    {
        SelectProjectFolder(m_lastBrowseFolder);
    }
    m_selectedDuringSearch = false;
}

void AssetBrowser::SelectProjectFolderForValidation(const std::string& projectRelativePath)
{
	SelectProjectFolder(projectRelativePath);
}

void AssetBrowser::RequestAssetPing(std::string projectRelativePath)
{
    auto target = ResolveAssetBrowserRevealTarget(projectRelativePath);
    if (!target)
        return;
    m_pendingReveal = std::move(target);
    m_sidebarFocused = false;
    m_revealSidebarRow = false;
    PrioritizeAssetBrowserUiFeedback();
    MarkContentDirty();
}

void AssetBrowser::HandleEditorSelectionChanged(
	const NLS::Editor::InspectorTargetSet& targets)
{
	if (m_internalSelectionChange || m_browserLocked)
		return;
	const auto* primary = targets.Primary();
	if (primary == nullptr || primary->resourcePath.empty())
		return;

	// Only asset targets are revealable here. Scene objects belong to the
	// Hierarchy, which owns its own selection handling.
	if (primary->kind != NLS::Editor::InspectorTargetKind::AssetImporter &&
		primary->kind != NLS::Editor::InspectorTargetKind::Material)
	{
		return;
	}

	RequestAssetPing(primary->resourcePath);
}

void AssetBrowser::ProcessPendingAssetPing()
{
    if (!m_pendingReveal)
        return;
    LoadBrowserPreferences();

    const auto& requested = *m_pendingReveal;
    const auto folder = NormalizeProjectBrowserPath(std::filesystem::path(requested.sourcePath).parent_path());
    const bool filtered = HasActiveSearch() || !m_projectSearchQuery.empty() || m_searchApplyDeadline > 0.0;
    if (filtered)
    {
        ClearBrowserFilters();
        m_selectedDuringSearch = false;
    }
    bool expanded = !requested.subAssetKey.empty() && m_expandedProjectAssetItems.insert(requested.sourcePath).second;
    if (!m_twoColumnLayout)
    {
        const auto count = m_expandedProjectFolders.size();
        AddProjectBrowserAncestorFolders(m_expandedProjectFolders, requested.sourcePath);
        expanded |= count != m_expandedProjectFolders.size();
    }
    if (m_selectedProjectFolder != folder)
    {
        SelectProjectFolder(folder);
        if (m_selectedProjectFolder != folder)
            m_pendingReveal.reset();
        return;
    }
    if (filtered || expanded)
        MarkProjectAssetDisplayItemsDirty();
    RebuildProjectAssetDisplayItemsIfNeeded();

    // The provisional folder list can omit all children, and its indices can change on publication.
    if (m_currentFolderItemsRefresh || m_pendingCurrentFolderItemsRefresh || m_projectAssetDatabaseRefresh)
        return;
    const auto found = std::find_if(m_projectDisplayItems.begin(), m_projectDisplayItems.end(), [&](const auto& display)
                                    { return requested.Matches(display.item); });
    m_pendingReveal.reset();
    if (found == m_projectDisplayItems.end())
        return;
    m_selectedDuringSearch = false;
    m_selectedProjectItem = BuildAssetBrowserActionIdentity(found->item);
    m_selectionAnchor = m_selectedProjectItem;
    m_revealSelectedItem = true;
    m_pingedProjectPath = ProjectBrowserSelectionPathForItem(found->item);
    m_pingHighlightExpiresAt = BrowserSeconds() + 1.0;
    MarkContentDirty();
}

bool AssetBrowser::IsAssetBrowserInteractive() const
{
	return IsAssetBrowserUiFeedbackPriorityActive() ||
		BrowserSeconds() < m_assetBrowserInteractiveUntil;
}

void AssetBrowser::PrioritizeAssetBrowserUiFeedback()
{
	const int priorityThroughFrame = static_cast<int>(m_thumbnailTextureFrameSerial) + 1;
	if (!m_assetBrowserUiFeedbackPriorityThroughFrame.has_value() ||
		*m_assetBrowserUiFeedbackPriorityThroughFrame < priorityThroughFrame)
	{
		m_assetBrowserUiFeedbackPriorityThroughFrame = priorityThroughFrame;
	}
}

bool AssetBrowser::IsAssetBrowserUiFeedbackPriorityActive() const
{
	return m_assetBrowserUiFeedbackPriorityThroughFrame.has_value() &&
		static_cast<int>(m_thumbnailTextureFrameSerial) <= *m_assetBrowserUiFeedbackPriorityThroughFrame;
}

void AssetBrowser::MarkProjectAssetDisplayItemsDirty()
{
    MarkContentDirty();
	m_projectDisplayItemsDirty = true;
	m_thumbnailGenerationScopeDirty = true;
	m_pendingThumbnailScopeItems.clear();
	m_pendingThumbnailScopeOffset = 0u;
	m_pendingThumbnailRequestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
	m_pendingThumbnailRequestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
	m_thumbnailScopeBuildInProgress = false;
	m_heavyGpuThumbnailGenerationDeferredUntil = (std::max)(
		m_heavyGpuThumbnailGenerationDeferredUntil,
		BrowserSeconds() + kAssetBrowserHeavyGpuThumbnailIdleDelaySeconds);
}

std::vector<AssetBrowser::SidebarRow> AssetBrowser::BuildSidebarVisibleRows() const
{
	std::vector<SidebarRow> rows;
	for (const auto& favorite : m_favoriteFolders)
		rows.push_back(SidebarRow{SidebarRow::Kind::FavoriteFolder, favorite, -1});
	for (int i = 0; i < static_cast<int>(m_savedSearches.size()); ++i)
		rows.push_back(SidebarRow{SidebarRow::Kind::SavedSearch, {}, i});
	const auto visit = [&rows, this](auto&& self, const AssetBrowserFolderNode& node, const bool depthZero) -> void {
		rows.push_back(SidebarRow{SidebarRow::Kind::TreeFolder, node.projectRelativePath, -1});
		const bool expanded = depthZero || m_expandedProjectFolders.contains(node.projectRelativePath);
		if (expanded)
			for (const auto& child : node.children)
				self(self, child, false);
	};
	if (!m_projectFolderTree.projectRelativePath.empty())
		visit(visit, m_projectFolderTree, true);
	return rows;
}

bool AssetBrowser::HandleSidebarKey(UI::UIEvent& event)
{
    const auto rows = BuildSidebarVisibleRows();
    if (rows.empty())
        return false;
    if (m_sidebarFocusIndex < 0)
        m_sidebarFocusIndex = 0;
    if (m_sidebarFocusIndex >= static_cast<int>(rows.size()))
        m_sidebarFocusIndex = static_cast<int>(rows.size()) - 1;

    const auto applyRow = [this, &rows](const size_t index)
    {
        const auto& row = rows[index];
        m_sidebarFocusIndex = static_cast<int>(index);
        if (row.kind == SidebarRow::Kind::SavedSearch)
        {
            if (row.savedIndex >= 0)
                ApplySavedSearch(static_cast<size_t>(row.savedIndex));
            return;
        }
        SelectProjectFolder(row.path);
    };
    const auto parentPathOf = [](const std::string& path)
    {
        return std::filesystem::path(path).parent_path().generic_string();
    };

    bool handled = true;
    switch (event.keyCode)
    {
        case 38u:
            if (m_sidebarFocusIndex > 0)
                applyRow(static_cast<size_t>(m_sidebarFocusIndex - 1));
            break;
        case 40u:
            if (m_sidebarFocusIndex + 1 < static_cast<int>(rows.size()))
                applyRow(static_cast<size_t>(m_sidebarFocusIndex + 1));
            break;
        case 36u:
            applyRow(0);
            break;
        case 35u:
            applyRow(rows.size() - 1u);
            break;
        case 33u:
            applyRow(static_cast<size_t>((std::max)(0, m_sidebarFocusIndex - m_sidebarPageRows)));
            break;
        case 34u:
            applyRow(static_cast<size_t>((std::min)(
                static_cast<int>(rows.size()) - 1, m_sidebarFocusIndex + m_sidebarPageRows)));
            break;
        case 37u:
        {
            const auto& row = rows[static_cast<size_t>(m_sidebarFocusIndex)];
            if (row.kind == SidebarRow::Kind::TreeFolder && m_expandedProjectFolders.contains(row.path) && row.path != m_projectFolderTree.projectRelativePath)
            {
                SetProjectFolderExpanded(row.path, false);
            }
            else if (row.kind != SidebarRow::Kind::SavedSearch)
            {
                const auto parent = parentPathOf(row.path);
                for (size_t i = 0; i < rows.size(); ++i)
                {
                    if (rows[i].path == parent)
                    {
                        applyRow(i);
                        break;
                    }
                }
            }
            break;
        }
        case 39u:
        {
            const auto& row = rows[static_cast<size_t>(m_sidebarFocusIndex)];
            if (row.kind == SidebarRow::Kind::TreeFolder && !m_expandedProjectFolders.contains(row.path) && row.path != m_projectFolderTree.projectRelativePath)
            {
                SetProjectFolderExpanded(row.path, true);
            }
            else if (row.kind == SidebarRow::Kind::TreeFolder && m_sidebarFocusIndex + 1 < static_cast<int>(rows.size()) && parentPathOf(rows[static_cast<size_t>(m_sidebarFocusIndex + 1)].path) == row.path)
            {
                applyRow(static_cast<size_t>(m_sidebarFocusIndex + 1));
            }
            break;
        }
        case 13u:
            applyRow(static_cast<size_t>(m_sidebarFocusIndex));
            break;
        default:
            handled = false;
            break;
    }
    if (handled)
    {
        m_revealSidebarRow = true;
        MarkContentDirty();
        event.PreventDefault();
        event.StopPropagation();
    }
    return handled;
}

void AssetBrowser::SetProjectFolderExpanded(const std::string& path, const bool expanded)
{
	const bool wasExpanded = m_expandedProjectFolders.contains(path);
	if (expanded == wasExpanded)
		return;
	if (expanded)
	{
		m_expandedProjectFolders.insert(path);
		m_groupFadeStart[path] = BrowserSeconds();
	}
	else
	{
		m_expandedProjectFolders.erase(path);
		m_groupFadeStart.erase(path);
	}
	std::string joined;
	for (const auto& expandedPath : m_expandedProjectFolders)
	{
		if (!joined.empty())
			joined += ";";
		joined += expandedPath;
	}
	EDITOR_CONTEXT(projectSettings).Set("asset_browser_expanded_folders", joined);
	EDITOR_CONTEXT(projectSettings).Rewrite();
	MarkProjectAssetDisplayItemsDirty();
}

void AssetBrowser::SetSubAssetParentExpanded(const NLS::Editor::AssetBrowserItem& item, const bool expanded)
{
	const auto key = item.sourceAssetPath.empty() ? item.projectRelativePath : item.sourceAssetPath;
	const bool wasExpanded = m_expandedProjectAssetItems.contains(key);
	if (expanded == wasExpanded)
		return;
	if (expanded)
	{
		m_expandedProjectAssetItems.insert(key);
		m_groupFadeStart[key] = BrowserSeconds();
	}
	else
	{
		m_expandedProjectAssetItems.erase(key);
		m_groupFadeStart.erase(key);
	}
	std::string joined;
	for (const auto& expandedPath : m_expandedProjectAssetItems)
	{
		if (!joined.empty())
			joined += ";";
		joined += expandedPath;
	}
	EDITOR_CONTEXT(projectSettings).Set("asset_browser_expanded_subassets", joined);
	EDITOR_CONTEXT(projectSettings).Rewrite();
	MarkProjectAssetDisplayItemsDirty();
	(void)ApplyProjectAssetDisclosureImmediately(item);
}

bool AssetBrowser::ApplyProjectAssetDisclosureImmediately(
	const NLS::Editor::AssetBrowserItem& sourceItem)
{
	const auto sourcePath = sourceItem.sourceAssetPath.empty()
		? sourceItem.projectRelativePath
		: sourceItem.sourceAssetPath;
	if (sourcePath.empty())
		return false;
	PrioritizeAssetBrowserUiFeedback();

	const auto sourceIdentity = NLS::Editor::BuildAssetBrowserActionIdentity(sourceItem);
	const auto source = std::find_if(
		m_projectDisplayItems.begin(),
		m_projectDisplayItems.end(),
		[&](const NLS::Editor::AssetBrowserDisplayItem& candidate)
		{
			if (candidate.subAsset)
				return false;
			if (sourceIdentity.has_value())
				return NLS::Editor::AssetBrowserItemMatchesActionIdentity(candidate.item, *sourceIdentity);
			const auto candidatePath = candidate.item.sourceAssetPath.empty()
				? candidate.item.projectRelativePath
				: candidate.item.sourceAssetPath;
			return candidatePath == sourcePath;
		});
	if (source == m_projectDisplayItems.end())
		return false;

    auto options = CurrentFolderBuildOptions();
    const bool expanded = m_expandedProjectAssetItems.contains(sourcePath);
    auto group = NLS::Editor::BuildAssetBrowserImmediateDisclosureFeedback(
        *source,
        expanded);

    const auto sourceIndex = static_cast<size_t>(std::distance(m_projectDisplayItems.begin(), source));
    size_t groupEnd = sourceIndex + 1u;
    while (groupEnd < m_projectDisplayItems.size() && m_projectDisplayItems[groupEnd].subAsset)
        ++groupEnd;
    auto insertion = m_projectDisplayItems.erase(
        m_projectDisplayItems.begin() + static_cast<std::ptrdiff_t>(sourceIndex),
        m_projectDisplayItems.begin() + static_cast<std::ptrdiff_t>(groupEnd));
    m_projectDisplayItems.insert(
        insertion,
        std::make_move_iterator(group.begin()),
        std::make_move_iterator(group.end()));

    m_currentFolderItems.clear();
    m_currentFolderItems.reserve(m_projectDisplayItems.size());
    for (const auto& displayItem : m_projectDisplayItems)
    {
        m_currentFolderItems.push_back(displayItem.item);
    }
    ++m_projectAssetPresentationGeneration;
    StartCurrentFolderItemsRefresh(
        ProjectRootFromAssetsFolder(m_projectAssetFolder),
        m_selectedProjectFolder,
        std::move(options));
    return true;
}

AssetBrowserBuildOptions AssetBrowser::CurrentFolderBuildOptions()
{
    NLS::Editor::AssetBrowserBuildOptions options;
    options.includeGeneratedSubAssets = true;
    options.verifyGeneratedSubAssetManifests = false;
    options.expandedSourceAssets = m_expandedProjectAssetItems;
    RefreshParsedSearch();
    options.searchQuery = m_effectiveNameQuery;
    options.typeFilter = m_effectiveTypeFilter;
    options.searchScope = m_effectiveSearchScope;
    options.twoColumnLayout = m_twoColumnLayout;
    options.selectedFolder = m_twoColumnLayout ? m_selectedProjectFolder : std::string("Assets");
    options.expandedFolders = m_expandedProjectFolders;
    options.labels = m_effectiveLabels;
    options.packNames = m_effectivePackNames;
    options.hiddenPackages = m_showHiddenPackages ? std::unordered_set<std::string>{} : m_hiddenPackages;
    options.foldersFirst = m_foldersFirst;
    options.searchResultCap = 3000u;
    options.pathGlob = m_effectivePathGlob;
    options.hasReferenceFilter = !m_effectiveReferencedBy.empty();
    options.referencingSources = ComputeReferencingSources();
    options.importLogFilter = m_effectiveImportLogFilter;
    return options;
}

void AssetBrowser::ApplyCommittedPrefabChanges(const std::unordered_set<std::string>& changedPaths)
{
    auto options = CurrentFolderBuildOptions();
    if (!ApplyAssetBrowserPrefabChanges(m_unfilteredCurrentFolderItems, m_projectAssetFolder, changedPaths, options))
        return;

    auto bundle = BuildAssetBrowserPresentationBundle(std::move(m_unfilteredCurrentFolderItems), m_projectAssetSubAssetSnapshotIndex.get(), options);
    m_unfilteredCurrentFolderItems = std::move(bundle.rootItems);
    m_currentFolderItems = std::move(bundle.visibleItems);
    m_projectDisplayItems = std::move(bundle.displayItems);
    ++m_projectAssetPresentationGeneration;
    m_thumbnailGenerationScopeDirty = true;
    MarkContentDirty();

    // Supersede any folder read that could still publish the pre-command file list.
    if (m_currentFolderItemsRefresh || m_pendingCurrentFolderItemsRefresh)
        StartCurrentFolderItemsRefresh(ProjectRootFromAssetsFolder(m_projectAssetFolder), m_selectedProjectFolder, std::move(options));
}

void AssetBrowser::RebuildProjectAssetDisplayItemsIfNeeded()
{
    if (!m_projectDisplayItemsDirty || m_projectAssetFolder.empty())
        return;
    NLS_PROFILE_NAMED_SCOPE("AssetBrowser::RebuildProjectAssetDisplayItemsIfNeeded");
    StartCurrentFolderItemsRefresh(ProjectRootFromAssetsFolder(m_projectAssetFolder), m_selectedProjectFolder, CurrentFolderBuildOptions());
}

void AssetBrowser::SetVisibleThumbnailItems(
    std::vector<AssetBrowserItem> visibleItems,
    std::vector<AssetBrowserItem> prefetchItems)
{
	const size_t visibleThumbnailCount = static_cast<size_t>(std::count_if(
		visibleItems.begin(),
		visibleItems.end(),
		[](const NLS::Editor::AssetBrowserItem& item)
		{
			return NLS::Editor::CanGenerateAssetBrowserThumbnail(item);
		}));
	if (m_assetThumbnailPool != nullptr)
	{
		const size_t desiredCapacity = (std::clamp)(
			visibleThumbnailCount * 2u + 30u, size_t {128u}, size_t {1024u});
		if (m_assetThumbnailPool->GetMaxResidentTextures() != desiredCapacity)
			m_assetThumbnailPool->SetMaxResidentTextures(desiredCapacity);
	}
	const std::string visibleSetTelemetryPath = m_selectedProjectFolder + "|visible-set";
	const size_t visibleSetTelemetryItemCount = visibleItems.size();
	std::chrono::microseconds hashElapsed {};
	std::chrono::microseconds applyElapsed {};
	const auto nextRequestSize = AssetBrowserThumbnailRequestSize(m_thumbnailSize);
	uint64_t nextFingerprint = 0u;
	{
		AssetBrowserArtifactTelemetryAccumulatorScope hashTelemetry {
			hashElapsed
		};
		nextFingerprint = HashVisibleThumbnailItems(
			visibleItems,
			nextRequestSize,
			m_selectedProjectFolder);
	}
	bool materialEditChanged = false;
	{
		const double pollNow = static_cast<double>(
			std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now().time_since_epoch()).count()) / 1000000.0;
		if (pollNow - m_lastMaterialThumbnailDirtyPollAt >= 0.77)
		{
			m_lastMaterialThumbnailDirtyPollAt = pollNow;
			if (NLS::Core::ServiceLocator::Contains<NLS::Editor::MaterialEditingService>())
			{
				auto& materialService = NLS::Core::ServiceLocator::Get<NLS::Editor::MaterialEditingService>();
				for (const auto& visibleItem : m_visibleThumbnailItems)
				{
					if (visibleItem.type != NLS::Editor::AssetBrowserItemType::Material)
						continue;
					const auto materialSession = materialService.Find(visibleItem.absolutePath);
					const uint64_t editToken = materialSession != nullptr && materialSession->document.IsDirty()
						? materialSession->document.Revision()
						: 0u;
					const auto foundEdit = m_materialThumbnailEditRevisions.find(visibleItem.sourceAssetPath);
					if (foundEdit == m_materialThumbnailEditRevisions.end())
						m_materialThumbnailEditRevisions.emplace(visibleItem.sourceAssetPath, editToken);
					else if (foundEdit->second != editToken)
					{
						foundEdit->second = editToken;
						materialEditChanged = true;
					}
				}
			}
		}
	}
    const bool sameViewport = m_visibleThumbnailItemsKnown && nextFingerprint == m_visibleThumbnailFingerprint && visibleItems.size() == m_visibleThumbnailCount;
    if (!materialEditChanged && sameViewport && nextRequestSize == m_visibleThumbnailRequestSize && m_prefetchThumbnailItems == prefetchItems)
    {
		RefreshVisibleThumbnailImagePaths();
		RecordAssetBrowserArtifactTelemetryStage(
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawVisibleSetHash,
			hashElapsed,
			visibleSetTelemetryPath,
			visibleSetTelemetryItemCount,
			kAssetBrowserThumbnailUiDrawTelemetryMinimum);
		return;
	}

	{
		AssetBrowserArtifactTelemetryAccumulatorScope applyTelemetry {
			applyElapsed
		};
        m_visibleThumbnailItems = std::move(visibleItems);
        m_prefetchThumbnailItems = std::move(prefetchItems);
        m_visibleThumbnailItemsKnown = true;
		m_visibleThumbnailFingerprint = nextFingerprint;
		m_visibleThumbnailCount = m_visibleThumbnailItems.size();
		m_visibleThumbnailRequestSize = nextRequestSize;
		m_visiblePendingPresentationRecoveryAfter = 0.0;
		m_visiblePendingPresentationRecoveryOffset = 0u;
		m_thumbnailGenerationScopeDirty = true;
		m_visibleThumbnailItemKeys.clear();
		m_visibleThumbnailItemKeys.reserve(m_visibleThumbnailItems.size());
		for (const auto& item : m_visibleThumbnailItems)
		{
			m_visibleThumbnailItemKeys.insert(
				NLS::Editor::BuildAssetBrowserThumbnailItemKey(item, nextRequestSize));
		}
		RefreshVisibleThumbnailImagePaths();
	}
	RecordAssetBrowserArtifactTelemetryStage(
		NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawVisibleSetHash,
		hashElapsed,
		visibleSetTelemetryPath,
		visibleSetTelemetryItemCount,
		kAssetBrowserThumbnailUiDrawTelemetryMinimum);
	RecordAssetBrowserArtifactTelemetryStage(
		NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawVisibleSetApply,
		applyElapsed,
		visibleSetTelemetryPath,
		visibleSetTelemetryItemCount,
		kAssetBrowserThumbnailUiDrawTelemetryMinimum);
}

void AssetBrowser::RefreshVisibleThumbnailImagePaths()
{
    m_visibleThumbnailImagePaths.clear();
    m_visibleThumbnailImagePaths.reserve(m_visibleThumbnailItemKeys.size() + m_visibleFileIcons.size());
    for (const auto& [path, _] : m_visibleFileIcons)
        m_visibleThumbnailImagePaths.insert(path);
    for (const auto& itemKey : m_visibleThumbnailItemKeys)
    {
        const auto found = m_thumbnailResultsByItemKey.find(itemKey);
        if (found == m_thumbnailResultsByItemKey.end() || found->second.imagePath.empty())
            continue;
        m_visibleThumbnailImagePaths.insert(
            found->second.imagePath.lexically_normal().generic_string());
    }
    m_prefetchThumbnailImagePaths.clear();
    for (const auto& item : m_prefetchThumbnailItems)
    {
        const auto found = m_thumbnailResultsByItemKey.find(BuildAssetBrowserThumbnailItemKey(item, m_visibleThumbnailRequestSize));
        if (found != m_thumbnailResultsByItemKey.end() && !found->second.imagePath.empty())
            m_prefetchThumbnailImagePaths.insert(found->second.imagePath.lexically_normal().generic_string());
    }
    PruneAssetBrowserThumbnailTextureQueue(
        m_thumbnailTextureLoadQueue, m_thumbnailTexturesQueuedForLoad, m_thumbnailTexturesDecoding, [this](const auto& path)
        { return IsThumbnailImageRequested(path); });
    if (!m_prefetchThumbnailImagePaths.empty() && (m_thumbnailTextureLoadQueue.size() > 1u || m_thumbnailTextureDecodes.size() > 1u))
    {
        const auto foreground = [this](const std::string& path)
        {
            return m_visibleThumbnailImagePaths.contains(path) || m_pickerIcons.IsWatched(path);
        };
        std::stable_partition(m_thumbnailTextureLoadQueue.begin(), m_thumbnailTextureLoadQueue.end(), foreground);
        std::stable_partition(m_thumbnailTextureDecodes.begin(), m_thumbnailTextureDecodes.end(), [&](const auto& decode)
                              { return foreground(decode.normalizedPath); });
    }
}

bool AssetBrowser::IsThumbnailImageRequested(const std::string& path) const
{
    return m_visibleThumbnailImagePaths.contains(path) || m_prefetchThumbnailImagePaths.contains(path) || m_pickerIcons.IsWatched(path);
}

std::string AssetBrowser::ResolveAssetBrowserDropFolderPath(const float x, const float y)
{
    auto* panel = GetVisualPanel();
    auto* root = panel ? panel->GetRoot() : nullptr;
    auto* target = root ? root->HitTest({x, y}) : nullptr;
    for (auto* element = target; element != nullptr; element = element->GetParent())
    {
        const uint64_t identity = element->GetIdentity();
        if (identity == 0u)
            continue;
        if (const auto found = m_folderDropTargets.find(identity); found != m_folderDropTargets.end())
            return found->second;
    }
    return {};
}

bool AssetBrowser::HasActiveSearch() const
{
    return !m_effectiveNameQuery.empty() || m_effectiveTypeFilter != AssetBrowserItemType::All || !m_effectiveLabels.empty() || m_effectiveImportLogFilter > 0 || !m_effectivePathGlob.empty() || !m_effectivePackNames.empty() || !m_effectiveReferencedBy.empty();
}

void AssetBrowser::UpdateFolderDragTarget(const UI::UIEvent& event)
{
    m_dragPosition = {event.position.x, event.position.y};
    const bool copy = (event.modifiers & UI::UIInputModifierControl) != 0u;
    auto folder = ResolveAssetBrowserDropFolderPath(event.position.x, event.position.y);
    if (event.type == UI::UIEventType::PointerMove && copy == m_dragCopyMode && folder == m_dropTargetFolderPath)
        return;

    m_dragCopyMode = copy;
    m_dropTargetFolderPath.clear();
    if (folder.empty() || m_dragSourceItems.empty() || !m_folderMoves.empty())
        return;
    const auto target = ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, folder);
    for (const auto& item : m_dragSourceItems)
    {
        if (!CanDropProjectBrowserItemIntoFolder(m_projectAssetFolder, item, target, copy))
            return;
    }
    m_dropTargetFolderPath = std::move(folder);
}

DragVisualMode AssetBrowser::GetFolderDragMode() const
{
    if (!m_assetBrowserDragging || m_dragSourceItems.empty())
        return DragVisualMode::None;
    if (m_dropTargetFolderPath.empty())
        return DragVisualMode::Rejected;
    return m_dragCopyMode ? DragVisualMode::Copy : DragVisualMode::Move;
}

DragVisualMode AssetBrowser::HandleExternalSceneObjectDrag(const std::vector<InspectorTargetHandle>* targets,
    const Maths::Vector2 localPosition, const bool delivered)
{
    if (targets == nullptr || targets->empty())
    {
        if (!m_externalSceneObjectDropFolder.empty())
        {
            m_externalSceneObjectDropFolder.clear();
            MarkContentDirty();
        }
        return DragVisualMode::None;
    }

    const auto* gameObject = dynamic_cast<const Engine::GameObject*>(NativeReflectionAdapter::ResolveObject(targets->front()));
    const bool hasUndoContext = Core::ServiceLocator::Contains<EditorUndoService>() && Core::ServiceLocator::Contains<Context>();
    const auto* instance = gameObject && hasUndoContext ? Core::ServiceLocator::Get<Context>().prefabInstanceRegistry.FindRootInstance(*gameObject) : nullptr;
    const bool canSave = gameObject && CanSaveHierarchyObjectAsNewPrefab(hasUndoContext, instance, MakeInspectorUndoScope(targets->front()).IsValid());
    const auto folder = canSave ? ResolveAssetBrowserDropFolderPath(localPosition.x, localPosition.y) : std::string{};
    const auto hoverFolder = delivered ? std::string{} : folder;
    if (m_externalSceneObjectDropFolder != hoverFolder)
    {
        m_externalSceneObjectDropFolder = hoverFolder;
        MarkContentDirty();
    }
    if (folder.empty())
        return DragVisualMode::Rejected;

    const auto targetFolder = ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, folder);
    const auto targetResourcePath = NormalizeProjectBrowserPath(folder);
    if (targetResourcePath.empty() || targetFolder.empty())
        return DragVisualMode::Rejected;
    if (!delivered)
        return DragVisualMode::Link;
    return SaveHierarchyObjectAsPrefabIntoFolder(
               const_cast<Engine::GameObject*>(gameObject),
               targetResourcePath,
               targetFolder) ?
               DragVisualMode::Link :
               DragVisualMode::Rejected;
}

void AssetBrowser::ClearBrowserFilters()
{
    m_projectSearchQuery.clear();
    m_projectTypeFilter = AssetBrowserItemType::All;
    m_searchApplyDeadline = 0.0;
    m_searchWasSearching = false;
    if (!m_labelFilter.empty() || m_importLogFilter != 0)
    {
        m_labelFilter.clear();
        m_importLogFilter = 0;
        auto& settings = EDITOR_CONTEXT(projectSettings);
        settings.Set("asset_browser_label_filter", m_labelFilter);
        settings.Set("asset_browser_import_log", 0);
        settings.Rewrite();
    }
    RefreshParsedSearch();
}

void AssetBrowser::ApplySavedSearch(size_t index)
{
    if (index >= m_savedSearches.size())
        return;
    const auto entry = m_savedSearches[index];
    m_contextSavedSearchIndex = -1;
    m_contextItem.reset();
    m_pendingReveal.reset();
    ClearBrowserFilters();
    m_projectSearchQuery = entry.query;
    m_projectTypeFilter = entry.type;
    m_searchScope = entry.searchScope;
    if (entry.thumbnailSize > 0.0f)
        m_thumbnailSize = (std::clamp)(entry.thumbnailSize, 16.0f, 96.0f);
    RefreshParsedSearch();
    m_gridOffset = 0.0f;
    if (entry.folder != m_selectedProjectFolder)
        SelectProjectFolder(entry.folder, true);
    else
        RebuildProjectAssetPresentation(BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::FilterChange));
}

void AssetBrowser::RefreshParsedSearch()
{
    const auto parsed = NLS::Editor::ParseAssetSearchQuery(m_projectSearchQuery);
    m_effectiveNameQuery = parsed.name;
    m_effectiveTypeFilter = parsed.types.empty() ? m_projectTypeFilter : parsed.types.front();
    m_effectiveSearchScope = parsed.scope.has_value() ? *parsed.scope : m_searchScope;
    m_effectiveImportLogFilter = parsed.hasImportLogFilter ? parsed.importLogFilter : m_importLogFilter;
    m_effectivePackNames = parsed.packNames;
    m_effectiveReferencedBy = parsed.referencedBy;
    m_effectivePathGlob = parsed.pathGlob;

    m_effectiveLabels.clear();
    if (!m_labelFilter.empty())
        m_effectiveLabels.push_back(m_labelFilter);
    const auto lower = [](std::string value) {
        for (char& c : value)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return value;
    };
    for (const auto& label : parsed.labels)
    {
        const auto lowered = lower(label);
        bool duplicate = false;
        for (const auto& existing : m_effectiveLabels)
            if (lower(existing) == lowered)
            {
                duplicate = true;
                break;
            }
        if (!duplicate)
            m_effectiveLabels.push_back(label);
    }
}

void AssetBrowser::HandleAssetBrowserKey(UI::UIEvent& event)
{
    using namespace NLS::Editor;
    // Virtual-key codes, matching Hierarchy::HandleKey: 13 Enter, 27 Escape,
    // 33 PageUp, 34 PageDown, 35 End, 36 Home, 37 Left, 38 Up, 39 Right,
    // 40 Down, 65 'A', 113 F2.
    const bool editingName = m_projectBrowserInlineRename.active || m_projectBrowserTextDialog.kind != ProjectBrowserTextDialogKind::None;
    if (editingName)
    {
        if (event.keyCode == 13u)
        {
            if (m_projectBrowserInlineRename.active)
                (void)CommitInlineRenameProjectItem();
            else if (CommitProjectBrowserTextDialog())
                m_projectBrowserTextDialog = {};
            event.PreventDefault();
            event.StopPropagation();
        }
        else if (event.keyCode == 27u)
        {
            CancelInlineRenameProjectItem();
            m_projectBrowserTextDialog = {};
            event.PreventDefault();
            event.StopPropagation();
        }
        return;
    }
    if (event.keyCode == 70u && (event.modifiers & UI::UIInputModifierControl) != 0u)
    {
        m_focusSearchRequested = true;
        event.PreventDefault();
        event.StopPropagation();
        return;
    }
    if (event.target && event.target->AcceptsTextInput())
        return;
    if (m_twoColumnLayout && m_sidebarFocused && HandleSidebarKey(event))
        return;
    if (event.keyCode == 27u)
    {
        if (m_contextMenuKind != ContextMenuKind::None)
        {
            CloseContextMenu();
            event.StopPropagation();
        }
        return;
    }
    constexpr auto selectAllAction = UI::UIInputModifierControl | UI::UIInputModifierSuper;
    if (event.keyCode == 65u && (event.modifiers & selectAllAction) != 0u)
    {
        InspectorTargetSet selection;
        for (const auto& display : m_projectDisplayItems)
            if (display.item.kind != AssetBrowserItemKind::Folder && !ProjectBrowserSelectionPathForItem(display.item).empty())
                selection.targets.push_back(ProjectBrowserSelectionTarget(display.item));
        if (!selection.targets.empty())
            PublishBrowserSelection(std::move(selection));
        event.StopPropagation();
        return;
    }
    int currentIndex = -1;
    if (m_selectedProjectItem)
    {
        for (size_t i = 0; i < m_projectDisplayItems.size(); ++i)
            if (AssetBrowserItemMatchesActionIdentity(m_projectDisplayItems[i].item, *m_selectedProjectItem))
            {
                currentIndex = static_cast<int>(i);
                break;
            }
    }
    const auto moveTo = [this](int index, bool extend)
    {
        const int count = static_cast<int>(m_projectDisplayItems.size());
        if (count == 0)
            return false;
        index = (std::clamp)(index, 0, count - 1);
        SelectProjectGridItem(m_projectDisplayItems[static_cast<size_t>(index)].item, extend ? UI::UIInputModifierShift : 0u);
        m_gridOffset = m_gridLayout.Reveal(static_cast<size_t>(index), m_gridOffset, m_gridViewportHeight);
        return true;
    };
    const int columns = static_cast<int>(m_gridLayout.columns);
    const bool searching = HasActiveSearch();
    const bool listRows = ResolveAssetBrowserContentViewMode(m_thumbnailSize, m_twoColumnLayout, searching) == AssetBrowserContentViewMode::List;
    const int lastIndex = static_cast<int>(m_projectDisplayItems.size()) - 1;
    bool handled = false;
    // With nothing selected, any navigation key selects the first item.
    if (currentIndex < 0 && event.keyCode >= 33u && event.keyCode <= 40u)
    {
        handled = moveTo(event.keyCode == 35u ? lastIndex : 0, false);
        if (handled)
        {
            event.PreventDefault();
            event.StopPropagation();
        }
        return;
    }
    const bool extendSelection = (event.modifiers & UI::UIInputModifierShift) != 0u;
    if (extendSelection && event.keyCode >= 65u && event.keyCode <= 90u && currentIndex >= 0)
    {
        const char wanted = static_cast<char>(event.keyCode + 32u);
        const auto count = static_cast<int>(m_projectDisplayItems.size());
        for (int offset = 1; offset <= count; ++offset)
        {
            const int candidate = (currentIndex + offset) % count;
            const auto& candidateName = m_projectDisplayItems[static_cast<size_t>(candidate)].item.displayName;
            if (!candidateName.empty() && static_cast<char>(std::tolower(static_cast<unsigned char>(candidateName.front()))) == wanted)
            {
                if (moveTo(candidate, false))
                {
                    event.StopPropagation();
                    return;
                }
                break;
            }
        }
    }
    switch (event.keyCode)
    {
        case 33u:
        case 34u:
            if (currentIndex >= 0)
                handled = moveTo(static_cast<int>(m_gridLayout.PageTarget(static_cast<size_t>(currentIndex), m_projectDisplayItems.size(), m_gridViewportHeight, event.keyCode == 34u)), extendSelection);
            break;
        case 35u:
            handled = moveTo(lastIndex, extendSelection);
            break;
        case 36u:
            handled = moveTo(0, extendSelection);
            break;
        case 37u:
        {
            bool collapseHandled = false;
            if (listRows && !searching && !extendSelection && currentIndex >= 0)
            {
                const auto& current = m_projectDisplayItems[static_cast<size_t>(currentIndex)];
                if (!m_twoColumnLayout && current.item.kind == AssetBrowserItemKind::Folder && m_expandedProjectFolders.contains(current.item.projectRelativePath))
                {
                    SetProjectFolderExpanded(current.item.projectRelativePath, false);
                    collapseHandled = true;
                }
                else if (ShouldShowAssetBrowserSubAssetDisclosure(current))
                {
                    const auto key = current.item.sourceAssetPath.empty() ? current.item.projectRelativePath : current.item.sourceAssetPath;
                    if (m_expandedProjectAssetItems.contains(key))
                    {
                        SetSubAssetParentExpanded(current.item, false);
                        collapseHandled = true;
                    }
                }
            }
            handled = collapseHandled || moveTo(currentIndex - 1, extendSelection);
            break;
        }
        case 38u:
            handled = moveTo(currentIndex - columns, extendSelection);
            break;
        case 39u:
        {
            bool expandHandled = false;
            if (listRows && !searching && !extendSelection && currentIndex >= 0)
            {
                const auto& current = m_projectDisplayItems[static_cast<size_t>(currentIndex)];
                if (!m_twoColumnLayout && current.item.kind == AssetBrowserItemKind::Folder && !m_expandedProjectFolders.contains(current.item.projectRelativePath))
                {
                    SetProjectFolderExpanded(current.item.projectRelativePath, true);
                    expandHandled = true;
                }
                else if (ShouldShowAssetBrowserSubAssetDisclosure(current))
                {
                    const auto key = current.item.sourceAssetPath.empty() ? current.item.projectRelativePath : current.item.sourceAssetPath;
                    if (!m_expandedProjectAssetItems.contains(key))
                    {
                        SetSubAssetParentExpanded(current.item, true);
                        expandHandled = true;
                    }
                }
            }
            handled = expandHandled || moveTo(currentIndex + 1, extendSelection);
            break;
        }
        case 40u:
            handled = moveTo(currentIndex + columns, extendSelection);
            break;
        case 13u:
            if (currentIndex >= 0)
            {
                OpenProjectGridItem(m_projectDisplayItems[static_cast<size_t>(currentIndex)].item);
                handled = true;
            }
            break;
        case 113u:
            if (currentIndex >= 0)
            {
                BeginInlineRenameProjectItem(m_projectDisplayItems[static_cast<size_t>(currentIndex)].item);
                handled = true;
            }
            break;
        case 8u:
        {
            if (m_twoColumnLayout && !searching)
            {
                const auto parent = NormalizeProjectBrowserPath(
                    std::filesystem::path(m_selectedProjectFolder).parent_path().generic_string());
                if (!parent.empty() && parent != m_selectedProjectFolder)
                {
                    const auto childFolder = m_selectedProjectFolder;
                    SelectProjectFolder(parent);
                    AssetBrowserItem folderItem;
                    folderItem.kind = AssetBrowserItemKind::Folder;
                    folderItem.type = AssetBrowserItemType::Folder;
                    folderItem.displayName = std::filesystem::path(childFolder).filename().generic_string();
                    folderItem.projectRelativePath = childFolder;
                    folderItem.sourceAssetPath = childFolder;
                    folderItem.dragResourcePath = childFolder;
                    folderItem.selectionResourcePath = childFolder;
                    m_selectedProjectItem = BuildAssetBrowserActionIdentity(folderItem);
                    m_selectionAnchor = m_selectedProjectItem;
                    m_revealSelectedItem = true;
                    handled = true;
                }
            }
            break;
        }
        default:
            break;
    }
    if (handled)
    {
        event.PreventDefault();
        event.StopPropagation();
    }
}

void AssetBrowser::PrepareContent()
{
    LoadBrowserPreferences();
    const auto now = BrowserSeconds();
    m_previousFrameSeconds = m_previousFrameAt > 0 ? static_cast<float>(now - m_previousFrameAt) : 0.0f;
    m_previousFrameAt = now;
    ++m_thumbnailTextureFrameSerial;
    ReleasePickerIcons(m_pickerIcons.Prune());
    PumpSearchTextures(false);
    std::erase_if(m_searchDeliveries, [](const auto& pair)
                  { return pair.second.expired(); });
    PumpVcsStatusRefresh();
    if (m_searchApplyDeadline > 0.0 && now >= m_searchApplyDeadline)
    {
        m_searchApplyDeadline = 0.0;
        RefreshParsedSearch();
        if (m_searchWasSearching && !HasActiveSearch())
            RestoreBrowseLocationAfterSearchClear();
        RebuildProjectAssetPresentation(BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::FilterChange));
    }
    if (now - m_lastThumbnailPruneAt > 3600.0)
    {
        m_lastThumbnailPruneAt = now;
        (void)PruneAssetThumbnailDiskCache(
            ProjectRootFromAssetsFolder(m_projectAssetFolder), {});
    }
    std::erase_if(m_groupFadeStart, [](const auto& entry) {
        return BrowserSeconds() - entry.second > 1.0;
    });
    if (m_assetBrowserDragging && !m_dropTargetFolderPath.empty())
    {
        if (m_dropTargetHoverPath != m_dropTargetFolderPath)
        {
            m_dropTargetHoverPath = m_dropTargetFolderPath;
            m_dropTargetHoverSince = BrowserSeconds();
        }
        else if (BrowserSeconds() - m_dropTargetHoverSince > 0.7 &&
            !m_expandedProjectFolders.contains(m_dropTargetFolderPath))
        {
            SetProjectFolderExpanded(m_dropTargetFolderPath, true);
            m_dropTargetHoverSince = BrowserSeconds();
        }
    }
    else
    {
        m_dropTargetHoverPath.clear();
        m_dropTargetHoverSince = 0.0;
    }
    PumpPresentation();
    RebuildProjectAssetDisplayItemsIfNeeded();
    // Files dropped on the window are queued by the listener registered in the constructor; import them into the
    // current folder while the pointer is over this panel.
    if (auto dropped = ConsumeAssetBrowserExternalDroppedFiles(m_pendingExternalDroppedFiles, IsHovered()))
        HandleProjectAssetBrowserDroppedFiles(*dropped);
    // Cached frames do not run BuildContent, so keep the GPU pool's residency bookkeeping alive here. Visible entries
    // are touched first; everything else is eligible for the normal LRU eviction while off-screen prefetch continues.
    if (m_assetThumbnailPool)
    {
        for (const auto& itemKey : m_visibleThumbnailItemKeys)
        {
            const auto found = m_thumbnailResultsByItemKey.find(itemKey);
            if (found == m_thumbnailResultsByItemKey.end() || !found->second.cacheEntry)
                continue;
            const auto& result = found->second;
            const auto& key = result.cacheEntry->cacheKey;
            if (result.gpuTexture.IsValid())
                (void)m_assetThumbnailPool->Resolve(key, result.gpuTextureGeneration, m_thumbnailTextureFrameSerial);
            else if (const auto published = m_assetThumbnailsByCacheKey.find(key); published != m_assetThumbnailsByCacheKey.end())
                (void)published->second.Resolve(m_thumbnailTextureFrameSerial);
        }
        m_assetThumbnailPool->Prune(m_thumbnailTextureFrameSerial);
    }
    PruneCachedThumbnailTextures();

    ObserveContent(m_projectAssetPresentationGeneration, m_projectFolderTreeRefreshGeneration, m_projectDisplayItems.size(), m_currentFolderItems.size(), m_unfilteredCurrentFolderItems.size());
    ObserveContent(m_selectedProjectFolder, m_selectedProjectItem, EditorSelectionService::Get().GetSelection().revision, IsFocused());
    ObserveContent(m_projectSearchQuery, m_searchScope, m_labelFilter, m_importLogFilter, m_projectTypeFilter, m_effectiveNameQuery, m_effectiveTypeFilter, m_effectiveLabels, m_effectivePathGlob);
    ObserveContent(m_browserLocked, m_thumbnailSize, m_gridOffset, m_twoColumnLayout, m_sidebarWidthOverride, m_sidebarFocused, m_sidebarFocusIndex, m_showHiddenPackages, m_foldersFirst);
    ObserveContent(m_favoriteFolders);
    for (const auto& filter : m_savedSearches)
        ObserveContent(filter.id, filter.name);

    ObserveContent(static_cast<int>(m_contextMenuKind), m_contextMenuFromFolderTree, m_contextItem.has_value(), m_contextSavedSearchIndex, m_contextMenuAnchor.x, m_contextMenuAnchor.y, m_breadcrumbMenu.IsOpen());
    if (m_contextItem)
        ObserveContent(m_contextItem->kind, m_contextItem->projectRelativePath, m_contextItem->subAssetKey);
    ObserveContent(m_projectBrowserInlineRename.active, m_projectBrowserInlineRename.sourceProjectRelativePath, m_projectBrowserTextDialog.kind, m_projectBrowserTextDialog.title);
    ObserveContent(m_assetBrowserDragging, m_dropTargetFolderPath);
    if (m_assetBrowserDragging)
        ObserveContent(m_dragPosition.x, m_dragPosition.y, m_dragCopyMode);
    if (m_focusSearchRequested)
        MarkContentDirty();

    const bool animating = m_pingHighlightExpiresAt > now || std::any_of(m_groupFadeStart.begin(), m_groupFadeStart.end(), [now](const auto& entry)
                                                                         { return now - entry.second < 0.8; });
    ObserveContent(animating);
    if (animating)
        MarkContentDirty();
}

std::vector<AssetBrowser::WindowActionButton> AssetBrowser::GetWindowActions() const
{
    WindowActionButton lock;
    lock.id = "asset-browser.lock";
    lock.glyph = m_browserLocked ? "Locked" : "Lock";
    lock.iconId = std::string(m_browserLocked ? InspectorLock.value : InspectorUnlock.value);
    lock.tooltip = "Lock the Asset Browser to the current selection";
    lock.width = 16.0f;
    lock.active = m_browserLocked;
    lock.onClick = [this] {
        m_browserLocked = !m_browserLocked;
        EDITOR_CONTEXT(projectSettings).Set("asset_browser_locked", m_browserLocked ? 1 : 0);
        EDITOR_CONTEXT(projectSettings).Rewrite();
    };
    return {lock};
}

void AssetBrowser::OnDisplayWindowMenu(UI::GenericMenu& menu)
{
    const auto setTwoColumn = [this](bool twoColumn) {
        if (m_twoColumnLayout == twoColumn)
            return;
        m_twoColumnLayout = twoColumn;
        EDITOR_CONTEXT(projectSettings).Set("asset_browser_two_column", twoColumn ? 1 : 0);
        EDITOR_CONTEXT(projectSettings).Rewrite();
        m_sidebarFocused = false;
        m_gridOffset = 0;
        MarkProjectAssetDisplayItemsDirty();
    };
    menu.AddItem("Two Column Layout", [this, setTwoColumn] { setTwoColumn(true); }, m_twoColumnLayout);
    menu.AddItem("One Column Layout", [this, setTwoColumn] { setTwoColumn(false); }, !m_twoColumnLayout);
    menu.AddSeparator();
    menu.AddItem("Lock", [this] {
        m_browserLocked = !m_browserLocked;
        EDITOR_CONTEXT(projectSettings).Set("asset_browser_locked", m_browserLocked ? 1 : 0);
        EDITOR_CONTEXT(projectSettings).Rewrite();
    }, m_browserLocked);
    menu.AddItem("Show Hidden Packages", [this] {
        m_showHiddenPackages = !m_showHiddenPackages;
        EDITOR_CONTEXT(projectSettings).Set("asset_browser_show_hidden_packages", m_showHiddenPackages ? 1 : 0);
        EDITOR_CONTEXT(projectSettings).Rewrite();
        RebuildProjectAssetPresentation(BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::FilterChange));
    }, m_showHiddenPackages);
    m_packageIds = NLS::Editor::ListAssetBrowserPackageIds(
        ProjectRootFromAssetsFolder(m_projectAssetFolder));
    if (!m_packageIds.empty())
    {
        menu.AddSeparator();
        for (const auto& packageId : m_packageIds)
        {
            const auto displayName = std::filesystem::path(packageId).filename().generic_string();
            menu.AddItem("Hide Package: " + displayName, [this, packageId] {
                if (!m_hiddenPackages.erase(packageId))
                    m_hiddenPackages.insert(packageId);
                EDITOR_CONTEXT(projectSettings).Set("asset_browser_hidden_packages",
                    NLS::Editor::JoinAssetBrowserLabels(
                        std::vector<std::string>(m_hiddenPackages.begin(), m_hiddenPackages.end())));
                EDITOR_CONTEXT(projectSettings).Rewrite();
                RebuildProjectAssetPresentation(BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::FilterChange));
            }, m_hiddenPackages.contains(packageId));
        }
    }
}

void AssetBrowser::CloseContextMenu()
{
    if (m_contextMenuControl)
        m_contextMenuControl->Close();
    m_contextMenuHosted = false;
    m_contextMenuKind = ContextMenuKind::None;
    m_contextMenuFromFolderTree = false;
    m_contextItem.reset();
    m_contextSavedSearchIndex = -1;
}

void AssetBrowser::OpenItemContextMenu(
    const NLS::Editor::AssetBrowserItem& item,
    AssetBrowserPoint anchor,
    bool fromFolderTree)
{
    CloseContextMenu();
    m_breadcrumbMenu.Close();
    m_contextItem = item;
    m_contextMenuKind = ContextMenuKind::Item;
    m_contextMenuFromFolderTree = fromFolderTree;
    m_contextMenuAnchor = anchor;
    m_lastContextMenuAt = BrowserSeconds();
}

void AssetBrowser::OpenBackgroundContextMenu(AssetBrowserPoint anchor)
{
    CloseContextMenu();
    m_breadcrumbMenu.Close();
    m_contextMenuKind = ContextMenuKind::Background;
    m_contextMenuAnchor = anchor;
    m_lastContextMenuAt = BrowserSeconds();
}

void AssetBrowser::OpenSavedSearchContextMenu(int savedSearchIndex, AssetBrowserPoint anchor)
{
    CloseContextMenu();
    m_breadcrumbMenu.Close();
    m_contextSavedSearchIndex = savedSearchIndex;
    m_contextMenuKind = ContextMenuKind::SavedSearch;
    m_contextMenuAnchor = anchor;
    m_lastContextMenuAt = BrowserSeconds();
}

void AssetBrowser::OpenCreateContextMenu(AssetBrowserPoint anchor)
{
    CloseContextMenu();
    m_breadcrumbMenu.Close();
    m_contextMenuKind = ContextMenuKind::Create;
    m_contextMenuAnchor = anchor;
    m_lastContextMenuAt = BrowserSeconds();
}

std::vector<UI::GenericMenuItem> AssetBrowser::BuildCreateMenuItems(
    const std::string& targetProjectRelativeFolder,
    const std::filesystem::path& targetAbsoluteFolder)
{
    struct CreateEntryDef
    {
        const char* label;
        ProjectBrowserTextDialogKind kind;
        const char* title;
        const char* defaultName;
    };
    static constexpr std::array<CreateEntryDef, 17> createEntries{{
        {"Folder", ProjectBrowserTextDialogKind::CreateFolder, "New Folder", "New Folder"},
        {"Scene", ProjectBrowserTextDialogKind::CreateScene, "New Scene", "NewScene"},
        {"C# Script", ProjectBrowserTextDialogKind::CreateCSharpScript, "New C# Script", "NewScript"},
        {"Lua Script", ProjectBrowserTextDialogKind::CreateLuaScript, "New Lua Script", "NewLuaScript"},
        {"UI Document", ProjectBrowserTextDialogKind::CreateUIDocument, "New UI Document", "NewUI"},
        {"Particle System", ProjectBrowserTextDialogKind::CreateParticleSystem, "New Particle System", "NewParticle"},
        {"Standard Shader", ProjectBrowserTextDialogKind::CreateStandardShader, "New Standard Shader", "NewShader"},
        {"Standard PBR Shader", ProjectBrowserTextDialogKind::CreateStandardPBRShader, "New Standard PBR Shader", "NewStandardPBRShader"},
        {"Unlit Shader", ProjectBrowserTextDialogKind::CreateUnlitShader, "New Unlit Shader", "NewUnlitShader"},
        {"Unlit Texture Shader", ProjectBrowserTextDialogKind::CreateUnlitTextureShader, "New Unlit Texture Shader", "NewUnlitTextureShader"},
        {"Material Graph", ProjectBrowserTextDialogKind::CreateMaterialGraph, "New Material Graph", "NewMaterialGraph"},
        {"Material Function", ProjectBrowserTextDialogKind::CreateMaterialFunction, "New Material Function", "NewMaterialFunction"},
        {"Empty Material", ProjectBrowserTextDialogKind::CreateEmptyMaterial, "New Material", "NewMaterial"},
        {"Standard Material", ProjectBrowserTextDialogKind::CreateStandardMaterial, "New Material", "NewMaterial"},
        {"Standard PBR Material", ProjectBrowserTextDialogKind::CreateStandardPBRMaterial, "New Material", "NewMaterial"},
        {"Unlit Material", ProjectBrowserTextDialogKind::CreateUnlitMaterial, "New Material", "NewMaterial"},
        {"Default Surface Material", ProjectBrowserTextDialogKind::CreateDefaultSurfaceMaterial, "New Material", "NewMaterial"},
    }};
    std::vector<UI::GenericMenuItem> items;
    items.reserve(createEntries.size() + 8u);
    for (const auto& entry : createEntries)
    {
        UI::GenericMenuItem item;
        item.label = entry.label;
        item.action = [this, entry, targetProjectRelativeFolder, targetAbsoluteFolder] {
            RequestProjectBrowserTextDialog(entry.kind, entry.title,
                targetAbsoluteFolder, targetProjectRelativeFolder, {}, entry.defaultName);
        };
        items.push_back(std::move(item));
    }
    if (auto* topBar = EDITOR_EXEC(GetPanelsManager()).TryGetPanelAs<EditorTopBar>("Editor Top Bar"))
    {
        std::vector<std::pair<std::string, std::function<void()>>> extensions;
        for (const auto& [path, callback] : topBar->Commands())
            if (path.rfind("Assets/Create/", 0) == 0)
                extensions.emplace_back(path.substr(14), callback);
        if (!extensions.empty())
        {
            UI::GenericMenuItem separator;
            separator.separator = true;
            items.push_back(std::move(separator));
            for (auto& [label, callback] : extensions)
            {
                UI::GenericMenuItem item;
                item.label = std::move(label);
                item.action = [this, callback] { callback(); Refresh(); };
                items.push_back(std::move(item));
            }
        }
    }
    return items;
}

void AssetBrowser::BuildContextMenuItems()
{
    auto& menu = *m_contextMenuControl;
    if (m_contextMenuKind == ContextMenuKind::SavedSearch)
    {
        const int savedIndex = m_contextSavedSearchIndex;
        if (savedIndex < 0 || static_cast<size_t>(savedIndex) >= m_savedSearches.size())
        {
            CloseContextMenu();
            return;
        }
        const std::string savedName = m_savedSearches[static_cast<size_t>(savedIndex)].name;
        menu.AddItem("Rename Saved Search", [this, savedIndex, savedName] {
            RequestProjectBrowserTextDialog(ProjectBrowserTextDialogKind::RenameSavedSearch,
                "Rename Saved Search",
                ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, m_selectedProjectFolder),
                m_selectedProjectFolder, {}, savedName);
            m_projectBrowserTextDialog.savedSearchIndex = savedIndex;
        });
        menu.AddItem("Remove Saved Search", [this, savedIndex] {
            if (savedIndex < 0 || static_cast<size_t>(savedIndex) >= m_savedSearches.size())
                return;
            m_savedSearches.erase(m_savedSearches.begin() + savedIndex);
            SaveSavedSearchesToSettings();
        });
        return;
    }
    if (m_contextMenuKind == ContextMenuKind::Create)
    {
        const auto items = BuildCreateMenuItems(m_selectedProjectFolder,
            ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, m_selectedProjectFolder));
        for (const auto& item : items)
        {
            if (item.separator)
                menu.AddSeparator();
            else
                menu.AddItem(item.label, item.action, item.checked, item.enabled);
        }
        return;
    }
    if (m_contextMenuKind == ContextMenuKind::Background)
    {
        const std::string folder = m_selectedProjectFolder;
        const auto folderAbsolute =
            ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, folder);
        menu.AddSubmenu("Create", BuildCreateMenuItems(folder, folderAbsolute));
        menu.AddItem("Import New Asset...", [this, folderAbsolute] {
            ImportNewAssetsIntoFolder(folderAbsolute);
        }, false, !folderAbsolute.empty());
        menu.AddSeparator();
        bool canPaste = !m_projectAssetClipboardPaths.empty();
#ifdef _WIN32
        if (!canPaste)
            canPaste = !ReadWindowsClipboardFilePaths().empty();
#endif
        menu.AddItem("Paste", [this] { (void)PasteClipboardIntoCurrentFolder(); }, false, canPaste);
        menu.AddItem("Refresh", [this] { Refresh(); });
        menu.AddItem("Show in Explorer", [this, folderAbsolute] {
            NLS::Platform::SystemCalls::ShowInExplorer(folderAbsolute.string());
        }, false, !folderAbsolute.empty());
        return;
    }
    if (m_contextMenuKind != ContextMenuKind::Item || !m_contextItem)
    {
        CloseContextMenu();
        return;
    }
    const auto item = *m_contextItem;
    const auto identity = BuildAssetBrowserActionIdentity(item);
    const bool stillPresent = item.kind == AssetBrowserItemKind::Folder
        ? !item.absolutePath.empty()
        : identity.has_value() && std::any_of(m_projectDisplayItems.begin(), m_projectDisplayItems.end(),
            [&identity](const AssetBrowserDisplayItem& display) {
                return AssetBrowserItemMatchesActionIdentity(display.item, *identity);
            });
    if (!stillPresent)
    {
        CloseContextMenu();
        return;
    }
    const auto capabilities = BuildAssetBrowserWorkflowCapabilities(item);
    menu.AddItem("Open", [this, item] { OpenProjectGridItem(item); }, false, !m_contextMenuFromFolderTree);
    menu.AddItem("Preview", [this, item] { PreviewProjectGridItem(item); }, false, capabilities.canPreview);
    if (item.kind == AssetBrowserItemKind::Folder && capabilities.canCreateChildren)
    {
        menu.AddSubmenu("Create", BuildCreateMenuItems(item.projectRelativePath,
            ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, item.projectRelativePath)));
    }
    if (item.kind == AssetBrowserItemKind::Folder && capabilities.canImportHere)
    {
        menu.AddItem("Import New Asset...", [this, item] {
            ImportNewAssetsIntoFolder(
                ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, item.projectRelativePath));
        });
    }
    menu.AddItem("Rename", [this, item] { BeginInlineRenameProjectItem(item); }, false, capabilities.canRename);
    if (item.kind != AssetBrowserItemKind::GeneratedSubAsset)
    {
        std::vector<std::string> knownLabels = item.labels;
        for (const auto& current : m_currentFolderItems)
            for (const auto& label : current.labels)
                if (std::find(knownLabels.begin(), knownLabels.end(), label) == knownLabels.end())
                    knownLabels.push_back(label);
        std::sort(knownLabels.begin(), knownLabels.end());
        std::vector<UI::GenericMenuItem> labelItems;
        for (const auto& label : knownLabels)
        {
            const bool hasLabel = std::find(item.labels.begin(), item.labels.end(), label) != item.labels.end();
            UI::GenericMenuItem labelItem;
            labelItem.label = label;
            labelItem.checked = hasLabel;
            labelItem.action = [this, item, label, hasLabel] { (void)ModifyAssetLabel(item, label, !hasLabel); };
            labelItems.push_back(std::move(labelItem));
        }
        UI::GenericMenuItem separator;
        separator.separator = true;
        labelItems.push_back(std::move(separator));
        UI::GenericMenuItem newLabel;
        newLabel.label = "New Label...";
        newLabel.action = [this, item] {
            RequestProjectBrowserTextDialog(ProjectBrowserTextDialogKind::CreateLabel, "New Label",
                {}, {}, item.absolutePath, "");
        };
        labelItems.push_back(std::move(newLabel));
        menu.AddSubmenu("Labels", std::move(labelItems));
    }
    if (item.kind == AssetBrowserItemKind::SourceAsset)
        menu.AddItem("Copy", [this, item] { CopyProjectItemToClipboard(item); }, false, capabilities.canDuplicate);
    menu.AddItem("Duplicate", [this, item] { DuplicateProjectItem(item); }, false, capabilities.canDuplicate);
    menu.AddItem("Delete", [this, item] { DeleteProjectItem(item); }, false, capabilities.canDelete);
    menu.AddItem("Reimport", [this, item] { ReimportProjectAssetAsync(m_projectAssetFolder, item); }, false, capabilities.canReimport);
    if (item.kind == AssetBrowserItemKind::Folder)
    {
        const bool isFavorite = std::find(m_favoriteFolders.begin(), m_favoriteFolders.end(),
            item.projectRelativePath) != m_favoriteFolders.end();
        menu.AddItem(isFavorite ? "Remove from Favorites" : "Add to Favorites",
            [this, path = item.projectRelativePath] {
                const auto existing = std::find(m_favoriteFolders.begin(), m_favoriteFolders.end(), path);
                if (existing != m_favoriteFolders.end())
                    m_favoriteFolders.erase(existing);
                else
                    m_favoriteFolders.push_back(path);
                std::string joined;
                for (const auto& favorite : m_favoriteFolders)
                {
                    if (!joined.empty())
                        joined += ";";
                    joined += favorite;
                }
                EDITOR_CONTEXT(projectSettings).Set("asset_browser_favorites", joined);
                EDITOR_CONTEXT(projectSettings).Rewrite();
            });
    }
    menu.AddItem("Show in Explorer", [this, item] {
        NLS::Platform::SystemCalls::ShowInExplorer(item.absolutePath.string());
    }, false, capabilities.canShowInExplorer || !item.absolutePath.empty());
    if (item.kind != AssetBrowserItemKind::Folder)
        menu.AddItem("Properties", [this, item] { OpenProjectGridItemProperties(item); }, false, capabilities.canOpenProperties);
    if (auto* topBar = EDITOR_EXEC(GetPanelsManager()).TryGetPanelAs<EditorTopBar>("Editor Top Bar"))
    {
        std::vector<std::pair<std::string, std::function<void()>>> extensions;
        for (const auto& [path, callback] : topBar->Commands())
            if (path.rfind("Assets/", 0) == 0 && path.rfind("Assets/Create/", 0) != 0)
                extensions.emplace_back(path.substr(7), callback);
        if (!extensions.empty())
        {
            menu.AddSeparator();
            for (auto& [label, callback] : extensions)
                menu.AddItem(label, [this, callback] { callback(); Refresh(); });
        }
    }
}

void AssetBrowser::BuildOpenContextMenu(const Maths::Vector2 origin, const Maths::Vector2 surface)
{
    auto& menu = *m_contextMenuControl;
    menu.Clear();
    menu.SetMetrics(22.0f, 9.0f, 4.0f);
    BuildContextMenuItems();
    if (m_contextMenuKind == ContextMenuKind::None || menu.GetItemCount() == 0u)
    {
        CloseContextMenu();
        return;
    }
    menu.ShowAt(origin + Maths::Vector2{m_contextMenuAnchor.x, m_contextMenuAnchor.y},
        {0.0f, 0.0f, surface.x, surface.y});
}

void AssetBrowser::SyncContextMenu(MenuBar& popup, const Maths::Vector2 surface, const UI::Panel* focused)
{
    if (m_contextMenuKind == ContextMenuKind::None)
        return;
    if (!IsOpened() || (m_contextMenuHosted && !m_contextMenuControl->IsOpen()))
    {
        const bool restoreFocus = m_contextMenuHosted && IsOpened() && focused == nullptr;
        CloseContextMenu();
        if (restoreFocus)
            Focus();
        return;
    }
    if (m_contextMenuControl->IsOpen() || surface.x <= 0.0f || surface.y <= 0.0f)
        return;
    const auto& rect = GetRect();
    BuildOpenContextMenu({rect.x, rect.y}, surface);
    if (IsContextMenuOpen())
    {
        // The menu belongs to the popup panel from here on, whether the native window was
        // created or the docked panel draws it. Clearing the flag on a refused window made the
        // browser rebuild the menu every frame while GenericMenu still reported itself open, so
        // the rows never refreshed and the menu could not be dismissed.
        m_contextMenuHosted = true;
        popup.ShowContextMenu(m_contextMenuControl);
    }
}

namespace
{
Maths::Rect BrowserPanelBounds(const UI::UIElement& element)
{
    auto bounds = element.GetLayoutRect();
    for (auto* parent = element.GetParent(); parent; parent = parent->GetParent())
    {
        const auto& rect = parent->GetLayoutRect();
        const auto offset = parent->GetScrollOffset();
        bounds.x += rect.x - offset.x;
        bounds.y += rect.y - offset.y;
    }
    return bounds;
}

Maths::Vector2 BrowserMenuAnchor(const UI::UIEvent& event)
{
    const auto bounds = BrowserPanelBounds(*event.currentTarget);
    return {bounds.x, bounds.y + bounds.height};
}

void BindBrowserField(UI::TextField& field, std::string text, std::string hint, bool tabMovesFocus,
                      std::function<void(std::string_view)> change)
{
    UI::TextFieldOptions options;
    options.placeholder = std::move(hint);
    options.filter.maxLengthBytes = 255;
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    options.tabMovesFocus = tabMovesFocus;
    field.Synchronize(std::move(text), options);
    field.AddEventListener(UI::UIEventType::ValueChanged, [change = std::move(change)](UI::UIEvent& event)
                           { change(static_cast<const UI::TextField&>(*event.target).GetEditBuffer()); });
}
} // namespace

void AssetBrowser::LoadBrowserPreferences()
{
    if (m_prefsLoaded)
        return;
    m_prefsLoaded = true;
    auto& settings = EDITOR_CONTEXT(projectSettings);
    m_twoColumnLayout = settings.GetOrDefault<int>("asset_browser_two_column", 1) != 0;
    m_showHiddenPackages = settings.GetOrDefault<int>("asset_browser_show_hidden_packages", 0) != 0;
    m_foldersFirst = settings.GetOrDefault<int>("asset_browser_folders_first", 1) != 0;
    for (const auto& hidden : NLS::Editor::ParseAssetBrowserLabels(
             settings.GetOrDefault<std::string>("asset_browser_hidden_packages", "")))
        m_hiddenPackages.insert(hidden);
    const float savedSidebar = settings.GetOrDefault<float>("asset_browser_sidebar_width", 0.0f);
    if (savedSidebar > 0.0f)
        m_sidebarWidthOverride = savedSidebar;
    const float savedThumbnail = settings.GetOrDefault<float>("asset_browser_thumbnail_size", 0.0f);
    if (savedThumbnail > 0.0f)
        m_thumbnailSize = (std::clamp)(savedThumbnail, 16.0f, 96.0f);
    m_browserLocked = settings.GetOrDefault<int>("asset_browser_locked", 0) != 0;
    m_searchScope = RestoreAssetBrowserSearchScope(settings.GetOrDefault<int>("asset_browser_search_scope", 0));
    m_labelFilter = settings.GetOrDefault<std::string>("asset_browser_label_filter", "");
    const int legacyImportLog = (std::clamp)(settings.GetOrDefault<int>("asset_browser_import_log", 0), 0, 2);
    m_importLogFilter = legacyImportLog == 1 ? 3 : legacyImportLog;
    const auto expandedStored = settings.GetOrDefault<std::string>("asset_browser_expanded_folders", "");
    std::string current;
    for (const char c : expandedStored + ";")
    {
        if (c == ';')
        {
            if (!current.empty())
                m_expandedProjectFolders.insert(NormalizeProjectBrowserPath(current));
            current.clear();
        }
        else
            current += c;
    }
    const auto subStored = settings.GetOrDefault<std::string>("asset_browser_expanded_subassets", "");
    std::string subCurrent;
    for (const char c : subStored + ";")
    {
        if (c == ';')
        {
            if (!subCurrent.empty())
                m_expandedProjectAssetItems.insert(NormalizeProjectBrowserPath(subCurrent));
            subCurrent.clear();
        }
        else
            subCurrent += c;
    }
    RefreshParsedSearch();
}

namespace
{
void PlaceAssetBrowserElement(UI::UIElement& element, float x, float y, float w, float h)
{
    UI::UILayoutParams layout;
    layout.positionType = UI::UIPositionType::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(0.0f, w), (std::max)(0.0f, h)};
    layout.clipChildren = true;
    element.SetLayout(layout);
}

void RecordGridThumbnailDraw(const AssetBrowserItem& item, const AssetThumbnailServiceResult* preview, bool hasPreview, uint64_t frame)
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled())
        return;
    auto state = preview ? preview->presentationState : NLS::Editor::ThumbnailPresentationState::Loading;
    if (!hasPreview && state == NLS::Editor::ThumbnailPresentationState::Ready)
        state = NLS::Editor::ThumbnailPresentationState::Loading;
    NLS::Editor::RecordAssetBrowserThumbnailPresentationStateTelemetry(item.projectRelativePath, state, preview);
    if (hasPreview && state == NLS::Editor::ThumbnailPresentationState::Ready && preview != nullptr && preview->previewQuality == NLS::Editor::ThumbnailPreviewQuality::Canonical)
        NLS::Editor::RecordAssetBrowserThumbnailCanonicalDrawTelemetry(item.projectRelativePath);

    if (frame % kAssetBrowserThumbnailDrawOutcomeSamplePeriodFrames == 0u)
    {
        using NLS::Editor::AssetBrowserThumbnailDrawOutcome;
        const auto outcome = hasPreview ? AssetBrowserThumbnailDrawOutcome::Thumbnail : ((!preview || preview->fallbackIcon.empty()) ? AssetBrowserThumbnailDrawOutcome::TypeFallback : AssetBrowserThumbnailDrawOutcome::Fallback);
        NLS::Editor::RecordAssetBrowserThumbnailDrawOutcomeTelemetry(item.projectRelativePath, outcome);
    }
}
} // namespace

void AssetBrowser::GridThumbnailSlot::AddLabel(UI::UIElement& card, const AssetBrowserItem& item, const AssetBrowserGridLayout& gridLayout, bool focused, bool displayPreview) const
{
    const float labelY = displaySize;
    const float gridLabelHeight = AssetBrowserGridLabelHeight(static_cast<float>(gridFontSize));
    const float tileWidth = gridLayout.cellWidth;
    auto labelGroup = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "grid-label/" + id);
    labelGroup->SetInteractive(false);
    const bool showType = displayPreview && item.type != AssetBrowserItemType::Texture;
    const float iconSize = (std::min)(14.0f, gridLabelHeight);
    const float iconSpace = showType ? iconSize + 2.0f : 0.0f;
    const float selectionPad = (std::min)(4.0f, gridLayout.horizontalSpacing * 0.5f);
    const float maxText = tileWidth - iconSpace;
    const float textWidth = (std::min)(maxText, std::ceil(UI::MeasureTextWidth(item.displayName, gridFontSize)) + 1.0f);
    const float groupWidth = iconSpace + textWidth;
    const float groupX = std::round((tileWidth - groupWidth) * 0.5f);
    if (selected)
    {
        auto labelSelection = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "label-selection/" + id);
        labelSelection->SetInteractive(false);
        labelSelection->AddClass(focused ? "ab-grid-label-selected" : "ab-grid-label-inactive");
        PlaceAssetBrowserElement(*labelSelection, -selectionPad, labelY, tileWidth + 2.0f * selectionPad, gridLabelHeight);
        card.AddChild(std::move(labelSelection));
    }
    PlaceAssetBrowserElement(*labelGroup, groupX, labelY, groupWidth, gridLabelHeight);
    auto& group = card.AddChild(std::move(labelGroup));
    if (showType && EDITOR_CONTEXT(editorResources))
    {
        const auto iconId = item.type == AssetBrowserItemType::Mesh ? ToolbarGrid : AssetIconResolver::Default().ResolveBrowserType(item.type);
        if (auto icon = EDITOR_CONTEXT(editorResources)->GetIconPainter().MakeIconElement("grid-label-icon/" + id, iconId, {iconSize, iconSize}, selected ? IconState::Selected : IconState::Normal))
        {
            PlaceAssetBrowserElement(*icon, 0.0f, (gridLabelHeight - iconSize) * 0.5f, iconSize, iconSize);
            group.AddChild(std::move(icon));
        }
    }
    auto text = std::make_unique<UI::Label>("name/" + id);
    text->SetText(item.displayName);
    text->AddClass("ab-grid-label-text");
    if (selected && focused)
        text->AddClass("ab-grid-label-active");
    PlaceAssetBrowserElement(*text, iconSpace, 0.0f, textWidth, gridLabelHeight);
    group.AddChild(std::move(text));
}

void AssetBrowser::GridThumbnailSlot::AddImage(UI::UIElement& card, const ThumbnailTextureHandle& texture, std::unique_ptr<UI::Image> image, bool hasPreview) const
{
    image->SetOpacity(opacity);
    const AssetBrowserRect bounds{{previewInset, previewInset}, {displaySize - previewInset, displaySize - previewInset}};
    const auto preview = ComputeAssetBrowserThumbnailRect(bounds, texture.width, texture.height);
    const float imageWidth = preview.max.x - preview.min.x;
    const float imageHeight = preview.max.y - preview.min.y;
    if (onStrip && hasPreview)
    {
        auto mask = std::make_unique<UI::RectMask2D>("subasset-preview-mask/" + id);
        mask->SetInteractive(false);
        mask->SetCornerRadii({previewRadius, previewRadius, previewRadius, previewRadius});
        PlaceAssetBrowserElement(*mask, preview.min.x, preview.min.y, imageWidth, imageHeight);
        PlaceAssetBrowserElement(*image, 0.0f, 0.0f, imageWidth, imageHeight);
        mask->AddChild(std::move(image));
        card.AddChild(std::move(mask));
    }
    else
    {
        PlaceAssetBrowserElement(*image, preview.min.x, preview.min.y, imageWidth, imageHeight);
        card.AddChild(std::move(image));
    }
}

void AssetBrowser::ObserveVisibleThumbnailFrame() const
{
    if (!NLS::Core::IsArtifactLoadTelemetryEnabled() || !m_visibleThumbnailItemsKnown)
        return;

    auto& state = ThumbnailDrawOutcomeTelemetryState();
    {
        std::lock_guard lock(state.mutex);
        if (state.initialVisibleSetStarted)
            return;
    }

    std::vector<std::string> keys;
    keys.reserve(m_visibleThumbnailItems.size());
    for (const auto& item : m_visibleThumbnailItems)
    {
        if (CanGenerateAssetBrowserThumbnail(item))
            keys.push_back(item.projectRelativePath);
    }
    BeginAssetBrowserThumbnailVisibleSetTelemetry(keys.size(), keys, m_visibleThumbnailFingerprint);
    {
        std::lock_guard lock(state.mutex);
        if (!state.initialVisibleSetStarted)
            return;
    }

    // A cache hit can already be attached before the viewport stabilizes.
    for (const auto& slot : m_gridThumbnailSlots)
    {
        if (slot.index >= m_projectDisplayItems.size())
            continue;
        const auto& item = m_projectDisplayItems[slot.index].item;
        const auto found = m_thumbnailResultsByItemKey.find(slot.key);
        const auto* preview = found == m_thumbnailResultsByItemKey.end() ? nullptr : &found->second;
        RecordGridThumbnailDraw(item, preview, slot.hasBoundPreview, m_thumbnailTextureFrameSerial);
    }
}

void AssetBrowser::UpdateContent(UI::UIElement& root, float, float)
{
    if (m_uploadedThumbnailPaths.empty())
    {
        ObserveVisibleThumbnailFrame();
        return;
    }

    NLS_PROFILE_NAMED_SCOPE("AssetBrowser::UpdateContent.Thumbnails");
    UI::IdentityScopeGuard identity(GetContentIdentity());
    std::unordered_set<std::string> uploaded;
    uploaded.swap(m_uploadedThumbnailPaths);
    for (auto& slot : m_gridThumbnailSlots)
    {
        const auto found = m_thumbnailResultsByItemKey.find(slot.key);
        if (found == m_thumbnailResultsByItemKey.end())
            continue;
        const auto& result = found->second;
        if (result.imagePath.empty() || !uploaded.contains(result.imagePath.lexically_normal().generic_string()))
            continue;
        auto* card = root.FindByName("asset/" + slot.id);
        if (!card || slot.index >= m_projectDisplayItems.size() || result.gpuTexture.IsValid())
        {
            MarkContentDirty();
            return;
        }
        const auto& item = m_projectDisplayItems[slot.index].item;
        if (item.projectRelativePath + "#" + item.subAssetKey != slot.id)
        {
            MarkContentDirty();
            return;
        }
        const auto texture = ResolveCachedThumbnailTextureHandle(result.imagePath, false, CachedThumbnailTextureColorSpace(result));
        auto image = MakeThumbnailImage("preview/" + slot.id, texture, slot.selected);
        if (!image)
        {
            MarkContentDirty();
            return;
        }
        const auto remove = [&](const std::string& name)
        {
            if (auto* child = card->FindByName(name + slot.id); child && child->GetParent() == card)
                card->RemoveChild(*child);
        };
        remove("type-icon/");
        remove("subasset-preview-mask/");
        remove("preview/");
        remove("label-selection/");
        remove("grid-label/");
        slot.AddLabel(*card, item, m_gridLayout, IsFocused() && !m_sidebarFocused, true);
        slot.AddImage(*card, texture, std::move(image), true);
        slot.hasBoundPreview = true;
        RecordGridThumbnailDraw(item, &result, true, m_thumbnailTextureFrameSerial);
    }
    ObserveVisibleThumbnailFrame();
}

std::unique_ptr<UI::UIElement> AssetBrowser::BuildContent(float width, float height)
{
    m_uploadedThumbnailPaths.clear();
    m_gridThumbnailSlots.clear();
    using namespace NLS::Editor;
    const bool searchingNow = HasActiveSearch();
    const bool editingName = m_projectBrowserTextDialog.kind != ProjectBrowserTextDialogKind::None;
    UI::IdentityScopeGuard identity(GetContentIdentity());
    if (!m_browserLayout)
        m_browserLayout = std::make_unique<AssetBrowserLayout>(m_editorAssetFolder);
    const auto styles = m_browserLayout->ResolveStyles(GetEditorNSSTheme());
    if (GetStyleSheet() != styles)
        SetStyleSheet(styles);
    auto view = m_browserLayout->Instantiate(
        {m_twoColumnLayout, searchingNow, searchingNow || !m_projectSearchQuery.empty(), editingName, m_sidebarWidthOverride},
        {width, height});
    auto& root = view.root;
    if (!root)
        return nullptr;
    root->AddEventListener(UI::UIEventType::KeyDown, [this](UI::UIEvent& event)
                           { HandleAssetBrowserKey(event); });

    // Content is being rebuilt, so this frame's thumbnail usage is recomputed. On a cached frame the set keeps the
    // previous build's keys, which is what stops PumpPresentation from releasing textures the cached tree still uses.
    if (m_assetThumbnailPool)
        m_assetThumbnailPool->Prune(m_thumbnailTextureFrameSerial);
    m_thumbnailTexturesUsedThisFrame.clear();
    if (!m_thumbnailTexturesPendingRelease.empty())
    {
        auto pending = std::move(m_thumbnailTexturesPendingRelease);
        m_thumbnailTexturesPendingRelease.clear();
        for (const auto& key : pending)
            ReleaseCachedThumbnailTexture(key);
    }
    auto previousFileIcons = std::move(m_visibleFileIcons);
    m_visibleFileIcons.clear();
    static constexpr auto place = PlaceAssetBrowserElement;
    constexpr float gap = 4;
    const float treeRow = GetEditorMetrics().iconSize;
    const auto label = [&](UI::UIElement& parent, std::string id, std::string text, float x, float y, float w)
    {
        auto control = std::make_unique<UI::Label>(std::move(id));
        control->SetText(std::move(text));
        place(*control, x, y, w, GetEditorMetrics().controlHeight);
        parent.AddChild(std::move(control));
    };
    const auto rowLabel = [&](UI::UIElement& parent, std::string id, const std::string& text, float left, float width, bool heading = false)
    {
        auto control = std::make_unique<UI::Label>(std::move(id));
        control->SetText(text);
        control->SetInteractive(false);
        control->AddClass("ab-row-label");
        if (heading)
            control->AddClass("ab-row-heading");
        place(*control, left, 0.0f, width, treeRow);
        parent.AddChild(std::move(control));
    };
    const auto styleRow = [](UI::UIElement& element, bool selected, bool focused, bool dropTarget = false)
    {
        ApplyPanelRow(element, selected, dropTarget);
        element.AddClass("ab-browser-row");
        if (selected && !focused)
            element.AddClass("ab-inactive");
    };
    const auto addRowArrow = [&](UI::UIElement& parent, const std::string& id, bool expanded)
    {
        std::unique_ptr<UI::UIElement> arrow;
        if (EDITOR_CONTEXT(editorResources))
        {
            arrow = EDITOR_CONTEXT(editorResources)->GetIconPainter().MakeIconElement(id, expanded ? GlyphCaretDown : GlyphCaretRight, {treeRow, treeRow}, IconState::Normal);
        }
        if (!arrow)
            arrow = std::make_unique<UI::DisclosureArrow>(id, expanded ? UI::DisclosureArrowDirection::Down : UI::DisclosureArrowDirection::Right);
        arrow->SetInteractive(false);
        arrow->AddClass("editor-disclosure-arrow");
        place(*arrow, 0.0f, 0.0f, treeRow, treeRow);
        parent.AddChild(std::move(arrow));
    };
    const auto saveSidebarWidth = [this] {
        EDITOR_CONTEXT(projectSettings).Set("asset_browser_sidebar_width", m_sidebarWidthOverride);
        EDITOR_CONTEXT(projectSettings).Rewrite();
    };
    const auto saveThumbnailSize = [this] {
        EDITOR_CONTEXT(projectSettings).Set("asset_browser_thumbnail_size", m_thumbnailSize);
        EDITOR_CONTEXT(projectSettings).Rewrite();
    };
    const auto saveExpandedFolders = [this] {
        std::string joined;
        for (const auto& path : m_expandedProjectFolders)
        {
            if (!joined.empty())
                joined += ";";
            joined += path;
        }
        EDITOR_CONTEXT(projectSettings).Set("asset_browser_expanded_folders", joined);
        EDITOR_CONTEXT(projectSettings).Rewrite();
    };

    const auto bindIcon = [&](UI::Image& image, IconId icon)
    {
        image.SetInteractive(false);
        if (EDITOR_CONTEXT(editorResources))
        {
            auto source = EDITOR_CONTEXT(editorResources)->GetIconPainter().MakeIconElement(image.GetName(), icon, image.GetLayout().size, IconState::Normal);
            if (const auto* iconImage = dynamic_cast<UI::Image*>(source.get()))
            {
                (void)image.Synchronize(iconImage->GetOptions());
                image.SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
            }
        }
    };
    const auto bindToolIcon = [&](const char* name, IconId icon)
    {
        if (auto* image = dynamic_cast<UI::Image*>(root->FindByName(name)))
            bindIcon(*image, icon);
    };
    bindToolIcon("create-menu-icon", GlyphPlus);
    bindToolIcon("create-menu-caret", GlyphCaretDown);
    bindToolIcon("search-icon", GlyphSearch);
    bindToolIcon("clear-search-icon", GlyphClose);
    bindToolIcon("type-filter-icon", GlyphFilterType);
    bindToolIcon("label-filter-icon", GlyphFilterLabel);
    bindToolIcon("save-search-icon", GlyphBookmark);
    ApplyPanelControl(*view.typeFilter, m_effectiveTypeFilter != AssetBrowserItemType::All);
    ApplyPanelControl(*view.labelFilter, !m_effectiveLabels.empty());

    constexpr float kMinThumbnailSize = 16.0f;
    constexpr float kMaxThumbnailSize = 96.0f;
    m_thumbnailSize = (std::clamp)(m_thumbnailSize, kMinThumbnailSize, kMaxThumbnailSize);
    const float displaySize = ResolveAssetBrowserThumbnailDisplaySize(m_thumbnailSize);
    const bool listMode = ResolveAssetBrowserContentViewMode(m_thumbnailSize, m_twoColumnLayout, searchingNow) == AssetBrowserContentViewMode::List;
    if (view.pathLabel->IsVisibleInHierarchy())
    {
        std::string bottomSelectedPath = m_selectedProjectFolder;
        const AssetBrowserItem* bottomSelectedItem = nullptr;
        if (m_selectedProjectItem.has_value())
        {
            for (const auto& display : m_projectDisplayItems)
            {
                if (AssetBrowserItemMatchesActionIdentity(display.item, *m_selectedProjectItem))
                {
                    // The bottom bar shows the asset file path only; the sub-asset key is not part
                    // of it.
                    bottomSelectedItem = &display.item;
                    bottomSelectedPath = display.item.kind == AssetBrowserItemKind::GeneratedSubAsset && !display.item.sourceAssetPath.empty() ? display.item.sourceAssetPath : display.item.projectRelativePath;
                    break;
                }
            }
        }
        std::vector<std::string> bottomPathSegments;
        {
            std::string segment;
            for (const char c : bottomSelectedPath + "/")
            {
                if (c == '/')
                {
                    if (!segment.empty())
                        bottomPathSegments.push_back(segment);
                    segment.clear();
                }
                else
                {
                    segment += c;
                }
            }
        }
        const float bottomPathWidth = UI::MeasureTextWidth(bottomSelectedPath, static_cast<uint16_t>(view.pathLabel->GetStyle().fontSize));
        const bool bottomPathWrapped = searchingNow && bottomPathSegments.size() > 1u && bottomPathWidth > view.pathLabel->GetLayoutRect().width;
        const auto segmentIconId = [&](const size_t segmentIndex)
        {
            const bool isLastSegment = segmentIndex + 1u == bottomPathSegments.size();
            if (!isLastSegment || bottomSelectedItem == nullptr || bottomSelectedItem->kind == AssetBrowserItemKind::Folder)
            {
                return std::string(AssetIconResolver::Default().ResolveFolderIcon(false).value);
            }
            const auto& iconPath = bottomSelectedItem->kind == AssetBrowserItemKind::GeneratedSubAsset && !bottomSelectedItem->sourceAssetPath.empty() ? bottomSelectedItem->sourceAssetPath : bottomSelectedItem->projectRelativePath;
            return std::string(AssetIconResolver::Default().ResolvePath(iconPath).value);
        };
        view.pathLabel->SetText(bottomPathWrapped ? bottomPathSegments.front() : bottomSelectedPath);
        view.pathLabel->SetTooltip(bottomSelectedPath);
        const size_t iconIndex = bottomPathWrapped || bottomPathSegments.empty() ? 0u : bottomPathSegments.size() - 1u;
        bindIcon(*view.pathIcon, IconId{segmentIconId(iconIndex)});
        if (bottomPathWrapped)
        {
            for (size_t index = bottomPathSegments.size() - 1u; index > 0; --index)
            {
                const auto id = "selected-path/" + std::to_string(index);
                auto segment = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/row");
                segment->AddClass("ab-path-row");
                auto icon = std::make_unique<UI::Image>(id + "/icon");
                icon->SetLayout(view.pathIcon->GetLayout());
                bindIcon(*icon, IconId{segmentIconId(index)});
                auto text = std::make_unique<UI::Label>(id);
                text->AddClass("ab-path-label");
                text->SetText(bottomPathSegments[index]);
                text->SetTooltip(bottomSelectedPath);
                segment->AddChild(std::move(icon));
                segment->AddChild(std::move(text));
                view.pathSegments->AddChild(std::move(segment));
            }
            styles->Apply(*root);
            root->LayoutWith({width, height});
        }
        auto* iconSizeSlider = view.iconSize;
        UI::SliderOptions sliderOptions;
        sliderOptions.range = {kMinThumbnailSize, kMaxThumbnailSize, 1.0};
        sliderOptions.value = m_thumbnailSize;
        iconSizeSlider->Synchronize(sliderOptions);
        iconSizeSlider->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                                         {
                const float nextSize = (std::clamp)(
                    static_cast<float>(std::round(static_cast<const UI::Slider&>(*event.target).GetValue())),
                    16.0f, 96.0f);
                m_thumbnailSize = nextSize; });
        iconSizeSlider->AddEventListener(UI::UIEventType::PointerUp, [saveThumbnailSize](UI::UIEvent&)
                                         { saveThumbnailSize(); });
    }

    auto* grid = view.grid;
    const float gridHeight = grid->GetLayoutRect().height;
    const auto gridFontSize = static_cast<uint16_t>(grid->GetStyle().fontSize);
    const float gridLabelHeight = AssetBrowserGridLabelHeight(static_cast<float>(gridFontSize));
    const auto measureGrid = [&]
    {
        const float width = grid->GetLayoutRect().width;
        if (!listMode)
            return ComputeAssetBrowserGridLayout(width, displaySize, m_projectDisplayItems.size(), gridLabelHeight);
        AssetBrowserGridLayout list;
        list.cellWidth = width;
        list.cellHeight = treeRow;
        list.margin = 0.0f;
        list.horizontalSpacing = 0.0f;
        list.verticalSpacing = 0.0f;
        list.rows = m_projectDisplayItems.size();
        list.contentHeight = static_cast<float>(list.rows) * treeRow;
        return list;
    };
    auto gridLayout = measureGrid();
    if (gridHeight > 0.0f && gridLayout.contentHeight > gridHeight)
    {
        view.ShowScrollbar(true);
        gridLayout = measureGrid();
    }
    const float contentWidth = grid->GetLayoutRect().width;

    m_folderDropTargets.clear();
    const auto gridDropFolder = NormalizeProjectBrowserPath(m_twoColumnLayout ? m_selectedProjectFolder : std::string("Assets"));
    if (grid->GetIdentity() != 0u && !gridDropFolder.empty())
        m_folderDropTargets[grid->GetIdentity()] = gridDropFolder;
    if (m_twoColumnLayout)
    {
        int sidebarRowCounter = 0;
        auto* folderList = view.folders;
        const float sidebar = folderList->GetViewExtent().x;
        folderList->AddEventListener(UI::UIEventType::PointerDown, [this](UI::UIEvent&)
                                     { m_sidebarFocused = true; });
        folderList->AddEventListener(UI::UIEventType::ContextMenu, [this](UI::UIEvent& event)
                                     {
        OpenBackgroundContextMenu({event.position.x, event.position.y});
        event.StopPropagation(); });
        m_sidebarPageRows = (std::max)(1, static_cast<int>(folderList->GetViewExtent().y / treeRow));
        std::optional<float> focusedRowY;
        const auto trackSidebarRow = [&](UI::UIElement& rowElement, int index, float y)
        {
            if (m_sidebarFocused && m_sidebarFocusIndex == index)
                focusedRowY = y;
            rowElement.AddEventListener(UI::UIEventType::PointerDown, [this, index](UI::UIEvent&)
                                        {
                m_sidebarFocused = true;
                m_sidebarFocusIndex = index; });
        };
        float folderY = 1.0f;
        const auto attachFolderContextMenu = [this](UI::UIElement& folderButton, const std::string& path, const std::string& displayName)
        {
            folderButton.AddEventListener(UI::UIEventType::ContextMenu, [this, path, displayName](UI::UIEvent& event)
                                          {
            AssetBrowserItem folderItem;
            folderItem.displayName = displayName;
            folderItem.projectRelativePath = path;
            folderItem.absolutePath = ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, path);
            folderItem.kind = AssetBrowserItemKind::Folder;
            folderItem.type = AssetBrowserItemType::Folder;
            folderItem.dragResourcePath = path;
            folderItem.selectionResourcePath = path;
            OpenItemContextMenu(folderItem, {event.position.x, event.position.y}, true);
            event.StopPropagation(); });
        };
        const auto addFolderRow = [&](const std::string& idPrefix, const std::string& path, IconId iconId, const std::string& displayName, float iconX)
        {
            auto rowPanelPtr = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, idPrefix + path);
            place(*rowPanelPtr, 0.0f, folderY, sidebar, treeRow);
            rowPanelPtr->SetInteractive(true);
            const int sidebarRowIndex = sidebarRowCounter++;
            trackSidebarRow(*rowPanelPtr, sidebarRowIndex, folderY);
            const bool highlighted = m_sidebarFocused ? sidebarRowIndex == m_sidebarFocusIndex : path == m_selectedProjectFolder;
            const bool focused = IsFocused() && m_sidebarFocused;
            styleRow(*rowPanelPtr, highlighted, focused,
                (m_assetBrowserDragging && path == m_dropTargetFolderPath) ||
                    path == m_externalSceneObjectDropFolder);
            auto& rowPanel = folderList->AddChild(std::move(rowPanelPtr));
            if (EDITOR_CONTEXT(editorResources))
            {
                auto icon = EDITOR_CONTEXT(editorResources)->GetIconPainter().MakeIconElement(idPrefix + "icon/" + path, iconId, {treeRow, treeRow}, highlighted && focused ? IconState::Selected : IconState::Normal);
                if (icon)
                {
                    place(*icon, iconX, 0.0f, treeRow, treeRow);
                    rowPanel.AddChild(std::move(icon));
                }
            }
            const float labelX = iconX + treeRow + 1.0f;
            rowLabel(rowPanel, idPrefix + "name/" + path, displayName, labelX, sidebar - labelX - gap, path == m_projectFolderTree.projectRelativePath);
            rowPanel.SetTooltip(displayName);
            rowPanel.AddEventListener(UI::UIEventType::PointerUp, [this, path](UI::UIEvent& event)
                                      {
            if (BrowserSeconds() - m_lastContextMenuAt < 0.3)
                return;
            for (auto* element = event.target; element != nullptr; element = element->GetParent())
                if (element == event.currentTarget)
                {
                    m_pendingReveal.reset();
                    CloseContextMenu();
                    SelectProjectFolder(path);
                    return;
                } });
            if (rowPanel.GetIdentity() != 0u)
                m_folderDropTargets[rowPanel.GetIdentity()] = path;
            attachFolderContextMenu(rowPanel, path, displayName);
        };
        const auto addFolder = [&](auto&& self, const AssetBrowserFolderNode& folder, size_t depth) -> void
        {
            if (folder.projectRelativePath.empty())
                return;
            const auto path = folder.projectRelativePath;
            const float x = gap + static_cast<float>(depth) * 14.0f;
            const bool expanded = m_expandedProjectFolders.contains(path) || depth == 0;
            std::error_code folderError;
            const auto folderIcon = AssetIconResolver::Default().ResolveFolderIcon(
                std::filesystem::is_empty(folder.absolutePath, folderError) && !folderError);
            addFolderRow("folder/", path, folderIcon, folder.displayName, x + treeRow);
            if (folder.hasChildren && depth > 0)
            {
                auto expandPanelPtr = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "expand/" + path);
                place(*expandPanelPtr, x, folderY, treeRow, treeRow);
                expandPanelPtr->SetInteractive(true);
                auto& expandPanel = *expandPanelPtr;
                folderList->AddChild(std::move(expandPanelPtr));
                addRowArrow(expandPanel, "expand-arrow/" + path, expanded);
                expandPanel.AddEventListener(UI::UIEventType::PointerUp, [this, path, saveExpandedFolders](UI::UIEvent&)
                                             {
                if (!m_expandedProjectFolders.erase(path)) m_expandedProjectFolders.insert(path);
                MarkContentDirty();
                saveExpandedFolders();
                RebuildProjectFolderTreePresentation(); });
                if (expandPanel.GetIdentity() != 0u)
                    m_folderDropTargets[expandPanel.GetIdentity()] = path;
                attachFolderContextMenu(expandPanel, path, folder.displayName);
            }
            folderY += treeRow;
            if (expanded)
                for (const auto& child : folder.children)
                    self(self, child, depth + 1);
        };

        if (!m_favoritesLoaded)
        {
            m_favoritesLoaded = true;
            const auto stored = EDITOR_CONTEXT(projectSettings).GetOrDefault<std::string>("asset_browser_favorites", "");
            std::string current;
            for (const char c : stored + ";")
            {
                if (c == ';')
                {
                    if (!current.empty())
                        m_favoriteFolders.push_back(NormalizeProjectBrowserPath(current));
                    current.clear();
                }
                else
                    current += c;
            }
        }
        if (!m_savedSearchesLoaded)
        {
            m_savedSearchesLoaded = true;
            LoadSavedSearchesFromSettings();
        }
        if (!m_favoriteFolders.empty() || !m_savedSearches.empty())
        {
            auto heading = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "favorites-header");
            place(*heading, 0.0f, folderY, sidebar, treeRow);
            rowLabel(*heading, "favorites-title", "Favorites", gap + treeRow, sidebar - treeRow - 2.0f * gap, true);
            folderList->AddChild(std::move(heading));
            folderY += treeRow;
            for (const auto& favoritePath : m_favoriteFolders)
            {
                const std::string displayName = [&]
                {
                    const auto name = std::filesystem::path(favoritePath).filename().generic_string();
                    return name.empty() ? favoritePath : name;
                }();
                addFolderRow("favorite/", favoritePath, AssetFolderFavorite, displayName, gap + treeRow + 14.0f);
                folderY += treeRow;
            }
        }
        if (!m_savedSearches.empty())
        {
            for (size_t i = 0; i < m_savedSearches.size(); ++i)
            {
                const auto entry = m_savedSearches[i];
                auto rowPanelPtr = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "saved-search/" + entry.name);
                place(*rowPanelPtr, 0.0f, folderY, sidebar, treeRow);
                rowPanelPtr->SetInteractive(true);
                const int savedRowIndex = sidebarRowCounter++;
                trackSidebarRow(*rowPanelPtr, savedRowIndex, folderY);
                const bool matches = entry.folder == m_selectedProjectFolder && entry.query == m_projectSearchQuery && entry.type == m_projectTypeFilter && entry.searchScope == m_searchScope;
                styleRow(*rowPanelPtr, m_sidebarFocused ? savedRowIndex == m_sidebarFocusIndex : matches, IsFocused() && m_sidebarFocused);
                auto& rowPanel = *rowPanelPtr;
                folderList->AddChild(std::move(rowPanelPtr));
                if (EDITOR_CONTEXT(editorResources))
                {
                    if (auto icon = EDITOR_CONTEXT(editorResources)->GetIconPainter().MakeIconElement("saved-search-icon/" + entry.id, GlyphSearch, {treeRow, treeRow}, IconState::Normal))
                    {
                        place(*icon, gap + treeRow + 14.0f, 0.0f, treeRow, treeRow);
                        rowPanel.AddChild(std::move(icon));
                    }
                }
                const float nameX = gap + 2.0f * treeRow + 15.0f;
                rowLabel(rowPanel, "saved-search-name/" + entry.id, entry.name, nameX, sidebar - nameX - gap);
                rowPanel.SetTooltip(entry.name);
                rowPanel.AddEventListener(UI::UIEventType::PointerUp, [this, i](UI::UIEvent& event)
                                          {
                if (BrowserSeconds() - m_lastContextMenuAt < 0.3)
                    return;
                for (auto* element = event.target; element != nullptr; element = element->GetParent())
                    if (element == event.currentTarget)
                    {
                        ApplySavedSearch(i);
                        return;
                    } });
                rowPanel.AddEventListener(UI::UIEventType::ContextMenu, [this, i](UI::UIEvent& event)
                                          {
                OpenSavedSearchContextMenu(static_cast<int>(i), {event.position.x, event.position.y});
                event.StopPropagation(); });
                folderY += treeRow;
            }
        }
        if (!m_favoriteFolders.empty() || !m_savedSearches.empty())
            folderY += treeRow;
        addFolder(addFolder, m_projectFolderTree, 0);
        folderList->SetContentExtent({sidebar, folderY});
        if (std::exchange(m_revealSidebarRow, false) && focusedRowY)
        {
            auto* panel = GetVisualPanel();
            auto* previousRoot = panel ? panel->GetRoot() : nullptr;
            const auto* previous = previousRoot ? previousRoot->FindByName("folders") : nullptr;
            const float current = previous ? previous->GetScrollOffset().y : 0.0f;
            const float bottom = *focusedRowY + treeRow;
            const float offset = (std::min)(*focusedRowY, (std::max)(current, bottom - folderList->GetViewExtent().y));
            auto options = folderList->GetOptions();
            options.syncOffsetOnReconcile = true;
            folderList->SynchronizeToLayout(options);
            folderList->SetOffset({0.0f, offset});
        }
        auto& splitter = *view.splitter;
        splitter.AddEventListener(UI::UIEventType::PointerDown, [this, sidebar](UI::UIEvent& event) {
            m_splitterDragging = true;
            m_splitterStartX = event.position.x;
            m_splitterStartWidth = sidebar;
            event.requestPointerCapture = true;
        });
        splitter.AddEventListener(UI::UIEventType::PointerMove, [this, width](UI::UIEvent& event) {
            if (!m_splitterDragging)
                return;
            m_sidebarWidthOverride = (std::clamp)(
                m_splitterStartWidth + (event.position.x - m_splitterStartX), 50.0f, (std::max)(50.0f, width * 0.6f));
            event.StopPropagation();
        });
        splitter.AddEventListener(UI::UIEventType::PointerUp, [this, saveSidebarWidth](UI::UIEvent&) {
            m_splitterDragging = false;
            saveSidebarWidth();
        });
        splitter.AddEventListener(UI::UIEventType::PointerCancel, [this](UI::UIEvent&) {
            m_splitterDragging = false;
        });
    }

    ApplyPanelControl(*view.create, m_contextMenuKind == ContextMenuKind::Create);
    view.create->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent& event)
                                  {
        if (m_contextMenuKind == ContextMenuKind::Create)
            CloseContextMenu();
        else
        {
            const auto anchor = BrowserMenuAnchor(event);
            OpenCreateContextMenu({anchor.x, anchor.y});
        } });
    auto& searchField = *view.search;
    BindBrowserField(searchField, m_projectSearchQuery, "Search assets", false, [this, searchingNow](std::string_view text)
                     {
        m_searchWasSearching = searchingNow;
            m_sidebarFocused = false;
            m_pendingReveal.reset();
            m_projectTypeFilter = AssetBrowserItemType::All;
            if (!m_labelFilter.empty() || m_importLogFilter != 0)
            {
                ClearBrowserFilters();
                m_searchWasSearching = searchingNow;
            }
            m_projectSearchQuery = text;
            m_gridOffset = 0;
            m_searchApplyDeadline = BrowserSeconds() + 0.25; });
    searchField.SetIdentity(0x51c5ea7c4001f002ull);
    if (m_focusSearchRequested)
    {
        (void)searchField.BeginEdit(true);
        searchField.SetFocused(true);
        m_focusSearchRequested = false;
    }
    view.clearSearch->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                       {
                ClearBrowserFilters();
                RestoreBrowseLocationAfterSearchClear();
                m_gridOffset = 0;
                RebuildProjectAssetPresentation(BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::FilterChange)); });
    view.saveSearch->SetEnabled(searchingNow);
    view.saveSearch->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                      { RequestProjectBrowserTextDialog(ProjectBrowserTextDialogKind::CreateSavedSearch, "Save Search", ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, m_selectedProjectFolder), m_selectedProjectFolder, {}, "Saved Search"); });
    const auto rewriteSearchText = [this](const std::optional<AssetBrowserItemType>& newType,
        const std::optional<std::string>& newLabel) {
        auto parsed = ParseAssetSearchQuery(m_projectSearchQuery);
        if (newType.has_value())
        {
            parsed.types.clear();
            if (*newType != AssetBrowserItemType::All)
                parsed.types.push_back(*newType);
        }
        if (newLabel.has_value())
        {
            parsed.labels.clear();
            if (!newLabel->empty())
                parsed.labels.push_back(*newLabel);
        }
        m_projectSearchQuery = BuildAssetSearchQueryText(parsed);
        m_sidebarFocused = false;
        m_searchApplyDeadline = 0.0;
        RefreshParsedSearch();
        m_gridOffset = 0;
        RebuildProjectAssetPresentation(BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::FilterChange));
    };
    view.typeFilter->AddEventListener(UI::UIEventType::Click, [this, rewriteSearchText, width, height](UI::UIEvent& event)
                                      {
                m_breadcrumbMenu.Clear();
                for (const auto type : AssetBrowserItemTypeFilterOptions())
                {
                    m_breadcrumbMenu.AddItem(AssetBrowserItemTypeDisplayLabel(type), [this, rewriteSearchText, type]
                                             {
                            m_projectTypeFilter = type;
                            rewriteSearchText(type, std::nullopt); },
                                             type == m_effectiveTypeFilter);
                }
        m_breadcrumbMenu.ShowAt(BrowserMenuAnchor(event), {0.0f, 0.0f, width, height}); });
    view.labelFilter->AddEventListener(UI::UIEventType::Click, [this, rewriteSearchText, width, height](UI::UIEvent& event)
                                       {
        std::vector<std::string> labelNames;
        const auto& labelSourceItems = m_unfilteredCurrentFolderItems.empty()
            ? m_currentFolderItems
            : m_unfilteredCurrentFolderItems;
        for (const auto& item : labelSourceItems)
            for (const auto& label : item.labels)
                if (std::find(labelNames.begin(), labelNames.end(), label) == labelNames.end())
                    labelNames.push_back(label);
        std::sort(labelNames.begin(), labelNames.end());
                m_breadcrumbMenu.Clear();
                m_breadcrumbMenu.AddItem("All Labels", [this, rewriteSearchText]
                                         {
                        m_labelFilter.clear();
                        EDITOR_CONTEXT(projectSettings).Set("asset_browser_label_filter", m_labelFilter);
                        EDITOR_CONTEXT(projectSettings).Rewrite();
                        rewriteSearchText(std::nullopt, std::string{}); },
                                         m_effectiveLabels.empty());
                for (const auto& name : labelNames)
                {
                    m_breadcrumbMenu.AddItem(name, [this, rewriteSearchText, name]
                                             {
                            m_labelFilter = name;
                            EDITOR_CONTEXT(projectSettings).Set("asset_browser_label_filter", m_labelFilter);
                            EDITOR_CONTEXT(projectSettings).Rewrite();
                            rewriteSearchText(std::nullopt, name); },
                                             std::find(m_effectiveLabels.begin(), m_effectiveLabels.end(), name) != m_effectiveLabels.end());
                }
        m_breadcrumbMenu.ShowAt(BrowserMenuAnchor(event), {0.0f, 0.0f, width, height}); });

    if (view.breadcrumbs->IsVisibleInHierarchy() && m_currentBreadcrumb.empty())
    {
        auto path = std::make_unique<UI::Label>("folder-path");
        path->SetText(m_selectedProjectFolder);
        path->AddClass("ab-fill");
        view.breadcrumbs->AddChild(std::move(path));
    }
    else if (view.breadcrumbs->IsVisibleInHierarchy())
    {
        const auto& padding = view.breadcrumbs->GetLayout().paddingEdges;
        const float breadcrumbWidth = (std::max)(0.0f, view.breadcrumbs->GetLayoutRect().width - padding.x - padding.z);
        const auto crumb = [&](std::string id, const std::string& text, float textWidth, bool current = false) -> UI::Button&
        {
            auto control = std::make_unique<UI::Button>(std::move(id));
            control->AddClass("ab-crumb");
            control->SetTooltip(text);
            UI::UILayoutParams layout;
            layout.size.x = textWidth;
            layout.flexShrink = 1;
            layout.clipChildren = true;
            control->SetLayout(layout);
            auto caption = std::make_unique<UI::Label>(control->GetName() + "/label");
            caption->SetInteractive(false);
            caption->AddClass("ab-crumb-label");
            if (current)
                caption->AddClass("ab-row-heading");
            caption->SetText(text);
            control->AddChild(std::move(caption));
            return static_cast<UI::Button&>(view.breadcrumbs->AddChild(std::move(control)));
        };
        const auto bodyPixelSize = static_cast<uint16_t>(view.breadcrumbs->GetStyle().fontSize);
        constexpr float separatorWidth = 13.0f;
        constexpr float ellipsisWidth = 22.0f;
        std::vector<float> crumbWidths;
        crumbWidths.reserve(m_currentBreadcrumb.size());
        float totalWidth = 0.0f;
        for (const auto& segment : m_currentBreadcrumb)
        {
            const float measured = UI::MeasureTextWidth(segment.displayName, bodyPixelSize);
            crumbWidths.push_back((std::max)(20.0f, std::ceil(measured) + 8.0f));
            totalWidth += crumbWidths.back() + separatorWidth;
        }

        const auto showChildrenMenu = [this, width, height](const std::string& path, NLS::Maths::Vector2 point) {
            const std::function<const AssetBrowserFolderNode*(const AssetBrowserFolderNode&, const std::string&)> findNode =
                [&findNode](const AssetBrowserFolderNode& node, const std::string& targetPath)
                    -> const AssetBrowserFolderNode* {
                if (node.projectRelativePath == targetPath)
                    return &node;
                for (const auto& child : node.children)
                    if (const auto* found = findNode(child, targetPath))
                        return found;
                return nullptr;
            };
            const auto* node = findNode(m_projectFolderTree, path);
            if (node == nullptr || node->children.empty())
                return;
            m_breadcrumbMenu.Clear();
            for (const auto& child : node->children)
            {
                const auto childPath = child.projectRelativePath;
                m_breadcrumbMenu.AddItem(child.displayName, [this, childPath] {
                    m_gridOffset = 0;
                    m_contextItem.reset();
                    SelectProjectFolder(childPath);
                });
            }
            m_breadcrumbMenu.ShowAt(point, NLS::Maths::Rect{0.0f, 0.0f, width, height});
        };

        size_t firstVisible = 0;
        bool collapsed = false;
        if (totalWidth > breadcrumbWidth && m_currentBreadcrumb.size() > 2u)
        {
            collapsed = true;
            // Reserve the current directory before fitting ancestors into the remaining space.
            firstVisible = m_currentBreadcrumb.size() - 1u;
            float tailWidth = crumbWidths.front() + ellipsisWidth + crumbWidths.back() + 3.0f * separatorWidth;
            while (firstVisible > 2u)
            {
                const float nextWidth = crumbWidths[firstVisible - 1u] + separatorWidth;
                if (tailWidth + nextWidth > breadcrumbWidth)
                    break;
                tailWidth += nextWidth;
                --firstVisible;
            }
        }

        const auto drawSeparator = [&](size_t segmentIndex) {
            auto separatorPanelPtr = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                "breadcrumb-sep-area/" + std::to_string(segmentIndex));
            separatorPanelPtr->AddClass("ab-separator");
            separatorPanelPtr->SetInteractive(true);
            auto& separatorPanel = *separatorPanelPtr;
            std::unique_ptr<UI::UIElement> arrow;
            if (EDITOR_CONTEXT(editorResources))
            {
                arrow = EDITOR_CONTEXT(editorResources)->GetIconPainter().MakeIconElement("breadcrumb-sep/" + std::to_string(segmentIndex), GlyphCaretRight, {separatorWidth, separatorWidth}, IconState::Normal);
            }
            if (!arrow)
                arrow = std::make_unique<UI::DisclosureArrow>(
                    "breadcrumb-sep/" + std::to_string(segmentIndex), UI::DisclosureArrowDirection::Right);
            arrow->AddClass("editor-disclosure-arrow");
            arrow->AddClass("ab-small-icon");
            separatorPanel.AddChild(std::move(arrow));
            const auto segmentPath = m_currentBreadcrumb[segmentIndex].projectRelativePath;
            separatorPanel.AddEventListener(UI::UIEventType::PointerUp, [this, segmentPath, showChildrenMenu](UI::UIEvent& event) {
                showChildrenMenu(segmentPath, event.position);
                event.StopPropagation();
            });
            view.breadcrumbs->AddChild(std::move(separatorPanelPtr));
        };
        const auto drawSegment = [&](size_t segmentIndex) {
            const auto& segment = m_currentBreadcrumb[segmentIndex];
            auto& crumbButton = crumb("breadcrumb/" + segment.projectRelativePath, segment.displayName, crumbWidths[segmentIndex], segment.projectRelativePath == m_selectedProjectFolder);
            crumbButton.AddEventListener(UI::UIEventType::Click, [this, path = segment.projectRelativePath](UI::UIEvent&)
                                         {
                    m_gridOffset = 0;
                    m_contextItem.reset();
                    SelectProjectFolder(path); });
            if (segmentIndex + 1u == m_currentBreadcrumb.size())
                crumbButton.AddClass("editor-breadcrumb-current");
        };

        const size_t visibleEnd = m_currentBreadcrumb.size();
        const auto drawTrailingSeparator = [&]() {
            if (visibleEnd == 0u)
                return;
            const auto& lastSegment = m_currentBreadcrumb[visibleEnd - 1u];
            const std::function<const AssetBrowserFolderNode*(const AssetBrowserFolderNode&, const std::string&)> findNode =
                [&findNode](const AssetBrowserFolderNode& node, const std::string& targetPath)
                    -> const AssetBrowserFolderNode* {
                if (node.projectRelativePath == targetPath)
                    return &node;
                for (const auto& child : node.children)
                    if (const auto* found = findNode(child, targetPath))
                        return found;
                return nullptr;
            };
            const auto* lastNode = findNode(m_projectFolderTree, lastSegment.projectRelativePath);
            if (lastNode != nullptr && !lastNode->children.empty())
                drawSeparator(visibleEnd - 1u);
        };
        if (!collapsed)
        {
            for (size_t i = 0; i < visibleEnd; ++i)
            {
                drawSegment(i);
                if (i + 1u < visibleEnd)
                    drawSeparator(i);
            }
            drawTrailingSeparator();
        }
        else
        {
            drawSegment(0);
            drawSeparator(0);
            auto& overflow = crumb("breadcrumb-overflow", "...", ellipsisWidth);
            overflow.AddEventListener(UI::UIEventType::Click, [this, width, height, firstVisible](UI::UIEvent& event)
                                      {
                    m_breadcrumbMenu.Clear();
                    for (size_t i = 1; i < firstVisible; ++i)
                    {
                        const auto& hidden = m_currentBreadcrumb[i];
                        m_breadcrumbMenu.AddItem(hidden.displayName, [this, path = hidden.projectRelativePath] {
                            m_gridOffset = 0;
                            m_contextItem.reset();
                            SelectProjectFolder(path);
                        });
                    }
                m_breadcrumbMenu.ShowAt(BrowserMenuAnchor(event), {0.0f, 0.0f, width, height}); });
            drawSeparator(firstVisible - 1u);
            for (size_t i = firstVisible; i < visibleEnd; ++i)
            {
                drawSegment(i);
                if (i + 1u < visibleEnd)
                    drawSeparator(i);
            }
            drawTrailingSeparator();
        }
    }
    if (searchingNow)
    {
        const auto applyScope = [this](AssetBrowserSearchScope scope)
        {
            if (m_effectiveSearchScope == scope && m_searchScope == scope)
                return;
            auto parsed = ParseAssetSearchQuery(m_projectSearchQuery);
            if (parsed.scope)
            {
                parsed.scope.reset();
                m_projectSearchQuery = BuildAssetSearchQueryText(parsed);
            }
            m_searchApplyDeadline = 0.0;
            m_searchScope = scope;
            EDITOR_CONTEXT(projectSettings).Set("asset_browser_search_scope", static_cast<int>(m_searchScope));
            EDITOR_CONTEXT(projectSettings).Rewrite();
            m_gridOffset = 0;
            RebuildProjectAssetPresentation(BuildAssetBrowserRefreshPlan(AssetBrowserRefreshReason::FilterChange));
        };
        constexpr std::array scopes{AssetBrowserSearchScope::All, AssetBrowserSearchScope::Packages, AssetBrowserSearchScope::AllAssets, AssetBrowserSearchScope::CurrentFolder};
        UI::DropdownOptions scopeOptions;
        for (size_t i = 0; i < scopes.size(); ++i)
        {
            auto& choice = *view.scopeButtons[i];
            const auto scope = scopes[i];
            const bool selected = m_effectiveSearchScope == scope;
            ApplyPanelControl(choice, selected);
            choice.AddEventListener(UI::UIEventType::Click, [applyScope, scope](UI::UIEvent&)
                                    { applyScope(scope); });
            scopeOptions.items.push_back(choice.GetText());
            if (selected)
                scopeOptions.selected = static_cast<int32_t>(i);
        }
        scopeOptions.visibleRowCount = static_cast<int32_t>(scopes.size());
        (void)view.scopeDropdown->Synchronize(scopeOptions);
        view.scopeDropdown->AddEventListener(UI::UIEventType::ValueChanged, [applyScope, scopes](UI::UIEvent& event)
                                             {
            const auto selected = static_cast<const UI::Dropdown&>(*event.target).GetSelected();
            if (selected >= 0 && static_cast<size_t>(selected) < scopes.size())
                applyScope(scopes[static_cast<size_t>(selected)]); });
    }
    if (editingName)
    {
        BindBrowserField(*view.name, m_projectBrowserTextDialog.buffer.data(), m_projectBrowserTextDialog.title, true, [this](std::string_view text)
                         {
                auto& destination = m_projectBrowserTextDialog.buffer;
                destination.fill(0);
                std::copy_n(text.begin(), (std::min)(text.size(), destination.size() - 1u), destination.begin()); });
        view.acceptName->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                          {
            if (CommitProjectBrowserTextDialog())
                m_projectBrowserTextDialog = {}; });
        view.cancelName->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                          {
            CancelInlineRenameProjectItem();
            m_projectBrowserTextDialog = {}; });
    }
    grid->AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent& event)
                           {
        if (event.target != event.currentTarget)
            return;
            if (m_projectBrowserInlineRename.active)
                (void)CommitInlineRenameProjectItem();
            m_pendingReveal.reset();
            m_revealSelectedItem = false;
            m_sidebarFocused = false;
            PublishBrowserSelection({});
            m_selectedProjectItem.reset();
            m_selectionAnchor.reset();
            CloseContextMenu(); });
    grid->AddEventListener(UI::UIEventType::ContextMenu, [this](UI::UIEvent& event)
                           {
            OpenBackgroundContextMenu({event.position.x, event.position.y});
            event.StopPropagation(); });
    const float tileWidth = gridLayout.cellWidth;
    const float tileHeight = gridLayout.cellHeight;
    const float gridPitchY = gridLayout.RowPitch();
    const size_t columns = gridLayout.columns;
    const size_t rows = gridLayout.rows;
    const UI::UIScrollRange scrollRange{gridLayout.contentHeight, gridHeight};
    const float maximum = scrollRange.Maximum();
    m_gridOffset = gridLayout.ReflowOffset(m_gridLayout, m_gridOffset, m_projectDisplayItems.size());
    m_gridLayout = gridLayout;
    m_gridViewportHeight = gridHeight;
    m_gridOffset = scrollRange.Clamp(m_gridOffset);
    if (m_revealSelectedItem && m_selectedProjectItem && gridHeight > 0.0f && !m_currentFolderItemsRefresh && !m_pendingCurrentFolderItemsRefresh)
    {
        const auto selected = std::find_if(m_projectDisplayItems.begin(), m_projectDisplayItems.end(), [&](const auto& entry)
                                           { return AssetBrowserItemMatchesActionIdentity(entry.item, *m_selectedProjectItem); });
        if (selected != m_projectDisplayItems.end())
        {
            const auto index = static_cast<size_t>(selected - m_projectDisplayItems.begin());
            m_gridOffset = gridLayout.Reveal(index, m_gridOffset, gridHeight);
        }
        m_revealSelectedItem = false;
    }
    grid->AddEventListener(UI::UIEventType::Scroll, [this, scrollRange, saveThumbnailSize](UI::UIEvent& event)
                           {
        if ((event.modifiers & (UI::UIInputModifierControl | UI::UIInputModifierSuper)) != 0u && event.wheel != 0.0f &&
            (m_twoColumnLayout || HasActiveSearch()))
        {
            const float nextSize = StepAssetBrowserThumbnailSize(m_thumbnailSize, event.wheel < 0.0f);
            if (nextSize != m_thumbnailSize)
            {
                m_thumbnailSize = nextSize;
                saveThumbnailSize();
            }
        }
        else
        {
            const auto next = scrollRange.Advance(m_gridOffset, event.wheel, 45.0f);
            if (next == m_gridOffset)
                return;
            m_gridOffset = next;
        }
        m_assetBrowserInteractiveUntil = BrowserSeconds() + kAssetBrowserScrollIdleDelaySeconds;
        event.StopPropagation(); });
    std::vector<AssetBrowserItem> visible;
    std::vector<AssetBrowserItem> prefetch;
    const auto visibleRows = UI::UIVisibleRows::Calculate(rows, gridPitchY, m_gridOffset - gridLayout.margin, gridHeight);
    const auto first = visibleRows.first;
    const auto limit = visibleRows.end;
    if (!listMode && gridHeight > 0.0f && first < limit)
    {
        const auto addAdjacentRow = [&](size_t rowIndex)
        {
            if (rowIndex >= rows)
                return;
            const size_t end = (std::min)(m_projectDisplayItems.size(), (rowIndex + 1u) * columns);
            for (size_t index = rowIndex * columns; index < end; ++index)
                prefetch.push_back(m_projectDisplayItems[index].item);
        };
        addAdjacentRow(limit);
        if (first > 0u)
            addAdjacentRow(first - 1u);
    }
    if (!listMode && !searchingNow)
    {
        for (size_t rowIndex = first; rowIndex < limit; ++rowIndex)
        {
            const auto segments = ResolveAssetBrowserGridRowGroupSegments(m_projectDisplayItems, rowIndex * columns, columns);
            for (const auto& segment : segments)
                view.AddSubAssetStrip(gridLayout, segment, m_gridOffset, *styles);
        }
    }

    for (size_t y = first; y < limit; ++y)
    {
        for (size_t x = 0; x < columns && y * columns + x < m_projectDisplayItems.size(); ++x)
        {
            const auto& display = m_projectDisplayItems[y * columns + x];
            const auto& item = display.item;
            const size_t itemIndex = y * columns + x;
            const std::string id = item.projectRelativePath + "#" + item.subAssetKey;
            const bool selected = IsProjectGridItemSelected(item);
            const float listIconX = display.subAsset ? 30.0f : 18.0f;
            const float listLabelX = listIconX + treeRow + 2.0f;
            const bool singleTreeList = !m_twoColumnLayout && !searchingNow && listMode;
            float treeIndent = 0.0f;
            if (singleTreeList)
            {
                const auto countSegments = [](const std::string& path) {
                    size_t segments = 0;
                    for (const char c : NormalizeProjectBrowserPath(path))
                        if (c == '/')
                            ++segments;
                    return segments;
                };
                const auto itemPath = item.kind == AssetBrowserItemKind::GeneratedSubAsset &&
                        !item.sourceAssetPath.empty()
                    ? item.sourceAssetPath
                    : item.projectRelativePath;
                const auto depth = static_cast<int>(countSegments(itemPath)) -
                    static_cast<int>(countSegments(m_selectedProjectFolder)) - 1;
                treeIndent = static_cast<float>((std::max)(0, depth)) * 14.0f;
            }
            const auto cellRect = AssetBrowserGridLayoutCellRect(
                gridLayout, y * columns + x, m_gridOffset);
            const float xPos = cellRect.min.x;
            const float yPos = cellRect.min.y;
            auto cardPanelPtr = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "asset/" + id);
            place(*cardPanelPtr, xPos, yPos, tileWidth, tileHeight);
            if (!listMode)
            {
                auto cardLayout = cardPanelPtr->GetLayout();
                cardLayout.clipChildren = false;
                cardPanelPtr->SetLayout(cardLayout);
            }
            cardPanelPtr->SetInteractive(true);
            const bool dropTarget = item.kind == AssetBrowserItemKind::Folder &&
                ((m_assetBrowserDragging && item.projectRelativePath == m_dropTargetFolderPath) ||
                    item.projectRelativePath == m_externalSceneObjectDropFolder);
            if (listMode)
                styleRow(*cardPanelPtr, selected, IsFocused() && !m_sidebarFocused, dropTarget);
            else
                ApplyPanelRow(*cardPanelPtr, false, dropTarget);
            auto& card = *cardPanelPtr;
            const bool onStrip = display.subAsset && !searchingNow && !listMode;
            const float previewInset = onStrip ? 8.0f : 0.0f;
            const float previewSize = displaySize - 2.0f * previewInset;
            const float previewRadius = onStrip ? std::round(5.0f * previewSize / kMaxThumbnailSize) : 0.0f;
            if (selected && !listMode)
            {
                auto highlight = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "preview-selection/" + id);
                highlight->AddClass("ab-preview-selected");
                highlight->SetInteractive(false);
                highlight->SetCornerRadius(previewRadius);
                place(*highlight, previewInset, previewInset, previewSize, previewSize);
                card.AddChild(std::move(highlight));
            }
            float subAssetPreviewAlpha = 1.0f;
            {
                std::string fadeKey;
                if (display.subAsset && !listMode)
                {
                    fadeKey = item.sourceAssetPath.empty() ? item.projectRelativePath : item.sourceAssetPath;
                    const auto fadeFound = m_groupFadeStart.find(fadeKey);
                    if (fadeFound != m_groupFadeStart.end())
                    {
                        size_t siblingBegin = itemIndex;
                        while (siblingBegin > 0u && m_projectDisplayItems[siblingBegin - 1u].subAsset && m_projectDisplayItems[siblingBegin - 1u].groupId == display.groupId)
                        {
                            --siblingBegin;
                        }
                        size_t siblingEnd = itemIndex + 1u;
                        while (siblingEnd < m_projectDisplayItems.size() && m_projectDisplayItems[siblingEnd].subAsset && m_projectDisplayItems[siblingEnd].groupId == display.groupId)
                        {
                            ++siblingEnd;
                        }
                        const size_t siblingCount = siblingEnd - siblingBegin;
                        const double firstToLastDuration = (std::min)(0.5, siblingCount * 0.03);
                        const double stagger = siblingCount > 1u ? firstToLastDuration / static_cast<double>(siblingCount - 1u) : 0.0;
                        const double age = BrowserSeconds() - fadeFound->second;
                        const double itemAge = age - stagger * static_cast<double>(itemIndex - siblingBegin);
                        subAssetPreviewAlpha = static_cast<float>((std::clamp)(itemAge / 0.3, 0.0, 1.0));
                    }
                }
                else if (singleTreeList)
                {
                    const auto normalizedPath = NormalizeProjectBrowserPath(item.projectRelativePath);
                    const auto slash = normalizedPath.rfind('/');
                    if (slash != std::string::npos)
                        fadeKey = normalizedPath.substr(0, slash);
                }
                if (!display.subAsset && !fadeKey.empty())
                {
                    const auto fadeFound = m_groupFadeStart.find(fadeKey);
                    if (fadeFound != m_groupFadeStart.end())
                    {
                        const double age = BrowserSeconds() - fadeFound->second;
                        if (age < 0.18)
                            card.SetOpacity(static_cast<float>((std::max)(0.0, age) / 0.18));
                    }
                }
            }
            if (!m_pingedProjectPath.empty() &&
                BrowserSeconds() < m_pingHighlightExpiresAt &&
                ProjectBrowserSelectionPathForItem(item) == m_pingedProjectPath)
            {
                const double remain = m_pingHighlightExpiresAt - BrowserSeconds();
                const float pulse = 0.35f + 0.4f * (0.5f + 0.5f *
                    static_cast<float>(std::sin(BrowserSeconds() * 18.0)));
                auto outline = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                    "ping-flash/" + id);
                outline->SetInteractive(false);
                UI::UIStyle outlineStyle = outline->GetStyle();
                outlineStyle.backgroundColor = {0.0f, 0.0f, 0.0f, 0.0f};
                outlineStyle.borderWidth = 2.0f;
                outlineStyle.borderColor = {0.4f, 0.65f, 1.0f,
                    pulse * static_cast<float>((std::min)(1.0, remain * 2.0))};
                outline->SetStyle(outlineStyle);
                place(*outline, -2.0f, -2.0f, tileWidth + 4.0f, tileHeight + 4.0f);
                card.AddChild(std::move(outline));
            }
            grid->AddChild(std::move(cardPanelPtr));
            card.SetTooltip(item.displayName);
            if (item.kind == AssetBrowserItemKind::Folder && card.GetIdentity() != 0u)
                m_folderDropTargets[card.GetIdentity()] = item.projectRelativePath;
            card.AddEventListener(UI::UIEventType::ContextMenu, [this, item](UI::UIEvent& event) {
                SelectProjectGridItem(item);
                OpenItemContextMenu(item, {event.position.x, event.position.y}, false);
                event.StopPropagation();
            });
            // Drag-to-folder, following Hierarchy's press/move/release pattern:
            // capture on press, begin past the shared 6px threshold, and resolve the drop
            // folder from the release point. The same press also seeds the
            // editor-wide cross-panel drag (see the PointerDown handler).
            card.AddEventListener(UI::UIEventType::PointerDown, [this, item, display](UI::UIEvent& event) {
                m_sidebarFocused = false;
                // Cross-panel drag candidate: the editor broker feeds the pointer
                // every frame and routes hover/drop to SceneView and Hierarchy.
                // Generated sub-assets may start a global drag (to the scene or
                // hierarchy) even though they cannot be moved between folders.
                if (m_assetDragStarter)
                {
                    std::vector<NLS::Editor::EditorAssetDragPayload> payloads;
                    if (auto payload = NLS::Editor::MakeAssetBrowserItemDragPayload(item, nullptr))
                        payloads.push_back(*payload);
                    const auto& selection = EditorSelectionService::Get().GetSelection();
                    if (!payloads.empty() && selection.targets.size() > 1u && IsProjectGridItemSelected(item))
                    {
                        std::unordered_set<std::string> selectedPaths;
                        for (const auto& target : selection.targets)
                            if (!target.IsObjectTarget())
                                selectedPaths.insert(target.resourcePath);
                        for (const auto& candidateDisplay : m_projectDisplayItems)
                        {
                            const auto& candidate = candidateDisplay.item;
                            if (BuildAssetBrowserActionIdentity(candidate) == BuildAssetBrowserActionIdentity(item))
                                continue;
                            if (!selectedPaths.contains(ProjectBrowserSelectionPathForItem(candidate)))
                                continue;
                            if (auto payload = NLS::Editor::MakeAssetBrowserItemDragPayload(candidate, nullptr))
                                payloads.push_back(*payload);
                        }
                    }
                    if (!payloads.empty())
                        m_assetDragStarter(payloads);
                }
                if (item.kind == AssetBrowserItemKind::GeneratedSubAsset)
                    return;
                m_pressedDragItem = item;
                m_dragSourceItems.clear();
                m_dropTargetFolderPath.clear();
                m_assetBrowserDragging = false;
                m_dragCopyMode = false;
                m_pressPosition = {event.position.x, event.position.y};
                event.requestPointerCapture = true;
            });
            card.AddEventListener(UI::UIEventType::PointerMove, [this, item](UI::UIEvent& event) {
                if (!m_pressedDragItem ||
                    BuildAssetBrowserActionIdentity(item) != BuildAssetBrowserActionIdentity(*m_pressedDragItem))
                    return;
                if (!m_assetBrowserDragging)
                {
                    const float dx = event.position.x - m_pressPosition.x;
                    const float dy = event.position.y - m_pressPosition.y;
                    if (dx * dx + dy * dy <= 36.0f)
                        return;
                    m_assetBrowserDragging = true;
                    m_dragSourceItems.clear();
                    m_dragSourceItems.push_back(item);
                    // Dragging a member of a multi-selection carries the whole selection.
                    const auto& selection = EditorSelectionService::Get().GetSelection();
                    if (selection.targets.size() > 1u && IsProjectGridItemSelected(item))
                    {
                        std::unordered_set<std::string> selectedPaths;
                        for (const auto& target : selection.targets)
                            if (!target.IsObjectTarget())
                                selectedPaths.insert(target.resourcePath);
                        for (const auto& display : m_projectDisplayItems)
                        {
                            const auto& candidate = display.item;
                            if (candidate.kind == AssetBrowserItemKind::GeneratedSubAsset)
                                continue;
                            if (BuildAssetBrowserActionIdentity(candidate) == BuildAssetBrowserActionIdentity(item))
                                continue;
                            if (selectedPaths.contains(ProjectBrowserSelectionPathForItem(candidate)))
                                m_dragSourceItems.push_back(candidate);
                        }
                    }
                }
                UpdateFolderDragTarget(event);
                event.StopPropagation();
            });
            card.AddEventListener(UI::UIEventType::PointerUp, [this, item, id, tileHeight, listMode, treeIndent, singleTreeList, listLabelX, gridLabelHeight](UI::UIEvent& event)
                                  {
                const bool wasDragging = m_assetBrowserDragging && !m_dragSourceItems.empty() &&
                    BuildAssetBrowserActionIdentity(item) == BuildAssetBrowserActionIdentity(m_dragSourceItems.front());
                if (wasDragging)
                {
                    UpdateFolderDragTarget(event);
                    m_contextItem.reset();
                    if (!m_dropTargetFolderPath.empty())
                    {
                        const auto target = ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, m_dropTargetFolderPath);
                        for (const auto& source : m_dragSourceItems)
                        {
                            if (m_dragCopyMode)
                            {
                                CopyProjectBrowserItemToFolder(source, target);
                                continue;
                            }
                            const auto path = source.absolutePath.lexically_normal();
                            const auto destination = target / path.filename();
                            if (source.kind == AssetBrowserItemKind::SourceAsset && source.type == AssetBrowserItemType::Prefab)
                            {
                                RenameProjectFileThroughUndo(path, destination, source.projectRelativePath);
                                continue;
                            }
                            m_folderMoves.push({path, destination, source.projectRelativePath});
                        }
                    }
                    event.PreventDefault();
                    event.StopPropagation();
                }
                else if (BrowserSeconds() - m_lastContextMenuAt >= 0.3)
                {
                    // Click activation (the card is a plain panel, so selection,
                    // double-click open and slow-second-click rename live here).
                    const auto bounds = BrowserPanelBounds(*event.currentTarget);
                    const float localX = event.position.x - bounds.x;
                    const float localY = event.position.y - bounds.y;
                    const bool inside = localX >= 0.0f && localX < bounds.width &&
                        localY >= 0.0f && localY < bounds.height;
                    if (inside)
                    {
                        if (m_projectBrowserInlineRename.active &&
                            !(item.projectRelativePath == m_projectBrowserInlineRename.sourceProjectRelativePath &&
                                item.kind == m_projectBrowserInlineRename.kind))
                            (void)CommitInlineRenameProjectItem();
                        // Clicks on the active rename field belong to the field.
                        if (m_projectBrowserInlineRename.active &&
                            item.projectRelativePath == m_projectBrowserInlineRename.sourceProjectRelativePath &&
                            item.kind == m_projectBrowserInlineRename.kind)
                            return;
                        m_contextSavedSearchIndex = -1;
                        PrioritizeAssetBrowserUiFeedback();
                        const double now = BrowserSeconds();
                        const bool activate = event.clickCount == 2u && m_lastActivatedItem == id;
                        const bool slowSecondClick = m_lastActivatedItem == id && event.clickCount == 1u && now - m_lastActivatedAt < 2.0;
                        m_lastActivatedItem = id;
                        m_lastActivatedAt = now;
                        bool renamed = false;
                        if (slowSecondClick && IsProjectGridItemSelected(item))
                        {
                            const bool onLabel = listMode ? (localX >= listLabelX + treeIndent) : (localY >= tileHeight - gridLabelHeight);
                            if (onLabel)
                            {
                                BeginInlineRenameProjectItem(item);
                                renamed = true;
                            }
                        }
                        if (!renamed)
                        {
                            SelectProjectGridItem(item, event.modifiers);
                            if (activate && singleTreeList && item.kind == AssetBrowserItemKind::Folder)
                            {
                                SetProjectFolderExpanded(item.projectRelativePath,
                                    !m_expandedProjectFolders.contains(item.projectRelativePath));
                            }
                            else if (activate)
                            {
                                OpenProjectGridItem(item);
                            }
                        }
                    }
                }
                m_pressedDragItem.reset();
                m_dragSourceItems.clear();
                m_dropTargetFolderPath.clear();
                m_assetBrowserDragging = false;
                m_dragCopyMode = false; });
            card.AddEventListener(UI::UIEventType::PointerCancel, [this](UI::UIEvent&)
                                  {
                m_pressedDragItem.reset();
                m_dragSourceItems.clear();
                m_dropTargetFolderPath.clear();
                m_assetBrowserDragging = false;
                m_dragCopyMode = false; });
            const bool preferIcon = listMode && EDITOR_CONTEXT(editorResources) && !ResolveAssetBrowserDisplayFallbackIconId(item.type, {}, item.sourceAssetPath).empty();
            const float previewTop = yPos + previewInset;
            const bool previewVisible = listMode || (previewTop < gridHeight && previewTop + previewSize > 0.0f);
            if (!preferIcon)
                (previewVisible ? visible : prefetch).push_back(item);
            const auto key = BuildAssetBrowserThumbnailItemKey(item, AssetBrowserThumbnailRequestSize(m_thumbnailSize));
            const auto result = preferIcon || !previewVisible ? m_thumbnailResultsByItemKey.end() : m_thumbnailResultsByItemKey.find(key);
            ThumbnailTextureHandle texture{};
            std::string_view fallbackIcon;
            if (result != m_thumbnailResultsByItemKey.end())
            {
                const auto& data = result->second;
                fallbackIcon = data.fallbackIcon;
                if (data.cacheEntry && data.gpuTexture.IsValid() && m_assetThumbnailPool)
                {
                    m_assetThumbnailPool->Publish(data.cacheEntry->cacheKey, data.gpuTextureGeneration, data.gpuTexture);
                    const auto gpu = m_assetThumbnailPool->Resolve(data.cacheEntry->cacheKey, data.gpuTextureGeneration, m_thumbnailTextureFrameSerial);
                    if (gpu.IsReady())
                    {
                        texture.textureHandle = gpu.textureId;
                        texture.width = gpu.width;
                        texture.height = gpu.height;
                    }
                }
                if (!texture.textureHandle && !data.imagePath.empty())
                    texture = ResolveCachedThumbnailTextureHandle(data.imagePath, true, CachedThumbnailTextureColorSpace(data));
            }
            const auto unpackTexture = [](const ThumbnailTextureHandle& handle)
            {
                if (!handle.textureHandle)
                    return std::optional<UI::UiTextureId>{};
                return UI::UnpackUiTextureId(static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(handle.textureHandle)));
            };
            auto textureId = unpackTexture(texture);
            const bool hasPreview = textureId && textureId->IsValid();
            if (!preferIcon && previewVisible)
                RecordGridThumbnailDraw(item, result == m_thumbnailResultsByItemKey.end() ? nullptr : &result->second, hasPreview, m_thumbnailTextureFrameSerial);
            if (previewVisible && !hasPreview && m_projectAssetDatabaseSnapshot && item.type == AssetBrowserItemType::Texture)
            {
                if (auto source = ResolveAssetFileIconSource(item, *m_projectAssetDatabaseSnapshot))
                {
                    const auto fileKey = source->CacheKey();
                    m_visibleFileIcons.try_emplace(fileKey, std::move(*source));
                    texture = ResolveCachedThumbnailTextureHandle(fileKey, true, NLS::Render::TextureColorSpace::Linear);
                    textureId = unpackTexture(texture);
                }
            }
            const bool displayPreview = textureId && textureId->IsValid();
            const bool isRenameTarget = m_projectBrowserInlineRename.active &&
                item.projectRelativePath == m_projectBrowserInlineRename.sourceProjectRelativePath &&
                item.kind == m_projectBrowserInlineRename.kind;
            const auto placeRenameField = [&](float fieldX, float fieldY, float fieldW, float fieldH) {
                auto field = std::make_unique<UI::TextField>("rename-field");
                UI::TextFieldOptions fieldOptions;
                fieldOptions.filter.maxLengthBytes = 255;
                fieldOptions.filter.allowedCharacters = FILENAMES_CHARS;
                fieldOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
                const std::string currentText(m_projectBrowserInlineRename.buffer.data());
                field->Synchronize(currentText, fieldOptions);
                ApplyPanelSearchField(*field);
                field->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
                    const auto text = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
                    auto& buffer = m_projectBrowserInlineRename.buffer;
                    buffer.fill(0);
                    std::copy_n(text.begin(), (std::min)(text.size(), buffer.size() - 1u), buffer.begin());
                });
                place(*field, fieldX, fieldY, fieldW, fieldH);
                auto* fieldPtr = field.get();
                card.AddChild(std::move(field));
                if (m_projectBrowserInlineRename.focusRequested)
                {
                    (void)fieldPtr->BeginEdit(true);
                    fieldPtr->SetFocused(true);
                    m_projectBrowserInlineRename.focusRequested = false;
                }
            };
            GridThumbnailSlot slot{key, id, itemIndex, displaySize, previewInset, previewRadius, subAssetPreviewAlpha, gridFontSize, selected, onStrip};
            if (listMode)
            {
                const float left = listLabelX + treeIndent;
                const float labelWidth = (std::max)(0.0f, tileWidth - left - (m_vcsStatus.empty() ? gap : 26.0f));
                if (isRenameTarget)
                    placeRenameField(left, 0.0f, labelWidth, tileHeight);
                else
                    rowLabel(card, "name/" + id, item.displayName, left, labelWidth);
            }
            else
            {
                const float labelY = displaySize;
                if (isRenameTarget)
                {
                    placeRenameField(0.0f, labelY, tileWidth, gridLabelHeight);
                }
                else
                {
                    slot.AddLabel(card, item, gridLayout, IsFocused() && !m_sidebarFocused, displayPreview);
                    if (previewVisible)
                        m_gridThumbnailSlots.push_back(slot);
                }
            }
            if (singleTreeList && item.kind == AssetBrowserItemKind::Folder)
            {
                auto folderDisclosePtr = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "folder-disclose/" + id);
                place(*folderDisclosePtr, treeIndent, 0.0f, treeRow, treeRow);
                folderDisclosePtr->SetInteractive(true);
                auto& folderDisclose = *folderDisclosePtr;
                card.AddChild(std::move(folderDisclosePtr));
                const bool folderExpanded = m_expandedProjectFolders.contains(item.projectRelativePath);
                addRowArrow(folderDisclose, "folder-disclose-arrow/" + id, folderExpanded);
                folderDisclose.AddEventListener(UI::UIEventType::PointerUp, [this, item](UI::UIEvent&) {
                    SetProjectFolderExpanded(item.projectRelativePath,
                        !m_expandedProjectFolders.contains(item.projectRelativePath));
                });
            }
            if (ShouldShowAssetBrowserSubAssetDisclosure(display))
            {
                auto disclosePanelPtr = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "disclose/" + id);
                // Grid foldout sits at the cell's right-center; list foldout stays at the left.
                const float discloseFraction = tileHeight / kMaxThumbnailSize;
                const float discloseButtonW = discloseFraction < 0.5f ? 14.0f : discloseFraction < 0.75f ? 21.0f :
                                                                                                           28.0f;
                const float discloseButtonH = discloseFraction < 0.5f ? 16.0f : discloseFraction < 0.75f ? 24.0f :
                                                                                                           32.0f;
                if (listMode)
                    place(*disclosePanelPtr, treeIndent, 0.0f, treeRow, treeRow);
                else
                    place(*disclosePanelPtr,
                        xPos + tileWidth - discloseButtonW * 0.5f,
                        yPos + (tileHeight - gridLabelHeight) * 0.5f - discloseButtonW * 0.5f,
                        discloseButtonW, discloseButtonH);
                disclosePanelPtr->SetInteractive(true);
                auto& disclosePanel = *disclosePanelPtr;
                // Grid foldouts protrude past the card's right edge; parent them to the grid so
                // card clipping cannot cut them.
                if (listMode)
                    card.AddChild(std::move(disclosePanelPtr));
                else
                    grid->AddChild(std::move(disclosePanelPtr));
                if (listMode)
                {
                    addRowArrow(disclosePanel, "disclose-arrow/" + id, display.expanded);
                }
                else
                {
                    const float buttonDiameter = discloseButtonW * 0.75f;
                    auto badge = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                                                                 "disclose-background/" + id);
                    badge->AddClass("ab-subasset-disclosure-background");
                    place(*badge,
                          (discloseButtonW - buttonDiameter) * 0.5f,
                          (discloseButtonW - buttonDiameter) * 0.5f,
                          buttonDiameter,
                          buttonDiameter);
                    auto& button = disclosePanel.AddChild(std::move(badge));
                    auto arrow = std::make_unique<UI::DisclosureArrow>("disclose-arrow/" + id,
                                                                       display.expanded ? UI::DisclosureArrowDirection::Left : UI::DisclosureArrowDirection::Right);
                    arrow->AddClass("ab-subasset-disclosure-arrow");
                    const float arrowSize = buttonDiameter * 0.65f;
                    place(*arrow, (buttonDiameter - arrowSize) * 0.5f, (buttonDiameter - arrowSize) * 0.5f, arrowSize, arrowSize);
                    button.AddChild(std::move(arrow));
                    styles->Apply(button);
                }
                disclosePanel.AddEventListener(UI::UIEventType::PointerUp, [this, item](UI::UIEvent&) {
                    const auto key = item.sourceAssetPath.empty() ? item.projectRelativePath : item.sourceAssetPath;
                    SetSubAssetParentExpanded(item, !m_expandedProjectAssetItems.contains(key));
                });
                disclosePanel.AddEventListener(UI::UIEventType::ContextMenu, [this, item](UI::UIEvent& event) {
                    SelectProjectGridItem(item);
                    OpenItemContextMenu(item, {event.position.x, event.position.y}, false);
                    event.StopPropagation();
                });
            }
            if (!m_vcsStatus.empty())
            {
                const auto vcsPath = item.kind == AssetBrowserItemKind::GeneratedSubAsset &&
                        !item.sourceAssetPath.empty()
                    ? item.sourceAssetPath
                    : item.projectRelativePath;
                const auto vcsFound = m_vcsStatus.find(NormalizeProjectBrowserPath(vcsPath));
                if (vcsFound != m_vcsStatus.end())
                {
                    const auto badge = NLS::Editor::AssetBrowserVcsBadge(vcsFound->second);
                    if (!badge.empty())
                    {
                        auto badgeLabel = std::make_unique<UI::Label>("vcs-badge/" + id);
                        badgeLabel->SetText(badge);
                        if (badge == "M")
                            badgeLabel->SetBackgroundColor({0.85f, 0.55f, 0.15f, 0.9f});
                        else if (badge == "A" || badge == "?")
                            badgeLabel->SetBackgroundColor({0.3f, 0.7f, 0.3f, 0.9f});
                        else if (badge == "D")
                            badgeLabel->SetBackgroundColor({0.8f, 0.25f, 0.2f, 0.9f});
                        else if (badge == "R")
                            badgeLabel->SetBackgroundColor({0.35f, 0.55f, 0.9f, 0.9f});
                        else
                            badgeLabel->SetBackgroundColor({0.9f, 0.85f, 0.2f, 0.9f});
                        badgeLabel->SetCornerRadius(3.0f);
                        place(*badgeLabel,
                            listMode ? tileWidth - 24.0f : tileWidth - 22.0f,
                            2.0f, 18.0f, 14.0f);
                        card.AddChild(std::move(badgeLabel));
                    }
                }
            }
            if (!displayPreview)
            {
                if (EDITOR_CONTEXT(editorResources))
                {
                    std::string iconIdStore;
                    std::string_view iconId = ResolveAssetBrowserDisplayFallbackIconId(item.type, fallbackIcon, item.sourceAssetPath);
                    if (item.kind == AssetBrowserItemKind::Folder && !item.absolutePath.empty())
                    {
                        std::error_code folderError;
                        if (std::filesystem::is_empty(item.absolutePath, folderError) && !folderError)
                        {
                            iconIdStore = AssetIconResolver::Default().ResolveFolderIcon(true).value;
                            iconId = iconIdStore;
                        }
                    }
                    if (!iconId.empty())
                    {
                        if (auto icon = EDITOR_CONTEXT(editorResources)->GetIconPainter().MakeIconElement("type-icon/" + id, IconId{std::string(iconId)}, {previewSize, previewSize}, selected && !listMode ? IconState::Selected : IconState::Normal))
                        {
                            if (listMode)
                                place(*icon, listIconX + treeIndent, 0.0f, treeRow, treeRow);
                            else
                            {
                                place(*icon, previewInset, previewInset, previewSize, previewSize);
                            }
                            if (display.subAsset && !listMode)
                                icon->SetOpacity(subAssetPreviewAlpha);
                            card.AddChild(std::move(icon));
                        }
                    }
                }
                continue;
            }
            auto image = MakeThumbnailImage("preview/" + id, texture, selected && !listMode);
            if (!image)
                continue;
            if (listMode)
            {
                place(*image, listIconX + treeIndent, 0.0f, treeRow, treeRow);
                card.AddChild(std::move(image));
            }
            else
            {
                slot.AddImage(card, texture, std::move(image), hasPreview);
                if (previewVisible && !isRenameTarget)
                    m_gridThumbnailSlots.back().hasBoundPreview = hasPreview;
            }
        }
    }
    if (m_projectDisplayItems.empty())
    {
        const std::string emptyText = searchingNow
            ? "No assets match \"" + m_projectSearchQuery + "\""
            : (m_twoColumnLayout ? "This folder is empty" : std::string{});
        if (!emptyText.empty())
            label(*grid, "empty", emptyText, gap, gap, contentWidth - 2 * gap);
    }
    for (const auto& [fileKey, _] : previousFileIcons)
        ReleaseUnusedFileIcon(fileKey);
    SetVisibleThumbnailItems(std::move(visible), std::move(prefetch));
    ObserveVisibleThumbnailFrame();
    if (maximum > 0.0f && gridHeight > 0.0f)
    {
        auto* scrollbar = view.scrollbar;
        scrollbar->SetDirection(UI::UISliderDirection::Vertical);
        scrollbar->SetPageSize(gridHeight / (gridHeight + maximum));
        scrollbar->SetFieldValue(m_gridOffset / maximum);
        scrollbar->OnValueChanged = [this, maximum](float value) {
            m_gridOffset = value * maximum;
            m_assetBrowserInteractiveUntil = BrowserSeconds() + kAssetBrowserScrollIdleDelaySeconds;
        };
    }
    if (m_assetBrowserDragging && !m_dragSourceItems.empty())
    {
        std::string dragLabel = m_dragCopyMode
            ? "Copy " + m_dragSourceItems.front().displayName
            : m_dragSourceItems.front().displayName;
        if (m_dragSourceItems.size() > 1u)
            dragLabel += " (+" + std::to_string(m_dragSourceItems.size() - 1u) + " more)";
        label(*root, "drag-preview", dragLabel,
            m_dragPosition.x + 12.0f, m_dragPosition.y + 12.0f, 220.0f);
    }
    if (m_contextMenuKind != ContextMenuKind::None && !m_contextMenuHosted && !m_contextMenuControl->IsOpen())
        BuildOpenContextMenu({}, {width, height});
    if (m_contextMenuKind != ContextMenuKind::None && !m_contextMenuHosted && m_contextMenuControl->IsOpen())
    {
        auto element = std::make_unique<UI::GenericMenuElement>(*m_contextMenuControl, "asset-browser-context-menu");
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Overlay;
        element->SetLayout(layout);
        element->Tick();
        element->SetClosedHandler([this] { CloseContextMenu(); });
        root->AddChild(std::move(element));
    }
    if (m_breadcrumbMenu.IsOpen())
    {
        auto element = std::make_unique<UI::GenericMenuElement>(m_breadcrumbMenu, "asset-browser-breadcrumb-menu");
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Overlay;
        element->SetLayout(layout);
        element->Tick();
        element->SetClosedHandler([this] { m_breadcrumbMenu.Clear(); });
        root->AddChild(std::move(element));
    }
    return std::move(view.root);
}

void AssetBrowser::LoadSavedSearchesFromSettings()
{
    m_savedSearches.clear();
    const auto stored = EDITOR_CONTEXT(projectSettings).GetOrDefault<std::string>("asset_browser_saved_searches", "");
    std::string entry;
    const auto flushEntry = [this](const std::string& text)
    {
        std::vector<std::string> parts;
        std::string current;
        for (const char c : text + "|")
        {
            if (c == '|')
            {
                parts.push_back(current);
                current.clear();
            }
            else
                current += c;
        }
        if (parts.size() < 4 || parts[0].empty())
            return;
        SavedSearchFilter saved;
        saved.name = parts[0];
        saved.folder = NormalizeProjectBrowserPath(parts[1]);
        saved.query = parts[2];
        int typeIndex = 0;
        try
        {
            typeIndex = std::stoi(parts[3]);
        }
        catch (...)
        {
            return;
        }
        if (typeIndex < 0 || static_cast<size_t>(typeIndex) >= kAssetBrowserItemTypeCount)
            return;
        saved.type = static_cast<AssetBrowserItemType>(typeIndex);
        if (parts.size() > 4)
        {
            try
            {
                saved.thumbnailSize = std::stof(parts[4]);
            }
            catch (...)
            {
            }
        }
        if (parts.size() > 5)
        {
            try
            {
                saved.searchScope = RestoreAssetBrowserSearchScope(std::stoi(parts[5]));
            }
            catch (...)
            {
            }
        }
        if (parts.size() > 6 && !parts[6].empty())
            saved.id = parts[6];
        if (saved.id.empty())
            saved.id = Guid::New().ToString();
        m_savedSearches.push_back(std::move(saved));
    };
    for (const char c : stored + ";")
    {
        if (c == ';')
        {
            if (!entry.empty())
                flushEntry(entry);
            entry.clear();
        }
        else
            entry += c;
    }
}

void AssetBrowser::SaveSavedSearchesToSettings()
{
    const auto sanitizeField = [](std::string value)
    {
        for (char& c : value)
            if (c == ';' || c == '|')
                c = ' ';
        return value;
    };
    std::string joined;
    for (const auto& saved : m_savedSearches)
    {
        if (!joined.empty())
            joined += ";";
        joined += sanitizeField(saved.name) + "|" + sanitizeField(saved.folder) + "|" + sanitizeField(saved.query) + "|" + std::to_string(static_cast<int>(saved.type)) + "|" + std::to_string(static_cast<int>(saved.thumbnailSize)) + "|" + std::to_string(static_cast<int>(saved.searchScope)) + "|" + sanitizeField(saved.id.empty() ? Guid::New().ToString() : saved.id);
    }
    EDITOR_CONTEXT(projectSettings).Set("asset_browser_saved_searches", joined);
    EDITOR_CONTEXT(projectSettings).Rewrite();
}

void AssetBrowser::RequestProjectBrowserTextDialog(
	const ProjectBrowserTextDialogKind kind,
	std::string title,
	const std::filesystem::path& targetAbsoluteFolder,
	std::string targetProjectRelativeFolder,
	const std::filesystem::path& sourceAbsolutePath,
	std::string defaultName)
{
	CloseContextMenu();
	m_projectBrowserTextDialog = {};
	m_projectBrowserTextDialog.kind = kind;
	m_projectBrowserTextDialog.title = std::move(title);
	m_projectBrowserTextDialog.targetAbsoluteFolder = targetAbsoluteFolder.lexically_normal();
	m_projectBrowserTextDialog.targetProjectRelativeFolder = NormalizeProjectBrowserPath(std::move(targetProjectRelativeFolder));
	m_projectBrowserTextDialog.sourceAbsolutePath = sourceAbsolutePath.lexically_normal();
	m_projectBrowserTextDialog.requestOpen = true;
	defaultName = SanitizeAssetBrowserName(std::move(defaultName));
	const auto copyCount = (std::min)(
		defaultName.size(),
		m_projectBrowserTextDialog.buffer.size() - 1u);
	std::copy_n(defaultName.data(), copyCount, m_projectBrowserTextDialog.buffer.data());
}

bool AssetBrowser::CommitProjectBrowserTextDialog()
{
	const auto kind = m_projectBrowserTextDialog.kind;
	auto name = SanitizeAssetBrowserName(m_projectBrowserTextDialog.buffer.data());
	if (name.empty())
		return false;

	auto createdOrChangedProjectPath = std::filesystem::path {};
	auto targetFolder = m_projectBrowserTextDialog.targetAbsoluteFolder.lexically_normal();
	if (targetFolder.empty())
		targetFolder = (ProjectRootFromAssetsFolder(m_projectAssetFolder) / m_selectedProjectFolder).lexically_normal();

	auto makeScriptIdentifier = [](std::string value)
	{
		value.erase(
			std::remove_if(
				value.begin(),
				value.end(),
				[](const unsigned char character)
				{
					return !((character >= 'A' && character <= 'Z') ||
						(character >= 'a' && character <= 'z') ||
						(character >= '0' && character <= '9') ||
						character == '_');
				}),
			value.end());
		if (value.empty())
			value = "NewScript";
		if (value.front() >= '0' && value.front() <= '9')
			value.insert(value.begin(), '_');
		return value;
	};
	auto buildUniqueScriptPath = [&](const std::string& extension)
	{
		const auto scriptName = makeScriptIdentifier(name);
		size_t suffix = 0u;
		for (;; ++suffix)
		{
			const auto candidateName = suffix == 0u
				? scriptName
				: scriptName + "_" + std::to_string(suffix);
			const auto candidate = (targetFolder / (candidateName + extension)).lexically_normal();
			if (!NLS::Core::FilesystemQuery::Exists(candidate).value)
				return candidate;
		}
	};
	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
	auto createTextAsset = [&](const std::filesystem::path& finalPath,
		const std::string& contents,
		const std::string_view label)
	{
		const auto projectRelativePath = EditorAssetPathFromAbsolutePath(m_projectAssetFolder, finalPath.string());
		if (projectRoot.empty() || projectRelativePath.empty())
			return false;
		if (!ExecuteAssetBrowserUndoCommand(
				NLS::Editor::MakeCreateFileCommand(
					projectRoot,
					finalPath,
					contents,
					projectRelativePath.generic_string(),
					std::string(label)),
				"creation"))
		{
			return false;
		}
		createdOrChangedProjectPath = projectRelativePath;
		return true;
	};
	std::optional<std::filesystem::path> createdUIDocumentPath;
	std::optional<std::filesystem::path> createdParticleSystemPath;
	auto createUIDocument = [&]
	{
		const auto finalPath = BuildUniqueAssetPath(targetFolder, name, ".nxml");
		if (!createTextAsset(
				finalPath,
				NLS::Editor::UIDocumentDesignerModel::CreateDocumentSource(name),
				"Create UI Document"))
		{
			return false;
		}
		createdUIDocumentPath = finalPath;
		return true;
	};
	switch (kind)
	{
	case ProjectBrowserTextDialogKind::RenameFolder:
	{
		const auto source = m_projectBrowserTextDialog.sourceAbsolutePath.lexically_normal();
		const auto destination = (source.parent_path() / name).lexically_normal();
		if (source == destination || NLS::Core::FilesystemQuery::Exists(destination).value)
			return false;
		if (!RenameProjectFileThroughUndo(source, destination, source.generic_string()))
			return false;
		createdOrChangedProjectPath = EditorAssetFolderFromAbsolutePath(m_projectAssetFolder, destination.string());
		break;
	}
	case ProjectBrowserTextDialogKind::RenameFile:
	{
		const auto source = m_projectBrowserTextDialog.sourceAbsolutePath.lexically_normal();
		const auto destination = (source.parent_path() / (name + source.extension().string())).lexically_normal();
		if (source == destination || NLS::Core::FilesystemQuery::Exists(destination).value)
			return false;
		if (!RenameProjectFileThroughUndo(source, destination, source.generic_string()))
			return false;
		createdOrChangedProjectPath = EditorAssetPathFromAbsolutePath(m_projectAssetFolder, destination.string());
		break;
	}
	case ProjectBrowserTextDialogKind::CreateFolder:
	{
		const auto finalPath = BuildUniqueAssetPath(targetFolder, name, "");
		const auto projectRelativePath = EditorAssetFolderFromAbsolutePath(m_projectAssetFolder, finalPath.string());
		if (projectRoot.empty() || projectRelativePath.empty() ||
			!ExecuteAssetBrowserUndoCommand(
				NLS::Editor::MakeCreateDirectoryCommand(
					projectRoot,
					finalPath,
					projectRelativePath.generic_string(),
					"Create Folder"),
				"folder creation"))
		{
			return false;
		}
		createdOrChangedProjectPath = projectRelativePath;
		break;
	}
	case ProjectBrowserTextDialogKind::CreateScene:
	{
		const auto finalPath = BuildUniqueAssetPath(targetFolder, name, ".scene");
		Engine::Scene scene;
		const auto document = NLS::Engine::ObjectGraphSerializer::SerializeScene(scene);
		if (document.Validate().HasErrors() ||
			!createTextAsset(finalPath, NLS::Engine::ObjectGraphWriter::Write(document), "Create Scene"))
		{
			return false;
		}
		break;
	}
	case ProjectBrowserTextDialogKind::CreateCSharpScript:
	{
		const auto finalPath = buildUniqueScriptPath(".cs");
		const auto scriptName = makeScriptIdentifier(finalPath.stem().string());
		const auto contents = LoadScriptTemplate(
			m_editorAssetFolder,
			"CSharpBehaviour.cs.txt",
			scriptName);
		if (!contents.has_value())
		{
			NLS_LOG_ERROR("Failed to load C# script template from engine assets.");
			return false;
		}
		if (!createTextAsset(finalPath, *contents, "Create C# Script"))
			return false;
		break;
	}
	case ProjectBrowserTextDialogKind::CreateLuaScript:
	{
		const auto finalPath = buildUniqueScriptPath(".lua");
		const auto contents = LoadScriptTemplate(
			m_editorAssetFolder,
			"LuaBehaviour.lua.txt",
			finalPath.stem().string());
		if (!contents.has_value())
		{
			NLS_LOG_ERROR("Failed to load Lua script template from engine assets.");
			return false;
		}
		if (!createTextAsset(finalPath, *contents, "Create Lua Script"))
			return false;
		break;
	}
	case ProjectBrowserTextDialogKind::CreateUIDocument:
		if (!createUIDocument())
			return false;
		break;
	case ProjectBrowserTextDialogKind::CreateParticleSystem:
	{
		const auto finalPath = BuildUniqueAssetPath(targetFolder, name, ".vfx");
		const auto source = NLS::VFX::Serialize(*NLS::VFX::CreateSystem(name));
		if (!createTextAsset(finalPath, source, "Create Particle System"))
			return false;
		createdParticleSystemPath = finalPath;
		break;
	}
	case ProjectBrowserTextDialogKind::CreateStandardShader:
	case ProjectBrowserTextDialogKind::CreateStandardPBRShader:
	{
		const auto finalPath = BuildUniqueAssetPath(targetFolder, name, ".shader");
		const auto contents = ReadAssetTemplateContents(
			std::filesystem::path(EDITOR_CONTEXT(engineAssetsPath)) / "Shaders" / "ShaderLab" /
				"StandardPBR.shader");
		if (!contents.has_value())
		{
			NLS_LOG_ERROR("Failed to load the standard shader template from engine assets.");
			return false;
		}
		const auto label = kind == ProjectBrowserTextDialogKind::CreateStandardShader
			? "Create Standard Shader"
			: "Create Standard PBR Shader";
		if (!createTextAsset(finalPath, *contents, label))
			return false;
		break;
	}
	case ProjectBrowserTextDialogKind::CreateUnlitShader:
    case ProjectBrowserTextDialogKind::CreateMaterialGraph:
    case ProjectBrowserTextDialogKind::CreateMaterialFunction:
	{
		if(kind==ProjectBrowserTextDialogKind::CreateMaterialGraph || kind==ProjectBrowserTextDialogKind::CreateMaterialFunction)
        {
            const bool function=kind==ProjectBrowserTextDialogKind::CreateMaterialFunction;
            const auto finalPath=BuildUniqueAssetPath(targetFolder,name,function?".shaderfunc":".shadergraph");
            auto graph=NLS::MaterialCompiler::CreateDefaultMaterialGraph(name);
            if(function){graph.function=true;graph.functionOutputs={{1,"Result",NLS::MaterialCompiler::MaterialGraphType::Float4}};
                graph.nodes.front().operation="Constant";graph.nodes.front().value={0.8f,0.8f,0.8f,1};graph.parameters.clear();
                graph.outputs={{"Result",{graph.nodes.front().id,0}}};}
            if(!createTextAsset(finalPath,NLS::MaterialCompiler::SerializeMaterialGraph(graph),function?"Create Material Function":"Create Material Graph"))return false;
            break;
        }
		const auto finalPath = BuildUniqueAssetPath(targetFolder, name, ".shader");
		const auto contents = ReadAssetTemplateContents(
			std::filesystem::path(EDITOR_CONTEXT(engineAssetsPath)) / "Shaders" / "ShaderLab" /
				"UnlitColor.shader");
		if (!contents.has_value())
		{
			NLS_LOG_ERROR("Failed to load the unlit shader template from engine assets.");
			return false;
		}
		if (!createTextAsset(finalPath, *contents, "Create Unlit Shader"))
			return false;
		break;
	}
	case ProjectBrowserTextDialogKind::CreateUnlitTextureShader:
	{
		const auto finalPath = BuildUniqueAssetPath(targetFolder, name, ".shader");
		const auto contents = ReadAssetTemplateContents(
			std::filesystem::path(EDITOR_CONTEXT(engineAssetsPath)) / "Shaders" / "ShaderLab" /
				"UnlitTexture.shader");
		if (!contents.has_value())
		{
			NLS_LOG_ERROR("Failed to load the unlit texture shader template from engine assets.");
			return false;
		}
		if (!createTextAsset(finalPath, *contents, "Create Unlit Texture Shader"))
			return false;
		break;
	}
	case ProjectBrowserTextDialogKind::CreateEmptyMaterial:
	case ProjectBrowserTextDialogKind::CreateStandardMaterial:
	case ProjectBrowserTextDialogKind::CreateStandardPBRMaterial:
	case ProjectBrowserTextDialogKind::CreateUnlitMaterial:
	case ProjectBrowserTextDialogKind::CreateDefaultSurfaceMaterial:
    {
        const auto finalPath=BuildUniqueAssetPath(targetFolder,name,".mat");
        NLS::Render::MaterialAsset asset;
        asset.shader.path=kind==ProjectBrowserTextDialogKind::CreateUnlitMaterial
            ? "Assets/Engine/Shaders/ShaderLab/UnlitColor.shader"
            : NLS::Editor::kDefaultShaderLabMaterialShaderPath;
        asset.renderStateOverrides={{"surfaceMode","Opaque"},{"doubleSided","false"},{"depthWrite","true"}};
        if(!m_projectBrowserTextDialog.sourceAbsolutePath.empty())
        {
            const auto parentMeta=NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(m_projectBrowserTextDialog.sourceAbsolutePath));
            if(!parentMeta){NLS_LOG_ERROR("Cannot create a material instance without its parent metadata");return false;}
            const auto sourcePath=EditorAssetPathFromAbsolutePath(m_projectAssetFolder,m_projectBrowserTextDialog.sourceAbsolutePath.string()).generic_string();
            if(m_projectBrowserTextDialog.sourceAbsolutePath.extension()==".mat")
            {asset.shader={};asset.renderStateOverrides.clear();asset.parent={parentMeta->id.ToString(),
                m_projectBrowserTextDialog.sourceSubAssetKey.empty()?"material:main":m_projectBrowserTextDialog.sourceSubAssetKey,sourcePath};}
            else asset.shader={parentMeta->id.ToString(),{},sourcePath};
        }
        if (!ExecuteAssetBrowserUndoCommand(NLS::Editor::MakeCreateMaterialCommand(
            projectRoot,finalPath,asset),"material creation")) return false;
        createdOrChangedProjectPath=EditorAssetPathFromAbsolutePath(m_projectAssetFolder,finalPath.string());
        break;
    }
	case ProjectBrowserTextDialogKind::CreateLabel:
	{
		auto label = name;
		for (char& c : label)
			if (c == ' ' || c == '\t' || c == ';' || c == '|')
				c = '_';
		if (!label.empty() && !m_projectBrowserTextDialog.sourceAbsolutePath.empty())
		{
			AssetBrowserItem target;
			target.absolutePath = m_projectBrowserTextDialog.sourceAbsolutePath;
			(void)ModifyAssetLabel(target, label, true);
		}
		break;
	}
    case ProjectBrowserTextDialogKind::CreateSavedSearch:
    {
        SavedSearchFilter entry;
        entry.name = name;
        entry.folder = m_projectBrowserTextDialog.targetProjectRelativeFolder.empty() ? m_selectedProjectFolder : m_projectBrowserTextDialog.targetProjectRelativeFolder;
        entry.query = m_projectSearchQuery;
        entry.type = m_projectTypeFilter;
        entry.thumbnailSize = m_thumbnailSize;
        entry.searchScope = m_searchScope;
        entry.id = Guid::New().ToString();
        std::erase_if(m_savedSearches, [&entry](const SavedSearchFilter& saved)
                      { return saved.name == entry.name; });
        m_savedSearches.push_back(std::move(entry));
        SaveSavedSearchesToSettings();
        break;
    }
    case ProjectBrowserTextDialogKind::None:
    default:
        return false;
    }

    if (!createdOrChangedProjectPath.empty())
        ScheduleProjectAssetPreimportForPath(createdOrChangedProjectPath);
    RebuildProjectAssetPresentationAfterWorkflow();
    if (createdUIDocumentPath.has_value())
    {
        (void)OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::UiDocument, *createdUIDocumentPath);
    }
    if (createdParticleSystemPath.has_value())
    {
        (void)OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::Particle, *createdParticleSystemPath);
    }
    return true;
}

void AssetBrowser::BeginInlineRenameProjectItem(
	const NLS::Editor::AssetBrowserItem& item)
{
	const auto capabilities = NLS::Editor::BuildAssetBrowserWorkflowCapabilities(item);
	if (!capabilities.canRename || item.kind == NLS::Editor::AssetBrowserItemKind::GeneratedSubAsset ||
		!CanRenameProjectFileThroughUndo(item))
	{
		if (item.kind != NLS::Editor::AssetBrowserItemKind::GeneratedSubAsset)
		{
			NLS_LOG_WARNING(std::string("Asset rename was rejected: ") +
				kTransactionalReferenceSnapshotRequired);
		}
		return;
	}

	m_projectBrowserInlineRename = {};
	m_projectBrowserInlineRename.active = true;
	m_projectBrowserInlineRename.focusRequested = true;
    MarkContentDirty();
	m_projectBrowserInlineRename.kind = item.kind;
	m_projectBrowserInlineRename.sourceProjectRelativePath = item.projectRelativePath;
	m_projectBrowserInlineRename.sourceAbsolutePath = item.absolutePath.lexically_normal();
	m_projectBrowserInlineRename.targetAbsoluteFolder = item.absolutePath.parent_path().lexically_normal();
	m_projectBrowserInlineRename.targetProjectRelativeFolder = NormalizeProjectBrowserPath(m_selectedProjectFolder);
	auto defaultName = item.kind == NLS::Editor::AssetBrowserItemKind::Folder
		? item.absolutePath.filename().generic_string()
		: item.absolutePath.stem().generic_string();
	defaultName = SanitizeAssetBrowserName(std::move(defaultName));
	const auto copyCount = (std::min)(
		defaultName.size(),
		m_projectBrowserInlineRename.buffer.size() - 1u);
	std::copy_n(defaultName.data(), copyCount, m_projectBrowserInlineRename.buffer.data());
}

void AssetBrowser::CancelInlineRenameProjectItem()
{
	m_projectBrowserInlineRename = {};
}

bool AssetBrowser::CommitInlineRenameProjectItem()
{
	if (!m_projectBrowserInlineRename.active)
		return false;

	NLS::Editor::AssetBrowserItem item;
	item.projectRelativePath = m_projectBrowserInlineRename.sourceProjectRelativePath;
	item.absolutePath = m_projectBrowserInlineRename.sourceAbsolutePath;
	item.kind = m_projectBrowserInlineRename.kind;
	const bool renamed = RenameProjectItem(item, m_projectBrowserInlineRename.buffer.data());
	if (renamed)
		m_projectBrowserInlineRename = {};
	return renamed;
}

bool AssetBrowser::ModifyAssetLabel(
	const NLS::Editor::AssetBrowserItem& item, const std::string& label, const bool add)
{
	if (label.empty() || item.absolutePath.empty())
		return false;
	const auto metaPath = NLS::Core::GetAssetMetaPath(item.absolutePath);
	NLS::Core::AssetMeta meta;
	if (const auto loaded = NLS::Core::AssetMeta::Load(metaPath))
		meta = *loaded;
	else
		meta = NLS::Core::AssetMeta::CreateForAsset(item.absolutePath);

	std::vector<std::string> labels = NLS::Editor::ReadAssetBrowserLabels(meta.settings);
	const auto lower = [](std::string value) {
		for (char& c : value)
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return value;
	};
	const auto existing = std::find_if(labels.begin(), labels.end(), [&label, &lower](const std::string& value) {
		return lower(value) == lower(label);
	});
	if (add && existing == labels.end())
		labels.push_back(label);
	else if (!add && existing != labels.end())
		labels.erase(existing);

	meta.settings.erase(std::string(NLS::Editor::kAssetBrowserLegacyLabelsKey));
	if (labels.empty())
		meta.settings.erase(std::string(NLS::Editor::kAssetBrowserLabelsKey));
	else
		meta.settings[std::string(NLS::Editor::kAssetBrowserLabelsKey)] =
			NLS::Editor::JoinAssetBrowserLabels(labels);
	if (!meta.Save(metaPath))
	{
		NLS_LOG_WARNING("Could not save asset label for " + item.absolutePath.generic_string());
		return false;
	}
	RebuildProjectAssetPresentationAfterWorkflow();
	return true;
}

bool AssetBrowser::RenameProjectItem(
	const NLS::Editor::AssetBrowserItem& item,
	const std::string& newName)
{
	auto name = SanitizeAssetBrowserName(newName);
	if (name.empty() || item.absolutePath.empty())
		return false;

	const auto source = item.absolutePath.lexically_normal();
	const auto destination = item.kind == NLS::Editor::AssetBrowserItemKind::Folder
		? (source.parent_path() / name).lexically_normal()
		: (source.parent_path() / (name + source.extension().string())).lexically_normal();
	if (source == destination)
		return false;
	if (NLS::Core::FilesystemQuery::Exists(destination).value)
	{
		NLS::Dialogs::MessageBox message(
			"File already exists",
			"A file with that name already exists in this location.",
			NLS::Dialogs::MessageBox::EMessageType::ERROR,
			NLS::Dialogs::MessageBox::EButtonLayout::OK);
		return false;
	}
	if (!RenameProjectFileThroughUndo(
			source,
			destination,
			item.assetId.IsValid() ? item.assetId.ToString() : item.projectRelativePath))
	{
		return false;
	}
	const auto changedProjectPath = EditorAssetPathFromAbsolutePath(m_projectAssetFolder, destination.string());
	auto renamedItem = item;
	renamedItem.projectRelativePath = NormalizeProjectBrowserPath(changedProjectPath);
	renamedItem.sourceAssetPath = renamedItem.projectRelativePath;
	m_selectedProjectItem = NLS::Editor::BuildAssetBrowserActionIdentity(renamedItem);
	ScheduleProjectAssetPreimportForPath(changedProjectPath);
	RebuildProjectAssetPresentationAfterWorkflow();
	return true;
}

static UndoCommandPtr PrepareProjectRename(const std::filesystem::path& projectRoot,
                                           const std::filesystem::path& source,
                                           const std::filesystem::path& destination,
                                           std::string identifier)
{
    const bool folder = Core::FilesystemQuery::IsDirectory(source).value;
    if (!folder && Utils::PathParser::GetFileType(source.string()) == Utils::PathParser::EFileType::PREFAB)
        return MakeRenameCommand(projectRoot, source, destination, std::move(identifier));
    if (folder || RequiresTransactionalReferenceSnapshot(source))
        return MakeProjectAssetMutationCommand(projectRoot, source, destination, std::move(identifier), folder ? "Move Asset Folder" : "Rename Asset");
    return MakeRenameCommand(projectRoot, source, destination, std::move(identifier));
}

bool AssetBrowser::RenameProjectFileThroughUndo(
    const std::filesystem::path& sourcePath,
    const std::filesystem::path& destinationPath,
    std::string assetIdentifier)
{
    return ExecuteAssetBrowserUndoCommand(
        PrepareProjectRename(ProjectRootFromAssetsFolder(m_projectAssetFolder), sourcePath, destinationPath, std::move(assetIdentifier)),
        "rename");
}

void AssetBrowser::ClearProjectAssetClipboard()
{
	m_projectAssetClipboardPaths.clear();
	m_projectAssetClipboardCut = false;
}

void AssetBrowser::CopySelectedProjectItemToClipboard()
{
	if (!m_selectedProjectItem.has_value())
	{
		ClearProjectAssetClipboard();
		return;
	}

	const auto selected = std::find_if(
		m_currentFolderItems.begin(),
		m_currentFolderItems.end(),
		[this](const auto& item)
		{
			return m_selectedProjectItem.has_value() &&
				NLS::Editor::AssetBrowserItemMatchesActionIdentity(item, *m_selectedProjectItem);
		});
	if (selected == m_currentFolderItems.end())
	{
		ClearProjectAssetClipboard();
		return;
	}
	CopyProjectItemToClipboard(*selected);
}

void AssetBrowser::CopyProjectItemToClipboard(const NLS::Editor::AssetBrowserItem& item)
{
	ClearProjectAssetClipboard();
	if (item.kind == NLS::Editor::AssetBrowserItemKind::GeneratedSubAsset)
		return;

	const auto capabilities = NLS::Editor::BuildAssetBrowserWorkflowCapabilities(item);
	if (!capabilities.canDuplicate)
		return;

	const auto source = item.absolutePath.lexically_normal();
	if (source.empty() || !NLS::Core::FilesystemQuery::Exists(source).value)
		return;

	m_projectAssetClipboardPaths.push_back(source);
	m_projectAssetClipboardCut = false;
	EDITOR_CONTEXT(window)->SetClipboardText(source.string());
}

bool AssetBrowser::DuplicateProjectItem(
	const NLS::Editor::AssetBrowserItem& item)
{
	const auto capabilities = NLS::Editor::BuildAssetBrowserWorkflowCapabilities(item);
	if (!capabilities.canDuplicate || item.absolutePath.empty())
		return false;

	const auto source = item.absolutePath.lexically_normal();
	if (!NLS::Core::FilesystemQuery::Exists(source).value)
		return false;

	const auto destination = BuildUniqueAssetPath(
		source.parent_path(),
		NLS::Core::FilesystemQuery::IsDirectory(source).value ? source.filename().string() : source.stem().string(),
		NLS::Core::FilesystemQuery::IsDirectory(source).value ? "" : source.extension().string());
	bool copied = false;
	if (NLS::Core::FilesystemQuery::IsDirectory(source).value)
	{
		std::error_code error;
		if (!std::filesystem::is_empty(source, error) || error)
		{
			NLS_LOG_WARNING(std::string("Folder duplication was rejected: ") +
				kTransactionalReferenceSnapshotRequired);
			return false;
		}
		const auto destinationProjectPath =
			EditorAssetFolderFromAbsolutePath(m_projectAssetFolder, destination.string());
		copied = !destinationProjectPath.empty() && ExecuteAssetBrowserUndoCommand(
			NLS::Editor::MakeCreateDirectoryCommand(
				ProjectRootFromAssetsFolder(m_projectAssetFolder),
				destination,
				destinationProjectPath.generic_string(),
				"Duplicate Folder"),
			"folder duplication");
	}
	else if (NLS::Core::FilesystemQuery::IsRegularFile(source).value)
	{
		copied = ExecuteAssetBrowserUndoCommand(
			NLS::Editor::MakeDuplicateCommand(
				ProjectRootFromAssetsFolder(m_projectAssetFolder),
				source,
				destination,
				item.assetId.IsValid() ? item.assetId.ToString() : item.projectRelativePath),
			"duplication");
	}
	if (!copied)
		return false;

	ScheduleProjectAssetPreimportForPath(EditorAssetPathFromAbsolutePath(m_projectAssetFolder, destination.string()));
	RebuildProjectAssetPresentationAfterWorkflow();
	return true;
}

bool AssetBrowser::ImportExternalFilesIntoCurrentFolder(
	const std::vector<std::filesystem::path>& sourcePaths)
{
	return ImportExternalFilesIntoFolder(sourcePaths,
		ProjectBrowserAbsolutePathForResourcePath(m_projectAssetFolder, m_selectedProjectFolder));
}

void AssetBrowser::ImportNewAssetsIntoFolder(const std::filesystem::path& destinationFolder)
{
	NLS::Dialogs::OpenFileDialog dialog("Import New Asset", destinationFolder.generic_string(), {"All Files", "*"}, true);
	std::vector<std::filesystem::path> sourcePaths;
	for (const auto& path : dialog.Result())
	{
		if (!path.empty())
			sourcePaths.emplace_back(path);
	}
	if (!sourcePaths.empty())
		(void)ImportExternalFilesIntoFolder(sourcePaths, destinationFolder);
}

bool AssetBrowser::ImportExternalFilesIntoFolder(
    const std::vector<std::filesystem::path>& sourcePaths,
    const std::filesystem::path& destinationFolderInput)
{
    if (sourcePaths.empty())
        return false;

    const auto destinationFolder = destinationFolderInput.lexically_normal();
    const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
    if (destinationFolder.empty() || projectRoot.empty() || !NLS::Core::FilesystemQuery::IsDirectory(destinationFolder).value)
        return false;

    bool queued = false;
    bool changed = false;
    for (const auto& rawSource : sourcePaths)
    {
        auto source = rawSource.lexically_normal();
        if (source.empty() || !NLS::Core::FilesystemQuery::Exists(source).value)
            continue;

        const bool isDirectory = NLS::Core::FilesystemQuery::IsDirectory(source).value;
        const bool isFile = NLS::Core::FilesystemQuery::IsRegularFile(source).value;
        if (!isDirectory && !isFile)
            continue;

        if (isDirectory)
        {
            if (source.filename().empty())
                source = source.parent_path();
            if (source.filename().empty() || IsPhysicalPathInsideEditorAssetRoot(source, projectRoot / "Assets"))
                continue;
            m_folderMoves.push({source, destinationFolder, source.filename().string(), true});
            queued = true;
            continue;
        }
        const auto destination = BuildUniqueAssetPath(
            destinationFolder,
            source.stem().string(),
            source.extension().string());
        if (!ExecuteAssetBrowserUndoCommand(
                NLS::Editor::MakeDuplicateCommand(
                    projectRoot,
                    source,
                    destination,
                    source.generic_string()),
                "import"))
            continue;

        ScheduleProjectAssetPreimportForPath(EditorAssetPathFromAbsolutePath(m_projectAssetFolder, destination.string()));
        changed = true;
    }

    if (changed)
        RebuildProjectAssetPresentationAfterWorkflow();
    return changed || queued;
}

bool AssetBrowser::PasteClipboardIntoCurrentFolder()
{
    std::vector<std::filesystem::path> paths = m_projectAssetClipboardPaths;

#ifdef _WIN32
	if (paths.empty())
		paths = ReadWindowsClipboardFilePaths();
#endif

	if (paths.empty())
		return false;
	return ImportExternalFilesIntoCurrentFolder(paths);
}

bool AssetBrowser::DeleteProjectItem(
	const NLS::Editor::AssetBrowserItem& item)
{
	const double now = BrowserSeconds();
	if (m_projectDeleteActionAwaitingRelease || now < m_projectDeleteActionSuppressedUntil)
		return false;

	const auto capabilities = NLS::Editor::BuildAssetBrowserWorkflowCapabilities(item);
	if (!capabilities.canDelete || item.kind == NLS::Editor::AssetBrowserItemKind::GeneratedSubAsset)
		return false;
	const bool canDeleteThroughUndo = CanDeleteProjectFileThroughUndo(item);
	if (!canDeleteThroughUndo)
	{
		NLS_LOG_WARNING(std::string("Asset deletion was rejected: ") +
			kTransactionalReferenceSnapshotRequired);
		return false;
	}

	m_projectDeleteActionAwaitingRelease = true;
	m_projectDeleteActionSuppressedUntil = now + 0.20;

	using namespace NLS::Dialogs;
	MessageBox message(
		"Delete file",
		"Deleting this asset can be reverted with Undo. Delete \"" + item.absolutePath.string() + "\"?",
		MessageBox::EMessageType::WARNING,
		MessageBox::EButtonLayout::YES_NO);
	if (message.GetUserAction() != MessageBox::EUserAction::YES)
		return false;

	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
	std::vector<std::filesystem::path> thumbnailPathsToRelease;
	std::optional<NLS::Editor::AssetThumbnailRequest> deletedThumbnailRequest;
	if (item.assetId.IsValid())
	{
		auto requestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
        requestContext.assetDatabaseSnapshot = m_projectAssetDatabaseSnapshot;
        requestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
		deletedThumbnailRequest = NLS::Editor::BuildAssetThumbnailRequestForItem(
			projectRoot,
			item,
			AssetBrowserThumbnailRequestSize(m_thumbnailSize),
			requestContext);
		if (deletedThumbnailRequest.has_value())
		{
			if (const auto presentation = NLS::Editor::ReadAssetThumbnailPresentationIndex(
					*deletedThumbnailRequest);
				presentation.has_value())
			{
				if (presentation->current.has_value())
					thumbnailPathsToRelease.push_back(presentation->current->imagePath);
				if (presentation->previous.has_value())
					thumbnailPathsToRelease.push_back(presentation->previous->imagePath);
			}
			if (const auto currentEntry = NLS::Editor::ResolveAssetThumbnailCacheEntry(
					*deletedThumbnailRequest);
				currentEntry.has_value())
			{
				thumbnailPathsToRelease.push_back(currentEntry->imagePath);
			}
		}
	}

	const bool needsReferenceSnapshot = NLS::Core::FilesystemQuery::IsDirectory(item.absolutePath).value ||
		RequiresTransactionalReferenceSnapshot(item.absolutePath);
	const bool deleted = ExecuteAssetBrowserUndoCommand(
		needsReferenceSnapshot
			? NLS::Editor::MakeProjectAssetMutationCommand(
				projectRoot,
				item.absolutePath,
				{},
				item.assetId.IsValid() ? item.assetId.ToString() : item.projectRelativePath,
				NLS::Core::FilesystemQuery::IsDirectory(item.absolutePath).value ? "Delete Asset Folder" : "Delete Asset")
			: NLS::Editor::MakeDeleteCommand(
				projectRoot,
				item.absolutePath,
				item.assetId.IsValid() ? item.assetId.ToString() : item.projectRelativePath),
		"deletion");
	if (!deleted)
		return false;
	if (deletedThumbnailRequest.has_value())
	{
		m_thumbnailService.InvalidateThumbnail(*deletedThumbnailRequest);
		(void)NLS::Editor::RemoveAssetThumbnailCachesForSourcePath(
			projectRoot,
			m_thumbnailFeatureConfig.cacheRoot,
			item.sourceAssetPath.empty() ? item.projectRelativePath : item.sourceAssetPath,
			false);
	}
	for (const auto& path : thumbnailPathsToRelease)
	{
		if (!path.empty())
			ReleaseCachedThumbnailTexture(path.lexically_normal().generic_string());
	}

	if (m_selectedProjectItem.has_value() &&
		NLS::Editor::AssetBrowserItemMatchesActionIdentity(item, *m_selectedProjectItem))
	{
		m_selectedProjectItem.reset();
	}
	if (m_projectBrowserInlineRename.sourceProjectRelativePath == item.projectRelativePath)
		CancelInlineRenameProjectItem();
	ScheduleProjectAssetPreimportForPath(item.projectRelativePath);
	RebuildProjectAssetPresentationAfterWorkflow();
	return true;
}

void AssetBrowser::HandleProjectAssetBrowserDroppedFiles(const std::vector<std::string>& paths)
{
	if (paths.empty())
		return;

	std::vector<std::filesystem::path> sourcePaths;
	sourcePaths.reserve(paths.size());
	for (const auto& path : paths)
	{
		if (!path.empty())
			sourcePaths.emplace_back(path);
	}

	if (!sourcePaths.empty())
		(void)ImportExternalFilesIntoCurrentFolder(sourcePaths);
}

bool AssetBrowser::ExecuteCommand(const std::string& id, const std::string& targetPath)
{
    if (id == "copy") { CopySelectedProjectItemToClipboard(); return true; }
    if (id == "paste") return PasteClipboardIntoCurrentFolder();
    const auto selected = std::find_if(m_currentFolderItems.begin(), m_currentFolderItems.end(), [this, &targetPath](const auto& item)
    { return targetPath.empty() ? (m_selectedProjectItem && NLS::Editor::AssetBrowserItemMatchesActionIdentity(item, *m_selectedProjectItem)) : item.absolutePath.generic_string() == targetPath; });
    if (selected == m_currentFolderItems.end()) return false;
    if (id == "rename") { BeginInlineRenameProjectItem(*selected); return true; }
    if (id == "duplicate") return DuplicateProjectItem(*selected);
    if (id == "delete") return DeleteProjectItem(*selected);
    return false;
}

AssetBrowser::ThumbnailTextureHandle AssetBrowser::ResolvePublishedThumbnail(const std::string& normalizedPath) const
{
    const auto separator = normalizedPath.rfind('#');
    if (separator == std::string::npos || m_assetThumbnailsByCacheKey.empty())
        return {};
    const auto found = m_assetThumbnailsByCacheKey.find(normalizedPath.substr(separator + 1u));
    if (found == m_assetThumbnailsByCacheKey.end())
        return {};
    const auto gpu = found->second.Resolve(m_thumbnailTextureFrameSerial);
    if (!gpu.IsReady())
        return {};
    ThumbnailTextureHandle handle;
    handle.textureHandle = gpu.textureId;
    handle.width = gpu.width;
    handle.height = gpu.height;
    return handle;
}

AssetBrowser::ThumbnailTextureHandle AssetBrowser::ResolveCachedThumbnailTextureHandle(
	const std::filesystem::path& imagePath,
	const bool queueIfMissing,
	const NLS::Render::TextureColorSpace colorSpace)
{
	if (imagePath.empty())
		return {};

    const auto normalizedPath = imagePath.lexically_normal().generic_string();
    if (auto published = ResolvePublishedThumbnail(normalizedPath); published.textureHandle)
        return published;

	if (const auto found = m_thumbnailTexturesByPath.find(normalizedPath); found != m_thumbnailTexturesByPath.end())
	{
		m_thumbnailTexturesUsedThisFrame.insert(normalizedPath);
        if (!found->second.atlas)
            m_thumbnailTextureLru.splice(m_thumbnailTextureLru.end(), m_thumbnailTextureLru, found->second.lruPosition);
        if (found->second.atlas)
        {
            m_thumbnailAtlas.Touch(normalizedPath, m_thumbnailTextureFrameSerial);
            if (const auto page = m_thumbnailAtlasPagesByKey.find(found->second.atlasPageKey);
                page != m_thumbnailAtlasPagesByKey.end() &&
                page->second.textureId != nullptr &&
                page->second.pageGeneration == found->second.atlasPageGeneration)
            {
                ThumbnailTextureHandle handle;
                handle.textureHandle = page->second.textureId;
                handle.width = found->second.width;
                handle.height = found->second.height;
                handle.source = ThumbnailTextureSource::Atlas;
                handle.uv = found->second.uv;
                handle.pageGeneration = page->second.pageGeneration;
                return handle;
            }
			ReleaseCachedThumbnailTexture(normalizedPath);
			return {};
        }
        if (found->second.textureView != nullptr && found->second.textureId != nullptr)
        {
            ThumbnailTextureHandle handle;
            handle.textureHandle = found->second.textureId;
            handle.width = found->second.width;
            handle.height = found->second.height;
            handle.source = ThumbnailTextureSource::Standalone;
            return handle;
        }
        ReleaseCachedThumbnailTexture(normalizedPath);
        return {};
    }

    if (queueIfMissing)
        QueueCachedThumbnailTextureLoad(imagePath, colorSpace);
    return {};
}

void AssetBrowser::EnsureThumbnailTextureDeviceIdentity()
{
	auto* driver = NLS::Render::TryGetLocatedDriver();
	uint64_t deviceIdentity = 0u;
	if (driver != nullptr)
	{
		const auto device = NLS::Render::DriverRendererAccess::GetExplicitDevice(*driver);
		if (device != nullptr)
			deviceIdentity = device->GetCacheIdentity();
	}

	if (deviceIdentity == m_thumbnailTextureDeviceIdentity)
		return;

	if (m_thumbnailTextureDeviceIdentity != 0u || deviceIdentity != 0u)
		m_thumbnailTextureDeviceIdentity = deviceIdentity;
}

void AssetBrowser::ApplyThumbnailServiceResult(
	const NLS::Editor::AssetThumbnailServiceResult& generated)
{
    // The visible recovery pump separately probes the presentation index for late completions.
    if (!ResolveThumbnailScenePreview(static_cast<AssetThumbnailKind>(generated.requestKind)).IsCurrent(generated.previewEffectsFingerprint))
        return;
    if (generated.status == AssetThumbnailServiceStatus::Pending && TryApplyAssetBrowserThumbnailProgress(m_thumbnailItemKeyByCacheKey, m_thumbnailItemKeyByPresentationKey, m_thumbnailResultsByItemKey, generated))
    {
        RecordAssetBrowserThumbnailResultTelemetry(generated);
        return;
    }

	auto recovered = generated;
    if (!m_thumbnailService.HasActivePreviewWork(recovered) && recovered.status != NLS::Editor::AssetThumbnailServiceStatus::Fresh &&
		!recovered.presentationKey.empty() &&
		!recovered.sourceAssetPath.empty())
	{
		auto requestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
        requestContext.assetDatabaseSnapshot = m_projectAssetDatabaseSnapshot;
        requestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
		const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
		for (const auto& item : m_currentFolderItems)
		{
			if (!NLS::Editor::AssetBrowserThumbnailItemMatchesResultIdentity(
					item,
					recovered.sourceAssetPath,
					recovered.subAssetKey,
					static_cast<NLS::Editor::AssetThumbnailKind>(recovered.requestKind)))
			{
				continue;
			}
			const auto request = NLS::Editor::BuildAssetThumbnailRequestForItem(
				projectRoot,
				item,
				AssetBrowserThumbnailRequestSize(m_thumbnailSize),
				requestContext);
			if (request.has_value() &&
				NLS::Editor::BuildAssetThumbnailPresentationKey(*request) ==
					recovered.presentationKey &&
				NLS::Editor::PromoteAssetThumbnailResultFromPresentationIndex(
					*request,
					recovered))
			{
				break;
			}
		}
	}
	const auto& effective = recovered;
	RecordAssetBrowserThumbnailResultTelemetry(effective);
	// Results for off-screen prefetch items must not rebuild the cached grid. Only a result that is bound to an item the
	// current content draws (or matches a visible item's identity below) changes drawable state.
	const auto keysTouchVisibleContent = [this](const std::vector<std::string>& itemKeys)
	{
		return std::any_of(itemKeys.begin(), itemKeys.end(), [this](const std::string& itemKey)
		{
			return m_visibleThumbnailItemKeys.find(itemKey) != m_visibleThumbnailItemKeys.end();
		});
	};
	bool touchesVisibleContent = false;
	bool resultOwnerKnown = false;
	if (effective.cacheEntry.has_value())
	{
		if (const auto found = m_thumbnailItemKeyByCacheKey.find(effective.cacheEntry->cacheKey);
			found != m_thumbnailItemKeyByCacheKey.end())
		{
			resultOwnerKnown = true;
			touchesVisibleContent = keysTouchVisibleContent(found->second);
		}
	}
	if (!touchesVisibleContent && !effective.presentationKey.empty())
	{
		if (const auto found = m_thumbnailItemKeyByPresentationKey.find(effective.presentationKey);
			found != m_thumbnailItemKeyByPresentationKey.end())
		{
			resultOwnerKnown = true;
			touchesVisibleContent = keysTouchVisibleContent(found->second);
		}
	}
	if (effective.revokeGpuTexture && effective.cacheEntry.has_value() &&
		m_assetThumbnailPool != nullptr)
	{
		const auto& cacheKey = effective.cacheEntry->cacheKey;
		const bool matchesReadyPoolGeneration =
			m_assetThumbnailPool->GetStatus(cacheKey, effective.gpuTextureGeneration) ==
			NLS::Editor::ThumbnailRenderStatus::Ready;
		const auto hasRetainedPresentation = [&]()
		{
			const auto hasDisplayImage = [this](const std::vector<std::string>& itemKeys)
			{
				return std::any_of(
					itemKeys.begin(),
					itemKeys.end(),
					[this](const std::string& itemKey)
					{
						const auto found = m_thumbnailResultsByItemKey.find(itemKey);
						return found != m_thumbnailResultsByItemKey.end() &&
							NLS::Editor::AssetBrowserThumbnailResultHasDisplayImage(found->second);
					});
			};
			if (const auto found = m_thumbnailItemKeyByCacheKey.find(cacheKey);
				found != m_thumbnailItemKeyByCacheKey.end() && hasDisplayImage(found->second))
			{
				return true;
			}
			if (!effective.presentationKey.empty())
			{
				if (const auto found = m_thumbnailItemKeyByPresentationKey.find(effective.presentationKey);
					found != m_thumbnailItemKeyByPresentationKey.end() && hasDisplayImage(found->second))
				{
					return true;
				}
			}
			return false;
		};
		// A late failure must not revoke a newer generation, nor the image that
		// the presentation map deliberately retained while refreshing.
        if (matchesReadyPoolGeneration)
        {
            m_assetThumbnailsByCacheKey.erase(cacheKey);
            if (!hasRetainedPresentation())
                m_assetThumbnailPool->Remove(cacheKey);
        }
    }

	if (effective.cacheEntry.has_value() && effective.gpuTexture.IsValid() &&
		m_assetThumbnailPool != nullptr)
	{
		if (m_assetThumbnailPool->Publish(
			effective.cacheEntry->cacheKey,
			effective.gpuTextureGeneration,
			effective.gpuTexture))
		{
            const auto& key = effective.cacheEntry->cacheKey;
            const bool canonical = effective.previewQuality == NLS::Editor::ThumbnailPreviewQuality::Canonical;
            if (canonical && !effective.residentPreviewPartial && !effective.revokeGpuTexture)
                m_assetThumbnailsByCacheKey.insert_or_assign(key, m_assetThumbnailPool->MakeThumbnail(key, effective.gpuTextureGeneration));
            else
                m_assetThumbnailsByCacheKey.erase(key);
        }
    }

	if (effective.status == NLS::Editor::AssetThumbnailServiceStatus::Fresh &&
		!effective.imagePath.empty())
	{
		const auto key = effective.imagePath.lexically_normal().generic_string();
		m_thumbnailTexturesFailedToLoad.erase(key);
		if (m_thumbnailTexturesDecoding.find(key) != m_thumbnailTexturesDecoding.end())
			m_thumbnailTexturesRetryAfterDecode.insert(key);
		QueueCachedThumbnailTextureLoad(
			effective.imagePath,
			CachedThumbnailTextureColorSpace(effective));
	}
	if (effective.cacheEntry.has_value())
	{
		NLS::Editor::ApplyAssetBrowserThumbnailCacheKeyResult(
			m_thumbnailItemKeyByCacheKey,
			m_thumbnailResultsByItemKey,
			effective.cacheEntry->cacheKey,
			effective);
	}

	// Deferred prefab resolution can complete after the cache-key binding was
	// registered.  The presentation key is stable across that transition, so
	// use it as a second commit route instead of leaving the result stranded.
	if (!effective.presentationKey.empty())
	{
		NLS::Editor::ApplyAssetBrowserThumbnailPresentationKeyResult(
			m_thumbnailItemKeyByPresentationKey,
			m_thumbnailResultsByItemKey,
			effective.presentationKey,
			effective);
	}

	// The cache-key and presentation-key bindings are populated while the
	// current scope is being built. A resolved manifest can nevertheless finish
	// after that binding window. Rebind the result to the live folder item by
	// stable source/sub-asset identity so a valid PNG or GPU result is not left
	// stranded on a fallback tile.
	if (!effective.sourceAssetPath.empty())
	{
		for (const auto& item : m_currentFolderItems)
		{
			if (!NLS::Editor::AssetBrowserThumbnailItemMatchesResultIdentity(
				item,
				effective.sourceAssetPath,
				effective.subAssetKey,
				static_cast<NLS::Editor::AssetThumbnailKind>(effective.requestKind)))
			{
				continue;
			}
			resultOwnerKnown = true;

			const auto itemKey = NLS::Editor::BuildAssetBrowserThumbnailItemKey(
				item,
				AssetBrowserThumbnailRequestSize(m_thumbnailSize));
			if (m_visibleThumbnailItemKeys.find(itemKey) != m_visibleThumbnailItemKeys.end())
				touchesVisibleContent = true;
			NLS::Editor::ApplyAssetBrowserThumbnailResultToItemKeys(
				std::vector<std::string> {itemKey},
				m_thumbnailResultsByItemKey,
				effective);
			if (effective.cacheEntry.has_value())
			{
				NLS::Editor::RegisterAssetBrowserThumbnailCacheKeyBinding(
					m_thumbnailItemKeyByCacheKey,
					effective.cacheEntry->cacheKey,
					itemKey);
			}
		}
	}
	// A visible tile may have replaced its image, published a GPU texture, revoked a stale one or rebound a
	// presentation key. Off-screen results keep the cached content and only update their bindings. A result with no
	// binding and no matching item has no owner we can verify, so it falls back to the conservative rebuild.
	if (touchesVisibleContent || !resultOwnerKnown)
	{
		RefreshVisibleThumbnailImagePaths();
        MarkContentDirty();
	}

    DeliverSearchPreview(effective);
}

size_t AssetBrowser::RecoverVisiblePendingThumbnailPresentations(
	const double nowSeconds)
{
	if (!m_visibleThumbnailItemsKnown || m_visibleThumbnailItems.empty() ||
		nowSeconds < m_visiblePendingPresentationRecoveryAfter)
	{
		return 0u;
	}

	m_visiblePendingPresentationRecoveryAfter =
		nowSeconds + kAssetBrowserVisiblePendingPresentationRecoveryIntervalSeconds;
	const auto requestSize = AssetBrowserThumbnailRequestSize(m_thumbnailSize);
	auto requestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
    requestContext.assetDatabaseSnapshot = m_projectAssetDatabaseSnapshot;
    requestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
	const size_t itemCount = m_visibleThumbnailItems.size();
	size_t visited = 0u;
	size_t probed = 0u;
	size_t promoted = 0u;

	while (visited < itemCount &&
		probed < kMaxAssetBrowserVisiblePendingPresentationProbesPerPump)
	{
		const size_t itemIndex = m_visiblePendingPresentationRecoveryOffset % itemCount;
		m_visiblePendingPresentationRecoveryOffset = (itemIndex + 1u) % itemCount;
		++visited;
		const auto& item = m_visibleThumbnailItems[itemIndex];
		if (!NLS::Editor::CanGenerateAssetBrowserThumbnail(item))
			continue;

		const auto itemKey = NLS::Editor::BuildAssetBrowserThumbnailItemKey(
			item,
			requestSize);
		const auto found = m_thumbnailResultsByItemKey.find(itemKey);
        if (found == m_thumbnailResultsByItemKey.end() || (found->second.status == NLS::Editor::AssetThumbnailServiceStatus::Fallback && !found->second.refreshPending) || !NLS::Editor::AssetBrowserThumbnailResultNeedsCanonicalRecovery(found->second) || found->second.presentationKey.empty() || found->second.sourceAssetPath.empty() || m_thumbnailService.HasActivePreviewWork(found->second))
		{
			continue;
		}

		auto request = NLS::Editor::BuildAssetThumbnailRequestForItem(
			projectRoot,
			item,
			requestSize,
			requestContext);
		if (!request.has_value())
			continue;
		request->priority = NLS::Editor::ThumbnailRequestPriority::Visible;
		const auto rebuiltPresentationKey =
			NLS::Editor::BuildAssetThumbnailPresentationKey(*request);
		if (rebuiltPresentationKey != found->second.presentationKey)
			continue;

		++probed;
		// A Pending tile can outlive every service owner after an asynchronous
		// database/scope rebuild. Presentation-index probing alone can only find
		// an already-written PNG; it cannot restart work that was cancelled before
		// persistence. Re-submit this bounded rotating set as Visible so the service
		// either coalesces with a live owner or recreates the missing queue entry.
        const auto recovered = m_thumbnailService.RequestAssetPreview(*request);
        if (recovered.status == NLS::Editor::AssetThumbnailServiceStatus::Fresh)
            ++promoted;
        ApplyThumbnailServiceResult(recovered);
    }

    return promoted;
}

bool AssetBrowser::EnsureThumbnailPreviewRenderer()
{
	if (m_thumbnailPipelineShutdown)
		return false;
	if (m_thumbnailPreviewRenderer != nullptr)
		return true;
	if (IsEditorWindowClosing())
		return false;
	if (IsEditorSceneReadbackValidationActive())
		return false;

	auto* driver = NLS::Render::TryGetLocatedDriver();
	if (driver == nullptr)
		return false;

	const std::string telemetryPath = m_selectedProjectFolder + "|preview-renderer-create";
	const size_t telemetryItemCount = m_thumbnailService.GetQueuedRequestCount();
	AssetBrowserArtifactTelemetryScope createTelemetry {
		NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiPostDrawPumpCreatePreviewRenderer,
		std::chrono::steady_clock::now(),
		&telemetryPath,
		&telemetryItemCount,
		kAssetBrowserThumbnailUiDrawTelemetryMinimum
	};
	m_thumbnailPreviewRenderer =
		std::make_shared<NLS::Editor::EditorThumbnailPreviewRenderer>(*driver);
	if (m_thumbnailPreviewRenderer == nullptr)
		return false;

	m_thumbnailRendererRegistry =
		std::make_shared<NLS::Editor::ThumbnailRendererRegistry>();
	m_thumbnailRendererRegistry->Register(
		NLS::Editor::AssetThumbnailKind::MaterialSphere,
		m_thumbnailPreviewRenderer);
	m_thumbnailRendererRegistry->Register(
		NLS::Editor::AssetThumbnailKind::ModelPreview,
		m_thumbnailPreviewRenderer);
	m_thumbnailRendererRegistry->Register(
		NLS::Editor::AssetThumbnailKind::PrefabPreview,
		m_thumbnailPreviewRenderer);
	if (m_scriptedStaticPreviewRenderer == nullptr)
		m_scriptedStaticPreviewRenderer =
			std::make_shared<NLS::Editor::StaticPreviewThumbnailRenderer>();
	m_thumbnailRendererRegistry->Register(
		NLS::Editor::AssetThumbnailKind::GenericPreview,
		m_scriptedStaticPreviewRenderer);
	return true;
}

void AssetBrowser::ShutdownThumbnailPipeline()
{
	if (m_thumbnailPipelineShutdown)
		return;
	m_thumbnailPipelineShutdown = true;

	m_thumbnailService.Shutdown();
	if (m_thumbnailRendererRegistry != nullptr)
		m_thumbnailRendererRegistry->Clear();
	m_thumbnailRendererRegistry.reset();
	m_thumbnailPreviewRenderer.reset();
	m_scriptedStaticPreviewRenderer.reset();

	if (m_assetThumbnailPool != nullptr)
		m_assetThumbnailPool->Clear(true);
	DestroyCachedThumbnailTextures(true);
}

void AssetBrowser::StopBackgroundWork()
{
    if (m_folderImportProgress)
        FinishFolderMoveTask(EditorTaskState::Cancelled, "Folder import interrupted");
    if (m_folderAssetImportTask.IsRunning())
        FinishFolderAssetImport(EditorTaskState::Cancelled);
    m_engineAssetsWatcher.Stop();
    m_projectAssetsWatcher.Stop();
    NLS::Editor::CloseAssetBrowserAsyncRefresh(m_projectAssetDatabaseRefreshState);
    NLS::Editor::CloseAssetBrowserAsyncRefresh(m_currentFolderItemsRefreshState);
    NLS::Editor::CloseAssetBrowserAsyncRefresh(m_objectReferencePickerRefreshState);
    NLS::Editor::CloseAssetBrowserLatestRequestCoordinator(m_currentFolderItemsRefreshCoordinator);
    NLS::Editor::CloseAssetBrowserLatestRequestCoordinator(m_objectReferencePickerRefreshCoordinator);
    ShutdownThumbnailPipeline();
}

bool AssetBrowser::IsEditorWindowClosing() const
{
	return EDITOR_CONTEXT(window) != nullptr && EDITOR_CONTEXT(window)->ShouldClose();
}

bool AssetBrowser::IsEditorSceneReadbackValidationActive() const
{
	auto* driver = NLS::Render::TryGetLocatedDriver();
	if (driver == nullptr)
		return false;

	const auto& diagnostics = NLS::Render::DriverRendererAccess::GetDiagnosticsSettings(*driver);
	return !diagnostics.editorValidationSceneReadbackOutput.empty() ||
		!diagnostics.editorValidationSceneReadbackSummary.empty();
}

bool AssetBrowser::IsStandardPbrShaderPassPrewarmPending() const
{
	return m_standardPbrShaderPassPrewarmQueued &&
		!m_standardPbrShaderPassPrewarmCompleted &&
		m_standardPbrShaderPassPrewarm.valid();
}

void AssetBrowser::PumpStandardPbrShaderPassPrewarm()
{
	if (m_standardPbrShaderPassPrewarmCompleted)
		return;

	if (m_standardPbrShaderPassPrewarmQueued)
	{
		if (!m_standardPbrShaderPassPrewarm.valid())
		{
			m_standardPbrShaderPassPrewarmQueued = false;
			m_standardPbrShaderPassPrewarmCompleted = true;
			return;
		}
		if (m_standardPbrShaderPassPrewarm.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return;

		try
		{
			const size_t loadedPasses = m_standardPbrShaderPassPrewarm.get();
			NLS_LOG_INFO(
				"Standard PBR thumbnail shader pass prewarm completed: loadedPasses=" +
				std::to_string(loadedPasses));
		}
		catch (const std::exception& exception)
		{
			NLS_LOG_WARNING(std::string("Standard PBR thumbnail shader pass prewarm failed: ") + exception.what());
		}
		catch (...)
		{
			NLS_LOG_WARNING("Standard PBR thumbnail shader pass prewarm failed with an unknown exception.");
		}
		m_standardPbrShaderPassPrewarmQueued = false;
		m_standardPbrShaderPassPrewarmCompleted = true;
		return;
	}

	if (IsAssetBrowserInteractive() || !m_projectAssetDatabaseReady)
		return;

	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
	const auto artifactDatabasePath = NLS::Core::ArtifactDatabasePathForProject(projectRoot);
	if (projectRoot.empty() || !NLS::Core::FilesystemQuery::Exists(artifactDatabasePath / "data.mdb").value)
		return;

	try
	{
			m_standardPbrShaderPassPrewarm = ScheduleAssetBrowserJobFuture(
				"AssetBrowser.StandardPbrShaderPassPrewarm",
				[artifactDatabasePath]
				{
					NLS::Render::MaterialLoader::LoadOptions options;
					options.loadMissingTextures = false;
					options.loadMissingShaders = true;
					options.artifactDatabasePath = artifactDatabasePath;
					options.targetPlatform = "editor";
					options.shaderPassLoadTelemetryStage =
						NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewBackgroundMaterialShaderPassLoad;
					return NLS::Render::MaterialLoader::PreloadShaderLabPassArtifacts(
						{},
						NLS::Editor::kDefaultShaderLabMaterialShaderPath,
						options);
				});
		m_standardPbrShaderPassPrewarmQueued = true;
	}
	catch (const std::exception& exception)
	{
		m_standardPbrShaderPassPrewarmCompleted = true;
		NLS_LOG_WARNING(std::string("Standard PBR thumbnail shader pass prewarm could not be queued: ") + exception.what());
	}
	catch (...)
	{
		m_standardPbrShaderPassPrewarmCompleted = true;
		NLS_LOG_WARNING("Standard PBR thumbnail shader pass prewarm could not be queued.");
	}
}

void AssetBrowser::PumpThumbnailPreviewRenderWarmup()
{
	if (m_thumbnailPreviewRenderWarmupCompleted ||
		IsEditorWindowClosing() ||
		IsEditorSceneReadbackValidationActive() ||
		IsAssetBrowserInteractive() ||
		!m_standardPbrShaderPassPrewarmCompleted ||
		IsStandardPbrShaderPassPrewarmPending())
	{
		return;
	}

	if (!EnsureThumbnailPreviewRenderer())
		return;

	constexpr uint32_t kThumbnailPreviewRenderWarmupSize = 96u;
	if (m_thumbnailPreviewRenderer->PrewarmMaterialPreviewRenderPath(kThumbnailPreviewRenderWarmupSize))
	{
		m_thumbnailPreviewRenderWarmupCompleted = true;
		NLS_LOG_INFO("Thumbnail material preview render path warmup completed.");
	}
}

bool AssetBrowser::IsThumbnailPreviewRenderWarmupComplete() const
{
	return m_thumbnailPreviewRenderWarmupCompleted;
}

void AssetBrowser::PumpThumbnailGeneration(
		const bool allowGpuPreviewStart,
		const bool allowHeavyGpuPreview,
		const bool allowPreviewRenderWarmup,
		const bool sceneViewCameraNavigationActive)
{
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PumpThumbnailGeneration");
    const bool thumbnailInteractive = IsAssetBrowserInteractive() || sceneViewCameraNavigationActive;
	constexpr uint64_t kAssetBrowserTargetFrameMicroseconds = 16667u;
	const auto previousFrameElapsedMicroseconds = m_previousFrameSeconds > 0.0f
		? static_cast<uint64_t>(m_previousFrameSeconds * 1000000.0f)
		: 0u;
	const auto previousFrameHeadroomMicroseconds = previousFrameElapsedMicroseconds > 0u &&
		previousFrameElapsedMicroseconds < kAssetBrowserTargetFrameMicroseconds
		? kAssetBrowserTargetFrameMicroseconds - previousFrameElapsedMicroseconds
		: 0u;
	m_thumbnailRenderScheduler.BeginFrame(
		m_thumbnailTextureFrameSerial,
		thumbnailInteractive,
		previousFrameHeadroomMicroseconds,
		previousFrameElapsedMicroseconds > kAssetBrowserTargetFrameMicroseconds);
	const auto thumbnailFrameBudget = m_thumbnailRenderScheduler.GetFrameStats().budgetMicroseconds;
	m_thumbnailService.SetThumbnailPreviewResourcePumpBudgetMicroseconds(
		m_thumbnailFeatureConfig.adaptiveBudget
			? static_cast<uint32_t>(thumbnailFrameBudget)
			: 1000u);
    const size_t uploadLimit = thumbnailInteractive ? kMaxAssetBrowserInteractiveThumbnailTextureUploadsPerFrame : kMaxAssetBrowserThumbnailTextureUploadsPerFrame;
    NLS::Editor::ThumbnailGenerationBudget generationBudget;
    generationBudget.previewRenderCountBudget = uploadLimit;
    generationBudget.readbackCountBudget = uploadLimit;
    generationBudget.cacheWriteCountBudget = kMaxAssetBrowserCompletedThumbnailConsumesPerPump;
    generationBudget.gpuUploadByteBudget = NLS::Editor::ThumbnailGenerationBudget::MaxSourceUploadBytes;
    m_thumbnailService.SetThumbnailGenerationBudget(generationBudget);

    // Avoid building a provisional preview pack while the first artifact snapshot is in flight.
    const bool awaitingSnapshot = !m_projectAssetDatabaseSnapshot && m_projectAssetDatabaseRefreshState.status == NLS::Editor::AssetBrowserAsyncRefreshStatus::Loading;
    // Keep the latest viewport dirty while it moves. Completed work and texture uploads can still retire.
    const bool processVisibleRequests = !awaitingSnapshot && !thumbnailInteractive;
    if (processVisibleRequests)
        UpdateThumbnailGenerationScope();
	// Deadline and cancellation maintenance is lifecycle work, not a render
	// submission. Run it before scheduler admission so a rejected frame cannot
	// strand a visible thumbnail in a terminally pending state.
	m_thumbnailService.MaintainPendingThumbnailRequests();
	const std::string pumpTelemetryPath = m_selectedProjectFolder + "|post-draw-pump";
	const size_t pumpTelemetryItemCount = m_thumbnailService.GetQueuedRequestCount();
	AssetBrowserArtifactTelemetryScope pumpTelemetry {
		NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiPostDrawPump,
		std::chrono::steady_clock::now(),
		&pumpTelemetryPath,
		&pumpTelemetryItemCount,
		kAssetBrowserThumbnailUiDrawTelemetryMinimum
	};
	{
		NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PumpThumbnailGeneration.ConsumeCompleted");
		AssetBrowserArtifactTelemetryScope consumeCompletedTelemetry {
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiPostDrawPumpConsumeCompleted,
			std::chrono::steady_clock::now(),
			&pumpTelemetryPath,
			&pumpTelemetryItemCount,
			kAssetBrowserThumbnailUiDrawTelemetryMinimum
		};
		size_t completedThumbnailsConsumedThisPump = 0u;
		bool completedThumbnailQueuedTextureLoad = false;
		while (completedThumbnailsConsumedThisPump < kMaxAssetBrowserCompletedThumbnailConsumesPerPump &&
			m_thumbnailRenderScheduler.TryBeginCompletedResult())
		{
			const auto consumeBegin = std::chrono::steady_clock::now();
			// Global request maintenance already ran once above. Completion
			// consumption must not repeat the full queue/deadline scan for every
			// result admitted in this frame.
			const auto generated = m_thumbnailService.ConsumeCompletedThumbnail(false);
			if (generated.has_value())
			{
				completedThumbnailQueuedTextureLoad =
					completedThumbnailQueuedTextureLoad ||
					(generated->status == NLS::Editor::AssetThumbnailServiceStatus::Fresh &&
						!generated->imagePath.empty());
				ApplyThumbnailServiceResult(*generated);
				++completedThumbnailsConsumedThisPump;
			}
			m_thumbnailRenderScheduler.FinishWork(
				NLS::Editor::AssetThumbnailRenderWorkKind::ConsumeCompleted,
				static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - consumeBegin).count()),
				generated.has_value());
			if (!generated.has_value())
				break;
		}
		if (completedThumbnailQueuedTextureLoad)
		{
            StartQueuedCachedThumbnailTextureDecodes(kMaxAssetBrowserThumbnailTextureLoadsPerFrame);
        }
	}
	if (IsEditorWindowClosing())
		return;
	if (IsEditorSceneReadbackValidationActive())
		return;

	const double now = BrowserSeconds();
    if (processVisibleRequests && RecoverVisiblePendingThumbnailPresentations(now) > 0u)
    {
        StartQueuedCachedThumbnailTextureDecodes(kMaxAssetBrowserThumbnailTextureLoadsPerFrame);
    }
	const bool hasPreviewRenderer =
		m_thumbnailPreviewRenderer != nullptr ||
		NLS::Render::TryGetLocatedDriver() != nullptr;

	if (m_thumbnailService.HasQueuedVisibleTextureThumbnailWork())
	{
		size_t visibleTextureStartsThisFrame = 0u;
		const size_t maxVisibleTextureStartsThisFrame = thumbnailInteractive
			? kMaxAssetBrowserInteractiveThumbnailStartsPerFrame
			: kMaxAssetBrowserThumbnailTextureUploadsPerFrame;
		while (visibleTextureStartsThisFrame < maxVisibleTextureStartsThisFrame &&
			m_thumbnailService.HasQueuedVisibleTextureThumbnailWork())
		{
			const NLS::Editor::AssetBrowserThumbnailPumpInput pumpInput {
				thumbnailInteractive,
				true,
				m_thumbnailService.HasInFlightRequest(),
				visibleTextureStartsThisFrame,
				kMaxAssetBrowserInteractiveThumbnailStartsPerFrame
			};
			if (!m_thumbnailRenderScheduler.TryBeginBackgroundGeneration(pumpInput))
				break;

			const auto workBegin = std::chrono::steady_clock::now();
			const bool started = m_thumbnailService.StartNextThumbnailGeneration();
			m_thumbnailRenderScheduler.FinishWork(
				NLS::Editor::AssetThumbnailRenderWorkKind::BackgroundGenerationStart,
				static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - workBegin).count()),
				started);
			if (!started)
				break;
			++visibleTextureStartsThisFrame;
		}
	}

	if (allowPreviewRenderWarmup &&
		allowGpuPreviewStart &&
		!thumbnailInteractive &&
		m_standardPbrShaderPassPrewarmCompleted &&
		!IsStandardPbrShaderPassPrewarmPending() &&
		!m_thumbnailPreviewRenderWarmupCompleted &&
		m_thumbnailRenderScheduler.TryBeginPreviewWarmup(true))
	{
		const auto warmupBegin = std::chrono::steady_clock::now();
		const bool warmedPreviewRenderPath = !m_thumbnailPreviewRenderWarmupCompleted;
		PumpThumbnailPreviewRenderWarmup();
		m_thumbnailRenderScheduler.FinishWork(
			NLS::Editor::AssetThumbnailRenderWorkKind::PreviewWarmup,
			static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - warmupBegin).count()),
			warmedPreviewRenderPath && m_thumbnailPreviewRenderWarmupCompleted);
		if (warmedPreviewRenderPath && m_thumbnailPreviewRenderWarmupCompleted)
			return;
	}

	const bool hasReadyResidentThumbnail =
		m_thumbnailService.HasQueuedReadyResidentThumbnail();
	const bool hasSceneAssemblyContinuation =
		m_thumbnailService.HasQueuedGpuPreviewSceneAssemblyContinuation();
	if (m_thumbnailService.GetQueuedRequestCount() == 0u &&
		!m_thumbnailService.HasInFlightRequest() &&
		!hasReadyResidentThumbnail &&
		!m_thumbnailService.HasQueuedGpuPreviewResourceContinuation())
	{
		return;
	}

	NLS::Editor::AssetBrowserLightGpuThumbnailPumpInput lightGpuPumpInput;
	lightGpuPumpInput.allowGpuPreviewStart = allowGpuPreviewStart;
	lightGpuPumpInput.interactive = thumbnailInteractive;
	lightGpuPumpInput.hasQueuedWork = m_thumbnailService.GetQueuedRequestCount() > 0u;
	lightGpuPumpInput.hasInFlightWork = m_thumbnailService.HasInFlightRequest();
	// A complete resident prefab may need several assembly slices while keeping
	// its proxy objects alive. Another GPU preview would reuse the same preview
	// scene and reset that cursor, so let the resident continuation finish first.
	lightGpuPumpInput.hasExclusivePreviewContinuation =
		hasReadyResidentThumbnail || hasSceneAssemblyContinuation;
	lightGpuPumpInput.hasPreviewRenderer = hasPreviewRenderer;
	lightGpuPumpInput.standardPbrShaderPassPrewarmPending = IsStandardPbrShaderPassPrewarmPending();
	lightGpuPumpInput.nowSeconds = now;
	lightGpuPumpInput.deferredUntilSeconds = m_lightGpuThumbnailGenerationDeferredUntil;
	if (m_thumbnailRenderScheduler.TryBeginLightGpuPreview(lightGpuPumpInput))
	{
		const auto workBegin = std::chrono::steady_clock::now();
		std::optional<NLS::Editor::AssetThumbnailServiceResult> generated;
		if (EnsureThumbnailPreviewRenderer())
		{
			NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PumpThumbnailGeneration.StartLightGpuPreview");
			AssetBrowserArtifactTelemetryScope startLightGpuTelemetry {
				NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiPostDrawPumpStartLightGpu,
				std::chrono::steady_clock::now(),
				&pumpTelemetryPath,
				&pumpTelemetryItemCount,
				kAssetBrowserThumbnailUiDrawTelemetryMinimum
			};
			generated = m_thumbnailService.GenerateNextThumbnail(
				*m_thumbnailRendererRegistry,
				false);
		if (generated.has_value())
			ApplyThumbnailServiceResult(*generated);
		}
		m_thumbnailRenderScheduler.FinishWork(
			NLS::Editor::AssetThumbnailRenderWorkKind::LightGpuPreview,
			static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - workBegin).count()),
			generated.has_value());
		if (generated.has_value() &&
			!m_thumbnailService.HasQueuedNonGpuThumbnailWork() &&
			!m_thumbnailService.HasQueuedReadyResidentThumbnail() &&
			!m_thumbnailService.HasQueuedGpuPreviewResourceContinuation())
			return;
	}

	NLS::Editor::AssetBrowserHeavyGpuThumbnailPumpInput heavyGpuPumpInput;
	heavyGpuPumpInput.allowHeavyGpuPreview = allowHeavyGpuPreview;
	heavyGpuPumpInput.interactive = thumbnailInteractive;
	heavyGpuPumpInput.sceneViewCameraNavigationActive = sceneViewCameraNavigationActive;
	heavyGpuPumpInput.hasQueuedWork = m_thumbnailService.GetQueuedRequestCount() > 0u;
	heavyGpuPumpInput.hasQueuedNonGpuWork = m_thumbnailService.HasQueuedNonGpuThumbnailWork();
	heavyGpuPumpInput.hasInFlightWork = m_thumbnailService.HasInFlightRequest();
	heavyGpuPumpInput.hasQueuedReadback = m_thumbnailService.HasQueuedGpuPreviewReadback();
	heavyGpuPumpInput.hasQueuedResourceContinuation =
		m_thumbnailService.HasQueuedGpuPreviewResourceContinuation();
	heavyGpuPumpInput.hasPreviewRenderer = hasPreviewRenderer;
	const bool sceneLoadRendererResourcesPending =
		NLS::Editor::HasBlockingSceneLoadRendererResourceResolution();
	if (sceneLoadRendererResourcesPending)
	{
		if (m_sceneLoadThumbnailGateStartedAt == 0.0)
			m_sceneLoadThumbnailGateStartedAt = now;
	}
	else
	{
		m_sceneLoadThumbnailGateStartedAt = 0.0;
	}
    const bool sceneLoadThumbnailEscapeHatchActive =
        sceneLoadRendererResourcesPending &&
        m_sceneLoadThumbnailGateStartedAt != 0.0 &&
		now - m_sceneLoadThumbnailGateStartedAt >=
			kAssetBrowserSceneLoadThumbnailEscapeSeconds;
	// Scene loading gets the first opportunity to use the renderer budget, but
	// it must not hold visible thumbnails in a non-terminal state indefinitely.
    // Once the gate has exceeded its grace period, the scheduler's normal budget
    // and previous-frame headroom rules control the bounded thumbnail progress.
    heavyGpuPumpInput.sceneLoadRendererResourcesPending =
        sceneLoadRendererResourcesPending;
    heavyGpuPumpInput.sceneLoadThumbnailEscapeHatchActive =
        sceneLoadThumbnailEscapeHatchActive;
	heavyGpuPumpInput.hasQueuedVisibleResidentPreview =
		m_thumbnailService.HasQueuedVisibleResidentThumbnail();
	const bool readyResidentInput = m_thumbnailService.HasQueuedReadyResidentThumbnail();
	heavyGpuPumpInput.hasQueuedReadyResidentPreview = readyResidentInput;
	heavyGpuPumpInput.nowSeconds = now;
	heavyGpuPumpInput.deferredUntilSeconds = m_heavyGpuThumbnailGenerationDeferredUntil;
	if (m_thumbnailRenderScheduler.TryBeginHeavyGpuPreview(heavyGpuPumpInput))
	{
		const auto workBegin = std::chrono::steady_clock::now();
		std::optional<NLS::Editor::AssetThumbnailServiceResult> generated;
		if (EnsureThumbnailPreviewRenderer())
		{
			NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PumpThumbnailGeneration.StartHeavyGpuPreview");
			AssetBrowserArtifactTelemetryScope startHeavyGpuTelemetry {
				NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiPostDrawPumpStartHeavyGpu,
				std::chrono::steady_clock::now(),
				&pumpTelemetryPath,
				&pumpTelemetryItemCount,
				kAssetBrowserThumbnailUiDrawTelemetryMinimum
			};
			generated = m_thumbnailService.GenerateNextThumbnail(
				*m_thumbnailRendererRegistry,
				true);
			if (generated.has_value())
				ApplyThumbnailServiceResult(*generated);
		}
		m_thumbnailRenderScheduler.FinishActiveWork(
			static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - workBegin).count()),
			generated.has_value());
		m_thumbnailRenderScheduler.RecordHeavyGpuPreviewResult(
			generated.has_value(),
			generated.has_value() &&
				generated->status == NLS::Editor::AssetThumbnailServiceStatus::Pending,
			generated.has_value()
				? std::string_view(generated->diagnostic)
				: std::string_view {},
			now,
			kAssetBrowserHeavyGpuThumbnailResourcePendingIntervalSeconds,
			kAssetBrowserHeavyGpuThumbnailIntervalSeconds);
		if (generated.has_value())
		{
			const bool hasQueuedNonGpuWork = m_thumbnailService.HasQueuedNonGpuThumbnailWork();
			// A GPU result, including a readback-pending result, is not a reason to
			// stop the CPU/texture lane. Continue to the bounded background turn
			// whenever other work is queued; otherwise a large prefab can starve
			// visible textures behind its readback cadence. Resource continuations
			// remain represented in their own lane for the next pump.
			if (!hasQueuedNonGpuWork)
				return;
		}
	}

	size_t thumbnailStartsThisFrame = 0u;
	while (true)
	{
		const bool hasQueuedNonGpuWork = m_thumbnailService.HasQueuedNonGpuThumbnailWork();
		if (!hasQueuedNonGpuWork)
			break;
		const NLS::Editor::AssetBrowserThumbnailPumpInput pumpInput {
			thumbnailInteractive,
			hasQueuedNonGpuWork,
			m_thumbnailService.HasInFlightRequest(),
			thumbnailStartsThisFrame,
			kMaxAssetBrowserInteractiveThumbnailStartsPerFrame
		};
		if (!m_thumbnailRenderScheduler.TryBeginBackgroundGeneration(pumpInput))
		{
			break;
		}

		const auto workBegin = std::chrono::steady_clock::now();
		NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PumpThumbnailGeneration.StartBackground");
		AssetBrowserArtifactTelemetryScope startBackgroundTelemetry {
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiPostDrawPumpStartBackground,
			std::chrono::steady_clock::now(),
			&pumpTelemetryPath,
			&pumpTelemetryItemCount,
			kAssetBrowserThumbnailUiDrawTelemetryMinimum
		};
		const bool started = m_thumbnailService.StartNextThumbnailGeneration();
		m_thumbnailRenderScheduler.FinishWork(
			NLS::Editor::AssetThumbnailRenderWorkKind::BackgroundGenerationStart,
			static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - workBegin).count()),
			started);
		if (!started)
			break;
		++thumbnailStartsThisFrame;
	}
}

bool AssetBrowser::IsResidentPrefabPreviewAvailableForItem(
    const NLS::Editor::AssetBrowserItem& item) const
{
    if (!m_thumbnailFeatureConfig.residentPrefabPreview ||
        m_residentPrefabPreviewRegistry == nullptr ||
        !item.assetId.IsValid() ||
        (item.type != NLS::Editor::AssetBrowserItemType::Model &&
            item.type != NLS::Editor::AssetBrowserItemType::Prefab))
    {
        return false;
    }

    // Reuse the same manifest, canonical sub-asset and freshness construction
    // as the real thumbnail request. A path-only or identity-only probe could
    // incorrectly suppress the fallback after an importer change.
    auto context = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
    context.assetDatabaseSnapshot = m_projectAssetDatabaseSnapshot;
    context.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
    const auto request = NLS::Editor::BuildAssetThumbnailRequestForItem(
        ProjectRootFromAssetsFolder(m_projectAssetFolder),
        item,
        AssetBrowserThumbnailRequestSize(m_thumbnailSize),
        context);
    if (!request ||
        request->kind != NLS::Editor::AssetThumbnailKind::PrefabPreview ||
        !request->residentPrefabPreviewSource.has_value())
    {
        const auto canonicalSubAssetKey =
            NLS::Editor::BuildCanonicalPrefabPreviewSubAssetKey(
                item.sourceAssetPath,
                item.subAssetKey);
        if (canonicalSubAssetKey.empty())
            return false;
        return m_residentPrefabPreviewRegistry->HasSnapshotForRuntimeCacheIdentity(
            NLS::Editor::BuildResidentPrefabRuntimeCacheIdentity(
                item.assetId.ToString(),
                canonicalSubAssetKey));
    }

    if (!request->residentPrefabPreviewSource->snapshot.expired())
        return true;

    // The first visible set can be built before the immutable database snapshot
    // is published. Identity-only suppression is safe here because this helper
    // only avoids redundant hot-cache work; generation still requires the exact
    // freshness fingerprint and falls back on mismatch.
    return m_residentPrefabPreviewRegistry->HasSnapshotForRuntimeCacheIdentity(
        request->residentPrefabPreviewSource->runtimeCacheIdentity);
}

bool AssetBrowser::ShouldHoldResidentPrefabThumbnailFallback(
    const NLS::Editor::AssetBrowserItem& item,
    const NLS::Editor::AssetThumbnailServiceResult* result) const
{
    if (!m_thumbnailFeatureConfig.residentPrefabPreview ||
        m_residentPrefabPreviewRegistry == nullptr ||
        (item.type != NLS::Editor::AssetBrowserItemType::Model &&
            item.type != NLS::Editor::AssetBrowserItemType::Prefab))
    {
        return false;
    }

    if (result != nullptr)
    {
        // A resident request is still provisional until it has a display image
        // or reaches an explicit terminal failure/fallback state.
        if (result->status != NLS::Editor::AssetThumbnailServiceStatus::Pending ||
            NLS::Editor::AssetBrowserThumbnailResultHasDisplayImage(*result))
        {
            return false;
        }
        return result->residentPreviewRequest ||
            m_residentPrefabPreviewRegistry->IsSceneRestoreInProgress() ||
            IsResidentPrefabPreviewAvailableForItem(item);
    }

    // The first grid draw happens before UpdateThumbnailGenerationScope queues
    // the request. Keep a loaded scene object in a stable loading state during
    // that one-frame gap instead of exposing the type icon.
    if (m_residentPrefabPreviewRegistry->IsSceneRestoreInProgress())
        return true;

    return IsResidentPrefabPreviewAvailableForItem(item);
}

bool AssetBrowser::LoadCachedThumbnailTexture(
			const std::string& normalizedPath)
{
	const auto foundColorSpace = m_thumbnailTextureColorSpacesByPath.find(normalizedPath);
	const auto colorSpace = foundColorSpace != m_thumbnailTextureColorSpacesByPath.end()
		? foundColorSpace->second
		: NLS::Render::TextureColorSpace::Linear;
	return LoadDecodedCachedThumbnailTexture(
		DecodeCachedThumbnailTexture(normalizedPath, colorSpace));
}

void AssetBrowser::MarkCachedThumbnailTextureUploadRetryableFailure(
	const std::string& normalizedPath)
{
	if (normalizedPath.empty())
		return;
	m_thumbnailTextureRetryAfterFrameByPath[normalizedPath] =
		m_thumbnailTextureFrameSerial + kAssetBrowserThumbnailTextureRetryDelayFrames;
}

bool AssetBrowser::LoadDecodedCachedThumbnailTexture(
	ThumbnailTextureDecodeResult result)
{
	const auto normalizedPath = std::move(result.normalizedPath);
		if (normalizedPath.empty() ||
			result.rgbaPixels.empty() ||
			result.width == 0u ||
			result.height == 0u ||
			!NLS::Editor::IsAssetBrowserCachedThumbnailTextureSizeAllowed(
				result.width,
				result.height,
				kMaxAssetBrowserCachedThumbnailTextureDimension) ||
			m_thumbnailTexturesByPath.find(normalizedPath) != m_thumbnailTexturesByPath.end() ||
			m_pendingThumbnailTextureUploadsByPath.find(normalizedPath) != m_pendingThumbnailTextureUploadsByPath.end() ||
			m_thumbnailTexturesFailedToLoad.find(normalizedPath) != m_thumbnailTexturesFailedToLoad.end())
	{
		if (!normalizedPath.empty() && result.rgbaPixels.empty())
		{
			m_thumbnailTexturesFailedToLoad.insert(normalizedPath);
		}
		return false;
	}

	auto* driver = NLS::Render::TryGetLocatedDriver();
	std::optional<NLS::Editor::AssetThumbnailAtlas::Allocation> atlasAllocation;
	const auto atlasSizeClass =
		NLS::Editor::AssetThumbnailAtlas::SizeClassForDimensions(
			result.width,
			result.height);
	if (m_thumbnailFeatureConfig.atlas &&
		driver != nullptr &&
		NLS::Render::DriverUIAccess::SupportsUiRgba8TextureAtlasRegionUploads(*driver) &&
		atlasSizeClass.has_value())
	{
		const auto bucketKey = std::string(
			result.colorSpace == NLS::Render::TextureColorSpace::SRGB
				? "srgb-rgba8-"
				: "linear-rgba8-") +
			std::to_string(*atlasSizeClass);
		auto allocationResult = m_thumbnailAtlas.Allocate(
			normalizedPath,
			result.width,
			result.height,
			bucketKey,
			m_thumbnailTextureFrameSerial);
		for (const auto& evictedKey : allocationResult.evictedKeys)
		{
			if (evictedKey != normalizedPath)
				ReleaseCachedThumbnailTexture(evictedKey);
		}
		atlasAllocation = std::move(allocationResult.allocation);
	}

		const size_t uploadByteCount = result.rgbaPixels.size();
		AssetBrowserArtifactTelemetryScope uploadTelemetry {
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTextureUploadEnqueue,
			std::chrono::steady_clock::now(),
				&normalizedPath,
				&uploadByteCount
		};
		if (driver == nullptr)
		{
			if (atlasAllocation.has_value())
				m_thumbnailAtlas.Release(normalizedPath);
			MarkCachedThumbnailTextureUploadRetryableFailure(normalizedPath);
			return false;
		}

		NLS::Render::DriverUIAccess::Rgba8TextureUploadRequest uploadRequest;
		uploadRequest.width = result.width;
		uploadRequest.height = result.height;
		uploadRequest.rgbaPixels = std::move(result.rgbaPixels);
		uploadRequest.debugName = normalizedPath;
		uploadRequest.colorSpace = result.colorSpace;
		if (atlasAllocation.has_value())
		{
			const uint32_t paddedWidth = result.width + NLS::Editor::AssetThumbnailAtlas::kGutter * 2u;
			const uint32_t paddedHeight = result.height + NLS::Editor::AssetThumbnailAtlas::kGutter * 2u;
			std::vector<uint8_t> paddedPixels(
				static_cast<size_t>(paddedWidth) * static_cast<size_t>(paddedHeight) * 4u,
				0u);
			for (uint32_t y = 0u; y < paddedHeight; ++y)
			{
				const uint32_t sourceY = (std::min)(
					result.height - 1u,
					y < NLS::Editor::AssetThumbnailAtlas::kGutter
						? 0u
						: y - NLS::Editor::AssetThumbnailAtlas::kGutter);
				for (uint32_t x = 0u; x < paddedWidth; ++x)
				{
					const uint32_t sourceX = (std::min)(
						result.width - 1u,
						x < NLS::Editor::AssetThumbnailAtlas::kGutter
							? 0u
							: x - NLS::Editor::AssetThumbnailAtlas::kGutter);
					const auto sourceIndex =
						(static_cast<size_t>(sourceY) * result.width + sourceX) * 4u;
					const auto targetIndex =
						(static_cast<size_t>(y) * paddedWidth + x) * 4u;
					std::copy_n(uploadRequest.rgbaPixels.data() + sourceIndex, 4u, paddedPixels.data() + targetIndex);
				}
			}
			uploadRequest.width = paddedWidth;
			uploadRequest.height = paddedHeight;
			uploadRequest.rgbaPixels = std::move(paddedPixels);
			uploadRequest.atlasPageKey = atlasAllocation->pageKey;
			uploadRequest.atlasPageSize = NLS::Editor::AssetThumbnailAtlas::kPageSize;
			uploadRequest.atlasX = atlasAllocation->x - NLS::Editor::AssetThumbnailAtlas::kGutter;
			uploadRequest.atlasY = atlasAllocation->y - NLS::Editor::AssetThumbnailAtlas::kGutter;
		}
		const uint64_t requestId = NLS::Render::DriverUIAccess::RequestUiRgba8TextureUpload(
			*driver,
			std::move(uploadRequest));
		if (requestId == 0u)
		{
			if (atlasAllocation.has_value())
				m_thumbnailAtlas.Release(normalizedPath);
			MarkCachedThumbnailTextureUploadRetryableFailure(normalizedPath);
			return false;
		}
		m_thumbnailTextureRetryAfterFrameByPath.erase(normalizedPath);

		m_pendingThumbnailTextureUploadsByPath[normalizedPath] = {
			requestId,
			result.width,
			result.height,
			std::move(atlasAllocation)
		};
		return true;
	}

AssetBrowser::ThumbnailTextureDecodeResult
AssetBrowser::DecodeCachedThumbnailTexture(
	std::string normalizedPath,
	const NLS::Render::TextureColorSpace colorSpace)
{
	ThumbnailTextureDecodeResult result;
	result.normalizedPath = std::move(normalizedPath);
	result.colorSpace = colorSpace;
	size_t decodeByteCount = 0u;
	AssetBrowserArtifactTelemetryScope decodeTelemetry {
		NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTextureDecode,
		std::chrono::steady_clock::now(),
		&result.normalizedPath,
		&decodeByteCount
	};
	if (result.normalizedPath.empty())
		return result;

	try
	{
		// The async standalone and Atlas upload paths both use top-left UVs.
		// Preserve PNG row order instead of applying the legacy TextureLoader flip.
		const auto separator = result.normalizedPath.rfind('#');
		if (separator == std::string::npos)
			return result;
		std::vector<uint8_t> encodedBlob;
		if (!NLS::Editor::ReadAssetThumbnailPackEntryBlob(
				std::filesystem::path(result.normalizedPath.substr(0, separator)),
				result.normalizedPath.substr(separator + 1u),
				encodedBlob) ||
			encodedBlob.empty())
			return result;
		NLS::Image image(encodedBlob.data(), encodedBlob.size(), false);
		const auto* source = image.GetData();
		const auto width = image.GetWidth();
		const auto height = image.GetHeight();
		const auto channels = image.GetChannels();
		if (source == nullptr || width <= 0 || height <= 0 || channels <= 0 || channels > 4)
			return result;

		result.width = static_cast<uint32_t>(width);
		result.height = static_cast<uint32_t>(height);
		if (!NLS::Editor::IsAssetBrowserCachedThumbnailTextureSizeAllowed(
				result.width,
				result.height,
				kMaxAssetBrowserCachedThumbnailTextureDimension))
		{
			result.width = 0u;
			result.height = 0u;
			return result;
		}

		const auto pixelCount = static_cast<size_t>(result.width) * static_cast<size_t>(result.height);
		result.rgbaPixels.resize(pixelCount * 4u, 255u);
		for (size_t pixel = 0u; pixel < pixelCount; ++pixel)
		{
			const auto sourceIndex = pixel * static_cast<size_t>(channels);
			const auto targetIndex = pixel * 4u;
			switch (channels)
			{
			case 1:
				result.rgbaPixels[targetIndex + 0u] = source[sourceIndex + 0u];
				result.rgbaPixels[targetIndex + 1u] = source[sourceIndex + 0u];
				result.rgbaPixels[targetIndex + 2u] = source[sourceIndex + 0u];
				break;
			case 2:
				result.rgbaPixels[targetIndex + 0u] = source[sourceIndex + 0u];
				result.rgbaPixels[targetIndex + 1u] = source[sourceIndex + 0u];
				result.rgbaPixels[targetIndex + 2u] = source[sourceIndex + 0u];
				result.rgbaPixels[targetIndex + 3u] = source[sourceIndex + 1u];
				break;
			case 3:
				result.rgbaPixels[targetIndex + 0u] = source[sourceIndex + 0u];
				result.rgbaPixels[targetIndex + 1u] = source[sourceIndex + 1u];
				result.rgbaPixels[targetIndex + 2u] = source[sourceIndex + 2u];
				break;
			case 4:
				result.rgbaPixels[targetIndex + 0u] = source[sourceIndex + 0u];
				result.rgbaPixels[targetIndex + 1u] = source[sourceIndex + 1u];
				result.rgbaPixels[targetIndex + 2u] = source[sourceIndex + 2u];
				result.rgbaPixels[targetIndex + 3u] = source[sourceIndex + 3u];
				break;
			default:
				result.rgbaPixels.clear();
				break;
			}
		}
	}
	catch (const std::bad_alloc&)
	{
		result.rgbaPixels.clear();
		result.width = 0u;
		result.height = 0u;
	}
	catch (...)
	{
		result.rgbaPixels.clear();
		result.width = 0u;
		result.height = 0u;
	}
	decodeByteCount = result.rgbaPixels.size();
	return result;
}

void AssetBrowser::QueueCachedThumbnailTextureLoad(
	const std::filesystem::path& imagePath,
	const NLS::Render::TextureColorSpace colorSpace)
{
	if (imagePath.empty())
		return;

    const auto normalizedPath = imagePath.lexically_normal().generic_string();
    if (normalizedPath.empty() || ResolvePublishedThumbnail(normalizedPath).textureHandle)
        return;
    m_thumbnailTextureColorSpacesByPath.insert_or_assign(normalizedPath, colorSpace);
    const bool loadedOrUploading = m_thumbnailTexturesByPath.contains(normalizedPath) || m_pendingThumbnailTextureUploadsByPath.contains(normalizedPath);
    if (loadedOrUploading || m_thumbnailTexturesQueuedForLoad.contains(normalizedPath) || m_thumbnailTexturesFailedToLoad.contains(normalizedPath))
        return;
    if (const auto retry = m_thumbnailTextureRetryAfterFrameByPath.find(normalizedPath);
        retry != m_thumbnailTextureRetryAfterFrameByPath.end())
    {
        if (m_thumbnailTextureFrameSerial < retry->second)
            return;
        m_thumbnailTextureRetryAfterFrameByPath.erase(retry);
    }

    m_thumbnailTextureLoadQueue.push_back(normalizedPath);
    m_thumbnailTexturesQueuedForLoad.insert(normalizedPath);
}

void AssetBrowser::PumpQueuedCachedThumbnailTextureLoads(const size_t maxDecodeStartsPerFrame)
{
	ConsumeCompletedCachedThumbnailTextureDecodes();
	StartQueuedCachedThumbnailTextureDecodes(maxDecodeStartsPerFrame);
}

void AssetBrowser::StartQueuedCachedThumbnailTextureDecodes(const size_t maxDecodeStartsPerFrame)
{
	if (m_thumbnailTextureLoadQueue.empty())
		return;

	const std::string telemetryPath = m_selectedProjectFolder + "|texture-pump-start-decodes";
	const size_t telemetryItemCount = m_thumbnailTextureLoadQueue.size() + m_thumbnailTextureDecodes.size();
	AssetBrowserArtifactTelemetryScope startTelemetry {
		NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpStartDecodes,
		std::chrono::steady_clock::now(),
		&telemetryPath,
		&telemetryItemCount,
		kAssetBrowserThumbnailUiDrawTelemetryMinimum
	};
	const auto startBudget = NLS::Editor::AssetBrowserThumbnailTextureDecodeStartBudget(
		m_thumbnailTextureDecodes.size(),
		kMaxAssetBrowserThumbnailTextureDecodesInFlight);
	if (startBudget == 0u)
		return;

	std::vector<std::string> candidates;
	{
		const std::string selectTelemetryPath = m_selectedProjectFolder + "|texture-pump-select-decodes";
		const size_t selectTelemetryItemCount = m_thumbnailTextureLoadQueue.size();
		AssetBrowserArtifactTelemetryScope selectTelemetry {
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpSelectDecodeCandidates,
			std::chrono::steady_clock::now(),
			&selectTelemetryPath,
			&selectTelemetryItemCount,
			kAssetBrowserThumbnailUiDrawTelemetryMinimum
		};
		candidates = NLS::Editor::SelectAssetBrowserThumbnailTextureDecodeCandidates(
				m_thumbnailTextureLoadQueue,
				[this](const std::string& key)
				{
					return m_thumbnailTexturesByPath.find(key) != m_thumbnailTexturesByPath.end();
				},
				m_thumbnailTexturesDecoding,
				std::min({ kMaxAssetBrowserThumbnailTextureLoadsPerFrame, maxDecodeStartsPerFrame, startBudget }));
	}
	{
		const std::string scheduleTelemetryPath = m_selectedProjectFolder + "|texture-pump-schedule-decodes";
		const size_t scheduleTelemetryItemCount = candidates.size();
		AssetBrowserArtifactTelemetryScope scheduleTelemetry {
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpScheduleDecodeJobs,
			std::chrono::steady_clock::now(),
			&scheduleTelemetryPath,
			&scheduleTelemetryItemCount,
			kAssetBrowserThumbnailUiDrawTelemetryMinimum
		};
		for (const auto& key : candidates)
		{
			m_thumbnailTexturesDecoding.insert(key);
            const auto foundColorSpace = m_thumbnailTextureColorSpacesByPath.find(key);
            const auto colorSpace = foundColorSpace != m_thumbnailTextureColorSpacesByPath.end() ? foundColorSpace->second : NLS::Render::TextureColorSpace::Linear;
            try
            {
                const auto* icon = FindVisibleFileIcon(key);
                const bool fileIcon = icon != nullptr;
                auto job = fileIcon ? ScheduleAssetBrowserJobFuture(
                                          "AssetBrowser.ReadFileIcon",
                                          [key, colorSpace, source = *icon, project = ProjectRootFromAssetsFolder(m_projectAssetFolder)]
                                          {
                                              ThumbnailTextureDecodeResult result;
                                              result.normalizedPath = key;
                                              result.colorSpace = colorSpace;
                                              if (auto image = NLS::Editor::ReadAssetFileIcon(project, source))
                                              {
                                                  result.width = image->width;
                                                  result.height = image->height;
                                                  result.rgbaPixels = std::move(image->pixels);
                                              }
                                              return result;
                                          }) :
                                      ScheduleAssetBrowserJobFuture(
                                          "AssetBrowser.DecodeCachedThumbnailTexture",
                                          [key, colorSpace]
                                          {
                                              return DecodeCachedThumbnailTexture(key, colorSpace);
                                          });
                m_thumbnailTextureDecodes.push_back({key, colorSpace, std::move(job)});
            }
            catch (...)
            {
                m_thumbnailTexturesDecoding.erase(key);
                m_thumbnailTexturesQueuedForLoad.erase(key);
            }
        }
    }

    // Keep the deduplication marker until completion, but never select an in-flight job twice.
    const auto finishedOrStarted = [this](const auto& key)
    {
        return !m_thumbnailTexturesQueuedForLoad.contains(key) || m_thumbnailTexturesDecoding.contains(key) || m_thumbnailTexturesByPath.contains(key) || m_thumbnailTexturesFailedToLoad.contains(key);
    };
    std::erase_if(m_thumbnailTextureLoadQueue, finishedOrStarted);
}

void AssetBrowser::ConsumeCompletedCachedThumbnailTextureDecodes()
{
	const auto pumpBegin = std::chrono::steady_clock::now();
	const std::string consumeTelemetryPath = m_selectedProjectFolder + "|texture-pump-consume";
	const size_t consumeTelemetryItemCount =
		m_pendingThumbnailTextureUploadsByPath.size() + m_thumbnailTextureDecodes.size();
	AssetBrowserArtifactTelemetryScope consumeTelemetry {
		NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpConsumeCompleted,
		pumpBegin,
		&consumeTelemetryPath,
		&consumeTelemetryItemCount,
		kAssetBrowserThumbnailUiDrawTelemetryMinimum
	};
		size_t completedUploadsPublishedThisFrame = 0u;
		size_t queuedUploadsThisFrame = 0u;
		size_t deferredReadyUploadsThisFrame = 0u;
		std::string deferredReadyUploadTelemetryPath;
        const size_t uploadBudget = IsAssetBrowserUiFeedbackPriorityActive() ? kMaxAssetBrowserInteractiveThumbnailTextureUploadsPerFrame : kMaxAssetBrowserThumbnailTextureUploadsPerFrame;
        const size_t completedPublishBudget = kMaxAssetBrowserThumbnailTextureLoadsPerFrame;
        size_t pendingUploadsPolledThisFrame = 0u;
		const size_t pendingUploadPollBudget = IsAssetBrowserInteractive()
			? kMaxAssetBrowserInteractiveThumbnailTextureUploadPollsPerFrame
			: kMaxAssetBrowserThumbnailTextureUploadPollsPerFrame;
		if (!m_pendingThumbnailTextureUploadsByPath.empty())
		{
			auto* driver = NLS::Render::TryGetLocatedDriver();
		{
			const std::string pollTelemetryPath = m_selectedProjectFolder + "|texture-pump-pending-uploads";
			const size_t pollTelemetryItemCount = m_pendingThumbnailTextureUploadsByPath.size();
			AssetBrowserArtifactTelemetryScope pollTelemetry {
				NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpPendingUploadPoll,
				std::chrono::steady_clock::now(),
				&pollTelemetryPath,
				&pollTelemetryItemCount,
				kAssetBrowserThumbnailUiDrawTelemetryMinimum
			};
				auto iterator = m_nextPendingThumbnailTextureUploadPollPath.empty()
					? m_pendingThumbnailTextureUploadsByPath.begin()
					: m_pendingThumbnailTextureUploadsByPath.find(m_nextPendingThumbnailTextureUploadPollPath);
				if (iterator == m_pendingThumbnailTextureUploadsByPath.end())
					iterator = m_pendingThumbnailTextureUploadsByPath.begin();
				for (; driver != nullptr && iterator != m_pendingThumbnailTextureUploadsByPath.end();)
			{
				const auto elapsedMicroseconds = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - pumpBegin).count());
					if (!NLS::Editor::ShouldContinueAssetBrowserThumbnailTextureUploads({
							completedUploadsPublishedThisFrame,
							completedPublishBudget,
							pendingUploadsPolledThisFrame,
							pendingUploadPollBudget,
							elapsedMicroseconds,
							kMaxAssetBrowserThumbnailTextureUploadMicrosecondsPerFrame }))
					{
						break;
					}

					const std::string normalizedPath = iterator->first;
					const auto pendingUpload = iterator->second;
					const bool atlasUpload = pendingUpload.atlasAllocation.has_value();
					++pendingUploadsPolledThisFrame;
					decltype(NLS::Render::DriverUIAccess::ConsumeUiRgba8TextureUploadResult(
						*driver,
						pendingUpload.requestId)) result;
					{
						const size_t pendingUploadCount = m_pendingThumbnailTextureUploadsByPath.size();
						AssetBrowserArtifactTelemetryScope consumeResultTelemetry {
							NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpPendingUploadConsumeResult,
							std::chrono::steady_clock::now(),
							&normalizedPath,
							&pendingUploadCount
						};
						result = NLS::Render::DriverUIAccess::ConsumeUiRgba8TextureUploadResult(
							*driver,
							pendingUpload.requestId);
					}
					if (!result.ready)
					{
						++iterator;
						continue;
					}

				if (!result.success || result.texture == nullptr || result.textureView == nullptr ||
				!NLS::Render::TryGetLocatedDriver())
				{
					if (atlasUpload)
						m_thumbnailAtlas.Release(normalizedPath);
					MarkCachedThumbnailTextureUploadRetryableFailure(normalizedPath);
					iterator = m_pendingThumbnailTextureUploadsByPath.erase(iterator);
					continue;
				}

				const size_t uploadByteCount =
					static_cast<size_t>(pendingUpload.width) *
					static_cast<size_t>(pendingUpload.height) *
					4u;
				void* textureId = nullptr;
					{
						AssetBrowserArtifactTelemetryScope resolveUploadTelemetry {
							NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTextureUploadResolveUiId,
							std::chrono::steady_clock::now(),
							&normalizedPath,
							&uploadByteCount
						};
						AssetBrowserArtifactTelemetryScope resolveUiIdTelemetry {
							NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpPendingUploadResolveUiId,
							std::chrono::steady_clock::now(),
							&normalizedPath,
							&uploadByteCount
						};
						if (atlasUpload)
						{
							const auto& allocation = *pendingUpload.atlasAllocation;
							auto& page = m_thumbnailAtlasPagesByKey[allocation.pageKey];
							if (page.textureView == nullptr || page.textureView != result.textureView)
							{
								if (page.textureView != nullptr &&
									NLS::Render::TryGetLocatedDriver())
								{
									ReleaseThumbnailView(page.textureView);
								}
								page.texture = result.texture;
								page.textureView = result.textureView;
								page.textureId = nullptr;
                            page.pageSize = NLS::Editor::AssetThumbnailAtlas::kPageSize;
                            page.pageGeneration = allocation.pageGeneration;
							// A recreated atlas page invalidates every cached tile that referenced the old page generation,
							// even when this particular upload belongs to an off-screen item.
                            MarkContentDirty();
							}
							if (page.textureView != nullptr && page.textureId == nullptr)
								page.textureId = RegisterThumbnailView(page.textureView);
							textureId = page.textureId;
						}
						else
						{
							textureId = RegisterThumbnailView(result.textureView);
						}
					}
					if (textureId == nullptr)
				{
					if (atlasUpload)
						m_thumbnailAtlas.Release(normalizedPath);
					ReleaseThumbnailView(result.textureView);
					MarkCachedThumbnailTextureUploadRetryableFailure(normalizedPath);
					iterator = m_pendingThumbnailTextureUploadsByPath.erase(iterator);
					continue;
				}

					std::unique_ptr<NLS::Render::Texture2D> texture;
					if (!atlasUpload)
					{
						AssetBrowserArtifactTelemetryScope wrapTextureTelemetry {
							NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpPendingUploadWrapTexture,
							std::chrono::steady_clock::now(),
							&normalizedPath,
							&uploadByteCount
						};
						texture = NLS::Render::Texture2D::WrapExternal(
							result.texture,
							result.width,
						result.height);
					}
				if (!atlasUpload && texture == nullptr)
				{
					m_thumbnailAtlas.Release(normalizedPath);
					ReleaseThumbnailView(result.textureView);
					MarkCachedThumbnailTextureUploadRetryableFailure(normalizedPath);
					iterator = m_pendingThumbnailTextureUploadsByPath.erase(iterator);
					continue;
				}

					if (!atlasUpload)
					{
						texture->firstFilter = NLS::Render::ETextureFilteringMode::LINEAR;
						texture->secondFilter = NLS::Render::ETextureFilteringMode::LINEAR;
						texture->bitsPerPixel = 4u;
					}
					{
						AssetBrowserArtifactTelemetryScope cachePublishTelemetry {
							NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpPendingUploadCachePublish,
							std::chrono::steady_clock::now(),
							&normalizedPath,
							&uploadByteCount
						};
						ThumbnailTextureCacheEntry cacheEntry;
						cacheEntry.texture = texture.release();
						cacheEntry.textureView = atlasUpload ? nullptr : std::move(result.textureView);
						cacheEntry.textureId = textureId;
						cacheEntry.width = pendingUpload.width;
						cacheEntry.height = pendingUpload.height;
						cacheEntry.atlas = atlasUpload;
                        if (atlasUpload)
                        {
                            cacheEntry.atlasPageKey = pendingUpload.atlasAllocation->pageKey;
                            cacheEntry.atlasPageGeneration = pendingUpload.atlasAllocation->pageGeneration;
                            cacheEntry.uv = pendingUpload.atlasAllocation->uv;
                        }
                        auto [stored, inserted] = m_thumbnailTexturesByPath.emplace(normalizedPath, std::move(cacheEntry));
                        if (inserted && !atlasUpload)
                            stored->second.lruPosition = m_thumbnailTextureLru.insert(m_thumbnailTextureLru.end(), normalizedPath);
                        m_pickerIcons.Notify(normalizedPath);
                        const bool visible = m_visibleThumbnailImagePaths.contains(normalizedPath);
                        if (visible && !m_gridThumbnailSlots.empty() && !m_visibleFileIcons.contains(normalizedPath) && !m_projectBrowserInlineRename.active)
                            m_uploadedThumbnailPaths.insert(normalizedPath);
                        else if (visible)
                            MarkContentDirty();
							m_thumbnailTextureRetryAfterFrameByPath.erase(normalizedPath);
							iterator = m_pendingThumbnailTextureUploadsByPath.erase(iterator);
						}
					++completedUploadsPublishedThisFrame;
				}
				m_nextPendingThumbnailTextureUploadPollPath =
					iterator != m_pendingThumbnailTextureUploadsByPath.end()
						? iterator->first
						: std::string {};
			}
		}
		else
		{
			m_nextPendingThumbnailTextureUploadPollPath.clear();
		}
	{
		const std::string readyTelemetryPath = m_selectedProjectFolder + "|texture-pump-ready-decodes";
		const size_t readyTelemetryItemCount = m_thumbnailTextureDecodes.size();
		AssetBrowserArtifactTelemetryScope readyTelemetry {
			NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpReadyDecodePoll,
			std::chrono::steady_clock::now(),
			&readyTelemetryPath,
			&readyTelemetryItemCount,
			kAssetBrowserThumbnailUiDrawTelemetryMinimum
		};
		for (auto iterator = m_thumbnailTextureDecodes.begin(); iterator != m_thumbnailTextureDecodes.end();)
		{
            if (!iterator->future.valid())
            {
                m_thumbnailTexturesQueuedForLoad.erase(iterator->normalizedPath);
                m_thumbnailTexturesDecoding.erase(iterator->normalizedPath);
                iterator = m_thumbnailTextureDecodes.erase(iterator);
                continue;
            }

            if (iterator->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            {
                ++iterator;
                continue;
            }

            const auto elapsedMicroseconds = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                                       std::chrono::steady_clock::now() - pumpBegin)
                                                                       .count());
            if (!NLS::Editor::ShouldContinueAssetBrowserThumbnailTextureUploads({queuedUploadsThisFrame,
                                                                                 uploadBudget,
                                                                                 0u,
                                                                                 0u,
                                                                                 elapsedMicroseconds,
                                                                                 kMaxAssetBrowserThumbnailTextureUploadMicrosecondsPerFrame}))
            {
                ++deferredReadyUploadsThisFrame;
                if (deferredReadyUploadTelemetryPath.empty())
                    deferredReadyUploadTelemetryPath = iterator->normalizedPath;
                ++iterator;
                continue;
            }

            ThumbnailTextureDecodeResult result;
            try
            {
                result = iterator->future.get();
            }
            catch (const std::bad_alloc&)
            {
                result.normalizedPath = iterator->normalizedPath;
                result.colorSpace = iterator->colorSpace;
            }
            catch (...)
            {
                result.normalizedPath = iterator->normalizedPath;
                result.colorSpace = iterator->colorSpace;
            }
            const auto normalizedPath = result.normalizedPath;
            if (!IsThumbnailImageRequested(normalizedPath))
            {
                m_thumbnailTexturesRetryAfterDecode.erase(normalizedPath);
                m_thumbnailTextureColorSpacesByPath.erase(normalizedPath);
                m_thumbnailTexturesQueuedForLoad.erase(normalizedPath);
                m_thumbnailTexturesDecoding.erase(normalizedPath);
                iterator = m_thumbnailTextureDecodes.erase(iterator);
                continue;
            }
            const auto colorSpace = result.colorSpace;
            bool retryCommittedFreshImage = false;
            {
                const size_t loadByteCount = result.rgbaPixels.size();
                AssetBrowserArtifactTelemetryScope loadTelemetry{
                    NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTexturePumpReadyDecodeLoad,
                    std::chrono::steady_clock::now(),
                    &normalizedPath,
                    &loadByteCount,
                    kAssetBrowserThumbnailUiDrawTelemetryMinimum};
                const bool loaded = LoadDecodedCachedThumbnailTexture(std::move(result));
                if (loaded)
                {
                    ++queuedUploadsThisFrame;
                    m_thumbnailTexturesRetryAfterDecode.erase(normalizedPath);
                }
                else if (m_thumbnailTexturesRetryAfterDecode.erase(normalizedPath) > 0u)
                {
                    retryCommittedFreshImage = true;
                }
            }
            m_thumbnailTexturesQueuedForLoad.erase(normalizedPath);
            m_thumbnailTexturesDecoding.erase(normalizedPath);
            if (retryCommittedFreshImage)
            {
                // A Fresh completion can race a decode that started before the
                // atomic PNG commit. Retry that path once against the committed file.
                m_thumbnailTexturesFailedToLoad.erase(normalizedPath);
                std::erase(m_thumbnailTextureLoadQueue, normalizedPath);
                QueueCachedThumbnailTextureLoad(normalizedPath, colorSpace);
            }
            iterator = m_thumbnailTextureDecodes.erase(iterator);
        }
    }
    if (deferredReadyUploadsThisFrame > 0u)
    {
        NLS::Core::RecordArtifactLoadTelemetry({NLS::Core::ArtifactLoadTelemetryStage::ThumbnailTextureUploadDeferred,
                                                std::chrono::microseconds(0),
                                                deferredReadyUploadsThisFrame,
                                                deferredReadyUploadTelemetryPath});
    }
}

void AssetBrowser::StartCurrentFolderItemsRefresh(
	const std::filesystem::path& projectRoot,
	std::string selectedFolder,
	NLS::Editor::AssetBrowserBuildOptions buildOptions)
{
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::StartCurrentFolderItemsRefresh");
	CurrentFolderItemsRefreshRequest request;
    request.databaseSnapshot = m_projectAssetDatabaseSnapshot;
    request.snapshotIndex = m_projectAssetSubAssetSnapshotIndex;
    request.key.projectRoot = projectRoot.lexically_normal();
	request.key.selectedFolder = std::move(selectedFolder);
	request.key.databaseSnapshotIdentity = request.databaseSnapshot.get();
    request.key.snapshotIndexIdentity = request.snapshotIndex.get();
    request.key.sourceStateIdentity = std::make_shared<const uint8_t>(0u);
	request.key.buildOptions = std::move(buildOptions);
	m_projectDisplayItemsDirty = false;
	const auto disposition = NLS::Editor::QueueAssetBrowserLatestRequest(
		m_currentFolderItemsRefreshCoordinator,
		request.key);
	if (disposition == NLS::Editor::AssetBrowserLatestRequestDisposition::ActiveUnchanged)
	{
		m_pendingCurrentFolderItemsRefresh.reset();
		return;
	}
	m_pendingCurrentFolderItemsRefresh = std::move(request);
	if (disposition == NLS::Editor::AssetBrowserLatestRequestDisposition::StartNow)
		StartNextCurrentFolderItemsRefresh();
}

void AssetBrowser::StartNextCurrentFolderItemsRefresh()
{
	if (m_currentFolderItemsRefresh.has_value() || !m_pendingCurrentFolderItemsRefresh.has_value())
		return;
	const auto activatedKey = NLS::Editor::ActivateAssetBrowserLatestRequest(
		m_currentFolderItemsRefreshCoordinator);
	if (!activatedKey.has_value() || !(m_pendingCurrentFolderItemsRefresh->key == *activatedKey))
		return;
	auto request = std::move(*m_pendingCurrentFolderItemsRefresh);
	m_pendingCurrentFolderItemsRefresh.reset();
	NLS::Editor::BeginAssetBrowserAsyncRefresh(m_currentFolderItemsRefreshState);

	try
	{
		m_currentFolderItemsRefresh = CurrentFolderItemsRefresh {
				request.key,
				ScheduleAssetBrowserJobFuture(
					"AssetBrowser.CurrentFolderItemsRefresh",
					[request = std::move(request)]() mutable
			{
					CurrentFolderItemsRefresh::Result result;
					const auto context = std::string("Asset Browser folder refresh failed for folder \"") +
						request.key.selectedFolder + "\".";
					try
					{
						auto rootBuildOptions = request.key.buildOptions;
						rootBuildOptions.includeGeneratedSubAssets = false;
						rootBuildOptions.expandedSourceAssets.clear();
						rootBuildOptions.searchQuery.clear();
						rootBuildOptions.typeFilter = NLS::Editor::AssetBrowserItemType::All;
						rootBuildOptions.labels.clear();
						rootBuildOptions.importLogFilter = 0;
						const bool searchActive = NLS::Editor::AssetBrowserSearchQueryIsActive(
							request.key.buildOptions);
						std::vector<NLS::Editor::AssetBrowserItem> rootItems;
						if (searchActive && request.key.buildOptions.searchScope == NLS::Editor::AssetBrowserSearchScope::Packages)
							rootItems = NLS::Editor::BuildPackageAssetItems(request.key.projectRoot, rootBuildOptions);
						else if (searchActive)
						{
							if (request.key.buildOptions.searchScope ==
								NLS::Editor::AssetBrowserSearchScope::All)
							{
								rootItems = NLS::Editor::BuildRecursiveFolderAssetItems(
									request.key.projectRoot,
									std::vector<std::string>{"Assets"},
									request.databaseSnapshot.get(),
									request.key.buildOptions);
								auto packageItems = NLS::Editor::BuildPackageAssetItems(
									request.key.projectRoot, rootBuildOptions);
								rootItems.insert(rootItems.end(),
									std::make_move_iterator(packageItems.begin()),
									std::make_move_iterator(packageItems.end()));
								rootItems = NLS::Editor::FilterAssetBrowserItems(
									rootItems, request.key.buildOptions);
							}
							else
							{
							const bool allAssets = request.key.buildOptions.searchScope ==
								NLS::Editor::AssetBrowserSearchScope::AllAssets;
							rootItems = NLS::Editor::BuildRecursiveFolderAssetItems(
								request.key.projectRoot,
								allAssets ? std::vector<std::string>{"Assets"}
									: (request.key.buildOptions.searchFolders.empty()
										? std::vector<std::string>{request.key.selectedFolder}
										: request.key.buildOptions.searchFolders),
								request.databaseSnapshot.get(),
								request.key.buildOptions);
							}
						}
						else if (!request.key.buildOptions.twoColumnLayout)
						{
							rootItems = NLS::Editor::BuildRecursiveFolderAssetItems(
								request.key.projectRoot,
								std::vector<std::string>{"Assets"},
								request.databaseSnapshot.get(),
								rootBuildOptions);
						}
						else
							rootItems = NLS::Editor::BuildCurrentFolderAssetItems(
								request.key.projectRoot,
								request.key.selectedFolder,
								request.databaseSnapshot.get(),
								rootBuildOptions);
                        result.bundle = NLS::Editor::BuildAssetBrowserPresentationBundle(
                            std::move(rootItems),
                            request.snapshotIndex.get(),
                            request.key.buildOptions);
                    }
					catch (const std::exception& exception)
					{
						result.diagnostic = context + " " + exception.what();
					}
					catch (...)
					{
						result.diagnostic = context + " Unknown error.";
					}
					return result;
				})
		};
	}
	catch (const std::exception& exception)
	{
		const auto diagnostic = std::string("Asset Browser folder items refresh failed to start for folder \"") +
			activatedKey->selectedFolder + "\": " + exception.what();
		(void)NLS::Editor::CompleteAssetBrowserLatestRequest(
			m_currentFolderItemsRefreshCoordinator,
			*activatedKey);
		NLS::Editor::FailAssetBrowserAsyncRefresh(m_currentFolderItemsRefreshState, diagnostic);
		NLS_LOG_ERROR(diagnostic);
		StartNextCurrentFolderItemsRefresh();
	}
	catch (...)
	{
		const auto diagnostic = std::string("Asset Browser folder items refresh failed to start for folder \"") +
			activatedKey->selectedFolder + "\": unknown error.";
		(void)NLS::Editor::CompleteAssetBrowserLatestRequest(
			m_currentFolderItemsRefreshCoordinator,
			*activatedKey);
		NLS::Editor::FailAssetBrowserAsyncRefresh(m_currentFolderItemsRefreshState, diagnostic);
		NLS_LOG_ERROR(diagnostic);
		StartNextCurrentFolderItemsRefresh();
	}
}

void AssetBrowser::PumpCurrentFolderItemsRefresh()
{
	if (!m_currentFolderItemsRefresh.has_value())
		return;
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PumpCurrentFolderItemsRefresh");

	auto& refresh = *m_currentFolderItemsRefresh;
	const auto completedKey = refresh.key;
	CurrentFolderItemsRefresh::Result result;
	if (!refresh.future.valid())
	{
		result.diagnostic = std::string("Asset Browser folder refresh future became invalid for folder \"") +
			completedKey.selectedFolder + "\".";
	}
	else if (refresh.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;
	else try
	{
		result = refresh.future.get();
	}
	catch (const std::exception& exception)
	{
		result.diagnostic = std::string("Asset Browser folder refresh worker failed for folder \"") +
			completedKey.selectedFolder + "\": " + exception.what();
	}
	catch (...)
	{
		result.diagnostic = std::string("Asset Browser folder refresh worker failed for folder \"") +
			completedKey.selectedFolder + "\": unknown error.";
	}
	m_currentFolderItemsRefresh.reset();
	const auto completion = NLS::Editor::CompleteAssetBrowserLatestRequest(
		m_currentFolderItemsRefreshCoordinator,
		completedKey);
	if (completion.publish && !result.diagnostic.empty())
	{
		NLS::Editor::FailAssetBrowserAsyncRefresh(
			m_currentFolderItemsRefreshState,
			result.diagnostic);
		NLS_LOG_ERROR(result.diagnostic);
	}
	else if (completion.publish)
	{
		NLS::Editor::CompleteAssetBrowserAsyncRefresh(m_currentFolderItemsRefreshState);
		++m_projectAssetPresentationGeneration;
		m_unfilteredCurrentFolderItems = std::move(result.bundle.rootItems);
		m_currentFolderItems = std::move(result.bundle.visibleItems);
		m_projectDisplayItems = std::move(result.bundle.displayItems);
		m_projectDisplayItemsDirty = false;
		m_thumbnailGenerationScopeDirty = true;
		m_pendingThumbnailScopeItems.clear();
		m_pendingThumbnailScopeOffset = 0u;
		m_pendingThumbnailRequestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
		m_pendingThumbnailRequestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
		m_thumbnailScopeBuildInProgress = false;
	}
	StartNextCurrentFolderItemsRefresh();
}

void AssetBrowser::StartProjectFolderTreeRefresh(
	const std::filesystem::path& projectRoot,
	NLS::Editor::AssetBrowserFolderTreeBuildOptions treeOptions)
{
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::StartProjectFolderTreeRefresh");
	DiscardProjectFolderTreeRefresh();
	const auto generation = ++m_projectFolderTreeRefreshGeneration;
	const auto normalizedRoot = projectRoot.lexically_normal();
	const auto selectedFolder = treeOptions.selectedFolder;

	try
	{
		m_projectFolderTreeRefresh = ProjectFolderTreeRefresh {
				generation,
				normalizedRoot,
				selectedFolder,
				ScheduleAssetBrowserJobFuture(
					"AssetBrowser.ProjectFolderTreeRefresh",
					[normalizedRoot, treeOptions = std::move(treeOptions)]() mutable
					{
						return NLS::Editor::BuildProjectAssetFolderTree(
							normalizedRoot,
						treeOptions);
				})
		};
	}
	catch (const std::exception& exception)
	{
		DiscardProjectFolderTreeRefresh();
		NLS_LOG_ERROR(std::string("Asset Browser folder tree refresh failed to start: ") + exception.what());
	}
	catch (...)
	{
		DiscardProjectFolderTreeRefresh();
		NLS_LOG_ERROR("Asset Browser folder tree refresh failed to start.");
	}
}

void AssetBrowser::PumpProjectFolderTreeRefresh()
{
	if (!m_projectFolderTreeRefresh.has_value())
		return;
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PumpProjectFolderTreeRefresh");

	auto& refresh = *m_projectFolderTreeRefresh;
	if (!refresh.future.valid())
	{
		m_projectFolderTreeRefresh.reset();
		return;
	}
	if (refresh.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	NLS::Editor::AssetBrowserFolderNode tree;
	try
	{
		tree = refresh.future.get();
	}
	catch (...)
	{
		tree = {};
	}

	const bool stillCurrent =
		refresh.generation == m_projectFolderTreeRefreshGeneration &&
		refresh.projectRoot.lexically_normal() == ProjectRootFromAssetsFolder(m_projectAssetFolder).lexically_normal() &&
		refresh.selectedFolder == m_selectedProjectFolder;
	m_projectFolderTreeRefresh.reset();
	if (!stillCurrent || tree.projectRelativePath.empty())
		return;

	m_projectFolderTree = std::move(tree);
	// The tree generation is also part of the content revision. Bumping it here publishes the completed tree to the
	// cached content; the in-flight refresh was already validated against the previous value above.
	++m_projectFolderTreeRefreshGeneration;
}

void AssetBrowser::RefreshProjectAssetSubAssetSnapshotCache()
{
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::RefreshProjectAssetSubAssetSnapshotCache");
    if (!m_projectAssetDatabaseReady || !m_projectAssetDatabaseSnapshot)
    {
		m_projectAssetSubAssetSnapshotIndex.reset();
		MarkProjectAssetDisplayItemsDirty();
		return;
	}

    const auto previousSnapshotIndex = m_projectAssetSubAssetSnapshotIndex;
	m_projectAssetSubAssetSnapshotIndex.reset();

    const auto publishedState = m_projectAssetDatabaseSnapshot;
    if (!publishedState || !publishedState->snapshotIndex || publishedState->snapshotIndex->status != NLS::Editor::EditorAssetSnapshotStatus::Valid)
    {
		MarkProjectAssetDisplayItemsDirty();
		return;
	}

    m_projectAssetSubAssetSnapshotIndex = publishedState->snapshotIndex;
    if (previousSnapshotIndex != m_projectAssetSubAssetSnapshotIndex)
        m_thumbnailGenerationScopeDirty = true;
    MarkProjectAssetDisplayItemsDirty();
}

void AssetBrowser::DiscardProjectFolderTreeRefresh()
{
	if (m_projectFolderTreeRefresh.has_value() &&
		m_projectFolderTreeRefresh->future.valid() &&
		m_projectFolderTreeRefresh->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
	{
		m_retiredProjectFolderTreeRefreshes.push_back(std::move(*m_projectFolderTreeRefresh));
	}
	m_projectFolderTreeRefresh.reset();
	m_retiredProjectFolderTreeRefreshes.erase(
		std::remove_if(
			m_retiredProjectFolderTreeRefreshes.begin(),
			m_retiredProjectFolderTreeRefreshes.end(),
			[](ProjectFolderTreeRefresh& refresh)
			{
				return !refresh.future.valid() ||
					refresh.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
			}),
		m_retiredProjectFolderTreeRefreshes.end());
}

void AssetBrowser::RequestObjectReferencePickerEntriesRefresh()
{
	NLS::Editor::MarkObjectReferencePickerEntriesDirty();
    const auto publishedState = m_projectAssetDatabaseSnapshot;
    auto snapshotIndex = publishedState ? publishedState->snapshotIndex : nullptr;
    if (!snapshotIndex || snapshotIndex->status != NLS::Editor::EditorAssetSnapshotStatus::Valid)
    {
		m_objectReferencePickerRefreshRequested = false;
		NLS::Editor::FailAssetBrowserAsyncRefresh(
			m_objectReferencePickerRefreshState,
			"Asset Browser object-reference picker refresh has no valid published snapshot index.");
		return;
	}
	ObjectReferencePickerRefreshRequest request;
    request.snapshotIndex = std::move(snapshotIndex);
    request.key.snapshotIndexIdentity = request.snapshotIndex.get();
    request.key.lifetimeIdentity = m_objectReferencePickerLifetimeIdentity.get();
	const auto disposition = NLS::Editor::QueueAssetBrowserLatestRequest(
		m_objectReferencePickerRefreshCoordinator,
		request.key);
	if (disposition == NLS::Editor::AssetBrowserLatestRequestDisposition::ActiveUnchanged)
	{
		m_pendingObjectReferencePickerRefresh.reset();
		m_objectReferencePickerRefreshRequested = false;
		return;
	}
	m_pendingObjectReferencePickerRefresh = std::move(request);
	if (disposition == NLS::Editor::AssetBrowserLatestRequestDisposition::StartNow)
		NLS::Editor::ResetAssetBrowserAsyncRefresh(m_objectReferencePickerRefreshState);
	m_objectReferencePickerRefreshRequested = true;
}

std::shared_ptr<AssetBrowser::AssetDatabaseRetirementState>
AssetBrowser::SharedProjectAssetDatabaseRetirementState()
{
	static const auto retirementState = std::make_shared<AssetDatabaseRetirementState>();
	return retirementState;
}

void AssetBrowser::AbandonProjectAssetDatabaseRefreshFuture(
	std::future<AssetDatabaseRefreshResult>& future)
{
	if (!future.valid())
		return;
	if (future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
	{
		AssetDatabaseRefreshResult result;
		try
		{
			result = future.get();
		}
		catch (...)
		{
		}
		RetireProjectAssetDatabaseResult(std::move(result));
		return;
	}

	{
		std::lock_guard lock(m_projectAssetDatabaseRetirementState->mutex);
		m_projectAssetDatabaseRetirementState->pendingFutures.push_back(std::move(future));
	}
	ScheduleProjectAssetDatabaseRetirementWorker();
}

void AssetBrowser::RetireProjectAssetDatabaseResult(
	AssetDatabaseRefreshResult result)
{
    if (!result.snapshot)
        return;

	{
		std::lock_guard lock(m_projectAssetDatabaseRetirementState->mutex);
		m_projectAssetDatabaseRetirementState->pending.push_back(std::move(result));
	}
	ScheduleProjectAssetDatabaseRetirementWorker();
}

void AssetBrowser::ScheduleProjectAssetDatabaseRetirementWorker()
{
	(void)NLS::Editor::ScheduleAssetDatabaseRetirementWorker(
		m_projectAssetDatabaseRetirementState->mutex,
		m_projectAssetDatabaseRetirementState->workerRunning,
		[](std::function<void()> worker, std::function<void()> cancel)
		{
			(void)ScheduleAssetBrowserJobFuture(
				"AssetBrowser.RetireProjectAssetDatabase",
				std::move(worker),
				std::move(cancel));
			return true;
		},
		[retirementState = m_projectAssetDatabaseRetirementState]
		{
			std::vector<AssetDatabaseRefreshResult> retired;
			std::vector<std::future<AssetDatabaseRefreshResult>> retiredFutures;
			{
				std::lock_guard lock(retirementState->mutex);
				retirementState->pending.swap(retired);
				retirementState->pendingFutures.swap(retiredFutures);
			}
			for (auto& future : retiredFutures)
			{
				AssetDatabaseRefreshResult result;
				try
				{
					result = future.get();
				}
				catch (...)
				{
				}
				retired.push_back(std::move(result));
			}
			retired.clear();
		},
		[retirementState = m_projectAssetDatabaseRetirementState]
		{
			return !retirementState->pending.empty() ||
				!retirementState->pendingFutures.empty();
		});
}

void AssetBrowser::RetireCurrentProjectAssetDatabase()
{
	AssetDatabaseRefreshResult result;
    result.snapshot = std::move(m_projectAssetDatabaseSnapshot);
    RetireProjectAssetDatabaseResult(std::move(result));
}

void AssetBrowser::PumpRetiredProjectAssetDatabaseRefreshes()
{
	for (auto iterator = m_retiredProjectAssetDatabaseRefreshes.begin();
		iterator != m_retiredProjectAssetDatabaseRefreshes.end();)
	{
		if (!iterator->future.valid())
		{
			iterator = m_retiredProjectAssetDatabaseRefreshes.erase(iterator);
			continue;
		}
		if (iterator->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		{
			++iterator;
			continue;
		}
		AssetDatabaseRefreshResult result;
		try
		{
			result = iterator->future.get();
		}
		catch (...)
		{
		}
		RetireProjectAssetDatabaseResult(std::move(result));
		iterator = m_retiredProjectAssetDatabaseRefreshes.erase(iterator);
	}
}

void AssetBrowser::DiscardProjectAssetDatabaseRefresh()
{
	if (m_projectAssetDatabaseRefresh.has_value() &&
		m_projectAssetDatabaseRefresh->future.valid())
	{
		const bool ready =
			m_projectAssetDatabaseRefresh->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
		if (ready)
		{
			AssetDatabaseRefreshResult result;
			try
			{
				result = m_projectAssetDatabaseRefresh->future.get();
			}
			catch (...)
			{
			}
			RetireProjectAssetDatabaseResult(std::move(result));
			m_projectAssetDatabaseRefresh.reset();
			return;
		}
		if (NLS::Editor::PlanAssetDatabaseRefreshDiscardAction(true, ready) ==
			NLS::Editor::AssetDatabaseRefreshDiscardAction::Retire)
		{
			m_retiredProjectAssetDatabaseRefreshes.push_back(std::move(*m_projectAssetDatabaseRefresh));
			m_projectAssetDatabaseRefresh.reset();
			return;
		}
	}
	m_projectAssetDatabaseRefresh.reset();
}

void AssetBrowser::InvalidateObjectReferencePickerEntriesRefresh()
{
	m_objectReferencePickerRefreshCoordinator.desiredKey.reset();
	m_objectReferencePickerRefreshCoordinator.pendingKey.reset();
	m_pendingObjectReferencePickerRefresh.reset();
	m_objectReferencePickerRefreshRequested = false;
}

void AssetBrowser::PumpObjectReferencePickerEntriesRefresh()
{
	const bool interactive = IsAssetBrowserInteractive();
	if (m_objectReferencePickerRefresh.has_value())
	{
		auto& refresh = *m_objectReferencePickerRefresh;
		const auto completedKey = refresh.key;
		ObjectReferencePickerRefresh::Result result;
		bool completed = false;
		if (!refresh.future.valid())
		{
			result.diagnostic = "Asset Browser object-reference picker refresh future became invalid.";
			completed = true;
		}
		else if (!interactive &&
			refresh.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			try
			{
				result = refresh.future.get();
			}
			catch (const std::exception& exception)
			{
				result.diagnostic = std::string("Asset Browser object-reference picker refresh worker failed: ") +
					exception.what();
			}
			catch (...)
			{
				result.diagnostic = "Asset Browser object-reference picker refresh worker failed: unknown error.";
			}
			completed = true;
		}
		if (completed)
		{
			m_objectReferencePickerRefresh.reset();
			const auto completion = NLS::Editor::CompleteAssetBrowserLatestRequest(
				m_objectReferencePickerRefreshCoordinator,
				completedKey);
			if (completion.publish && result.diagnostic.empty())
			{
				NLS::Editor::SetObjectReferencePickerEntries(
					NLS::Editor::AppendObjectReferencePickerEntriesFromAssetRoots(
						std::move(result.entries)));
				m_objectReferencePickerRefreshRequested = false;
				NLS::Editor::CompleteAssetBrowserAsyncRefresh(m_objectReferencePickerRefreshState);
			}
			else if (completion.publish)
			{
				m_objectReferencePickerRefreshRequested = false;
				NLS::Editor::FailAssetBrowserAsyncRefresh(
					m_objectReferencePickerRefreshState,
					result.diagnostic.empty()
						? "Asset Browser object-reference picker refresh failed."
						: result.diagnostic);
				NLS_LOG_ERROR(m_objectReferencePickerRefreshState.diagnostic);
			}
			StartNextObjectReferencePickerEntriesRefresh();
		}
	}

    if (m_objectReferencePickerRefresh.has_value() || !m_objectReferencePickerRefreshRequested || interactive || m_projectAssetDatabaseRefresh.has_value() || m_projectAssetDatabaseRefreshQueuedAfterInFlight || !m_projectAssetDatabaseReady || !m_projectAssetDatabaseSnapshot || !NLS::Editor::ShouldDeferObjectReferencePickerEntriesRefresh())
    {
		return;
	}
	StartNextObjectReferencePickerEntriesRefresh();
}

void AssetBrowser::StartNextObjectReferencePickerEntriesRefresh()
{
	if (m_objectReferencePickerRefresh.has_value() || !m_pendingObjectReferencePickerRefresh.has_value())
		return;
	const auto activatedKey = NLS::Editor::ActivateAssetBrowserLatestRequest(
		m_objectReferencePickerRefreshCoordinator);
	if (!activatedKey.has_value() || !(m_pendingObjectReferencePickerRefresh->key == *activatedKey))
		return;
	auto request = std::move(*m_pendingObjectReferencePickerRefresh);
	m_pendingObjectReferencePickerRefresh.reset();
	m_objectReferencePickerRefreshRequested = false;
	NLS::Editor::BeginAssetBrowserAsyncRefresh(m_objectReferencePickerRefreshState);
	try
	{
        m_objectReferencePickerRefresh = ObjectReferencePickerRefresh{
            request.key,
            ScheduleAssetBrowserJobFuture(
                "AssetBrowser.ObjectReferencePickerRefresh",
                [snapshotIndex = std::move(request.snapshotIndex)]() mutable
                {
					ObjectReferencePickerRefresh::Result result;
					try
					{
						result.entries = NLS::Editor::BuildObjectReferencePickerEntriesFromSnapshots(
							snapshotIndex->assets);
					}
					catch (const std::exception& exception)
					{
						result.diagnostic = std::string("Asset Browser object-reference picker refresh failed: ") +
							exception.what();
					}
					catch (...)
					{
						result.diagnostic = "Asset Browser object-reference picker refresh failed: unknown error.";
					}
					return result;
                })};
    }
	catch (const std::exception& exception)
	{
		const auto diagnostic = std::string("Asset Browser object-reference picker refresh failed to start: ") +
			exception.what();
		(void)NLS::Editor::CompleteAssetBrowserLatestRequest(
			m_objectReferencePickerRefreshCoordinator,
			*activatedKey);
		NLS::Editor::FailAssetBrowserAsyncRefresh(m_objectReferencePickerRefreshState, diagnostic);
		NLS_LOG_ERROR(diagnostic);
	}
	catch (...)
	{
		const std::string diagnostic = "Asset Browser object-reference picker refresh failed to start: unknown error.";
		(void)NLS::Editor::CompleteAssetBrowserLatestRequest(
			m_objectReferencePickerRefreshCoordinator,
			*activatedKey);
		NLS::Editor::FailAssetBrowserAsyncRefresh(m_objectReferencePickerRefreshState, diagnostic);
		NLS_LOG_ERROR(diagnostic);
	}
}

void AssetBrowser::DestroyCachedThumbnailTextures(const bool force)
{
	for (auto iterator = m_thumbnailTextureDecodes.begin(); iterator != m_thumbnailTextureDecodes.end();)
	{
		if (!iterator->future.valid())
		{
			m_thumbnailTexturesDecoding.erase(iterator->normalizedPath);
			iterator = m_thumbnailTextureDecodes.erase(iterator);
			continue;
		}
		if (!force && iterator->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		{
			++iterator;
			continue;
		}
		if (force && iterator->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		{
			AbandonAssetBrowserFuture(iterator->future);
			m_thumbnailTexturesDecoding.erase(iterator->normalizedPath);
			iterator = m_thumbnailTextureDecodes.erase(iterator);
			continue;
		}
		try
		{
			(void)iterator->future.get();
		}
		catch (...)
		{
		}
		m_thumbnailTexturesDecoding.erase(iterator->normalizedPath);
		iterator = m_thumbnailTextureDecodes.erase(iterator);
	}

	std::vector<std::string> textureKeys;
	textureKeys.reserve(m_thumbnailTexturesByPath.size());
	for (const auto& [key, _] : m_thumbnailTexturesByPath)
		textureKeys.push_back(key);
	if (!force)
	{
		const auto clearPlan = NLS::Editor::PlanAssetBrowserThumbnailTextureFullClear(
			textureKeys,
			m_thumbnailTexturesUsedThisFrame,
			m_thumbnailTexturesPendingRelease);
		m_thumbnailTexturesUsedThisFrame = clearPlan.usedThisFrame;
		m_thumbnailTexturesPendingRelease = clearPlan.pendingRelease;
		textureKeys = clearPlan.releaseNow;
	}
    if (force)
    {
        m_thumbnailTexturesUsedThisFrame.clear();
        m_thumbnailTexturesPendingRelease.clear();
    }
    for (const auto& key : textureKeys)
        ReleaseCachedThumbnailTexture(key);

    if (!m_pendingThumbnailTextureUploadsByPath.empty())
    {
        if (auto* driver = NLS::Render::TryGetLocatedDriver())
        {
            for (const auto& [path, pendingUpload] : m_pendingThumbnailTextureUploadsByPath)
            {
                if (pendingUpload.atlasAllocation.has_value())
                    m_thumbnailAtlas.Release(path);
                NLS::Render::DriverUIAccess::CancelUiRgba8TextureUpload(
                    *driver,
                    pendingUpload.requestId);
            }
        }
    }
    m_pendingThumbnailTextureUploadsByPath.clear();
    if (force)
    {
        for (auto& [_, page] : m_thumbnailAtlasPagesByKey)
        {
            if (page.textureView != nullptr && NLS::Render::TryGetLocatedDriver())
            {
                ReleaseThumbnailView(page.textureView);
            }
        }
        m_thumbnailAtlasPagesByKey.clear();
        m_thumbnailAtlas.Reset();
    }
    m_thumbnailTextureLoadQueue.clear();
    m_prefetchThumbnailImagePaths.clear();
    m_thumbnailTexturesQueuedForLoad.clear();
    if (!force)
        m_thumbnailTexturesQueuedForLoad = m_thumbnailTexturesDecoding;
    m_visibleThumbnailImagePaths.clear();
    m_thumbnailTextureColorSpacesByPath.clear();
    m_thumbnailTexturesFailedToLoad.clear();
    m_thumbnailTexturesRetryAfterDecode.clear();
    m_thumbnailTextureRetryAfterFrameByPath.clear();
    if (force)
        m_thumbnailTexturesDecoding.clear();
    MarkContentDirty();
    m_visibleFileIcons.clear();
    (void)m_pickerIcons.Clear();
    PumpSearchTextures(true);
    m_searchDeliveries.clear();
}

void AssetBrowser::ReleaseCachedThumbnailTexture(
	const std::string& normalizedPath)
{
	if (const auto pending = m_pendingThumbnailTextureUploadsByPath.find(normalizedPath);
		pending != m_pendingThumbnailTextureUploadsByPath.end())
	{
		if (auto* driver = NLS::Render::TryGetLocatedDriver())
		{
			NLS::Render::DriverUIAccess::CancelUiRgba8TextureUpload(
				*driver,
				pending->second.requestId);
		}
		if (pending->second.atlasAllocation.has_value())
			m_thumbnailAtlas.Release(normalizedPath);
		m_pendingThumbnailTextureUploadsByPath.erase(pending);
	}
	const auto found = m_thumbnailTexturesByPath.find(normalizedPath);
	if (found == m_thumbnailTexturesByPath.end())
		return;
	if (m_thumbnailTexturesUsedThisFrame.find(normalizedPath) != m_thumbnailTexturesUsedThisFrame.end())
	{
		m_thumbnailTexturesPendingRelease.insert(normalizedPath);
		return;
	}
	if (found->second.atlas)
	{
		m_thumbnailAtlas.Release(normalizedPath);
		m_thumbnailTexturesByPath.erase(found);
        m_pickerIcons.Notify(normalizedPath);
        if (m_visibleThumbnailImagePaths.find(normalizedPath) != m_visibleThumbnailImagePaths.end())
            MarkContentDirty();
		return;
	}

	if (found->second.textureView != nullptr &&
		NLS::Render::TryGetLocatedDriver())
	{
		ReleaseThumbnailView(found->second.textureView);
	}
    NLS::Render::TextureLoader::Destroy(found->second.texture);
    m_thumbnailTextureLru.erase(found->second.lruPosition);
    m_thumbnailTexturesByPath.erase(found);
    m_pickerIcons.Notify(normalizedPath);
    if (m_visibleThumbnailImagePaths.find(normalizedPath) != m_visibleThumbnailImagePaths.end())
        MarkContentDirty();
}

void AssetBrowser::PruneCachedThumbnailTextures()
{
    if (m_thumbnailTextureLru.size() <= kMaxResidentAssetBrowserThumbnailTextures)
        return;
    NLS_PROFILE_NAMED_SCOPE("AssetBrowser::PruneCachedThumbnailTextures");
    const auto budget = IsAssetBrowserInteractive() ? kMaxAssetBrowserInteractiveThumbnailTextureUploadsPerFrame : kMaxAssetBrowserThumbnailTextureUploadsPerFrame;
    const auto keys = PlanAssetBrowserThumbnailEvictions(
        m_thumbnailTextureLru, kMaxResidentAssetBrowserThumbnailTextures, budget, [this](const auto& key)
        { return m_thumbnailTexturesUsedThisFrame.contains(key) || IsThumbnailImageRequested(key); });
    for (const auto& key : keys)
        ReleaseCachedThumbnailTexture(key);
}

void AssetBrowser::UpdateThumbnailGenerationScope()
{
	if (!m_thumbnailGenerationScopeDirty && !m_thumbnailScopeBuildInProgress)
		return;
	NLS_PROFILE_NAMED_SCOPE("AssetBrowser::UpdateThumbnailGenerationScope");
	const std::string scopeTelemetryPath = m_selectedProjectFolder + "|generation-scope";
	const size_t scopeTelemetryItemCount = m_visibleThumbnailItemsKnown
		? m_visibleThumbnailItems.size()
		: m_currentFolderItems.size();
		std::chrono::microseconds selectItemsElapsed {};
		std::chrono::microseconds buildKeyElapsed {};
		std::chrono::microseconds itemKeyElapsed {};
		std::chrono::microseconds resultLookupElapsed {};
		std::chrono::microseconds buildRequestElapsed {};
		std::chrono::microseconds requestPreviewElapsed {};

	const auto nextSize = AssetBrowserThumbnailRequestSize(m_thumbnailSize);
	if (m_thumbnailGenerationScopeDirty && m_thumbnailScopeBuildInProgress)
	{
		m_pendingThumbnailScopeItems.clear();
		m_pendingThumbnailScopeOffset = 0u;
		m_pendingThumbnailRequestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
		m_pendingThumbnailRequestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
		m_thumbnailScopeBuildInProgress = false;
	}
	if (!m_thumbnailScopeBuildInProgress)
	{
		std::vector<NLS::Editor::AssetBrowserItem> scopedThumbnailItems;
		{
			AssetBrowserArtifactTelemetryAccumulatorScope selectItemsTelemetry {
				selectItemsElapsed
			};
            scopedThumbnailItems = NLS::Editor::SelectAssetBrowserThumbnailGenerationItems(
                m_visibleThumbnailItems,
                m_visibleThumbnailItemsKnown,
                m_prefetchThumbnailItems);
        }
        std::string nextScopeKey;
        {
            AssetBrowserArtifactTelemetryAccumulatorScope buildKeyTelemetry{buildKeyElapsed};
            nextScopeKey = NLS::Editor::BuildAssetBrowserThumbnailGenerationScopeKey(m_selectedProjectFolder, nextSize);
        }
        m_thumbnailGenerationScopeDirty = false;
        m_pendingThumbnailScopeItems = std::move(scopedThumbnailItems);
        m_pendingThumbnailScopeOffset = 0u;
        m_pendingThumbnailRequestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
        m_pendingThumbnailRequestContext.assetDatabaseSnapshot = m_projectAssetDatabaseSnapshot;
        m_pendingThumbnailRequestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
        m_thumbnailScopeBuildInProgress = true;
        if (m_lastThumbnailGenerationScopeKey != nextScopeKey)
        {
            // Artifact resolution can change cache keys while a tile keeps its presentation key.
            m_thumbnailItemKeyByPresentationKey.clear();
            m_lastThumbnailGenerationScopeKey = std::move(nextScopeKey);
            m_thumbnailService.SupersedeQueuedRequestsForGeneration(m_lastThumbnailGenerationScopeKey);
        }
    }

	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
    const auto requestBudgetStart = std::chrono::steady_clock::now();
    m_pendingThumbnailRequestContext.PrefetchArtifactFiles(
        projectRoot,
        m_pendingThumbnailScopeItems,
        m_pendingThumbnailScopeOffset,
        kMaxAssetBrowserThumbnailRequestsPerFrame);
    size_t processedThisFrame = 0u;
    const auto hasRequestBudget = [&]
    {
        const auto elapsed = std::chrono::steady_clock::now() - requestBudgetStart;
        const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
        return ShouldContinueAssetBrowserThumbnailRequests({
            processedThisFrame,
            kMaxAssetBrowserThumbnailRequestsPerFrame,
            static_cast<uint64_t>(micros),
            kMaxAssetBrowserThumbnailRequestMicrosecondsPerFrame,
        });
    };
    while (m_pendingThumbnailScopeOffset < m_pendingThumbnailScopeItems.size() && hasRequestBudget())
    {
        const auto& item = m_pendingThumbnailScopeItems[m_pendingThumbnailScopeOffset++];
        ++processedThisFrame;
        std::string itemThumbnailKey;
        {
            AssetBrowserArtifactTelemetryAccumulatorScope itemKeyTelemetry{
                itemKeyElapsed};
            itemThumbnailKey = NLS::Editor::BuildAssetBrowserThumbnailItemKey(item, nextSize);
        }
        decltype(m_thumbnailResultsByItemKey)::iterator foundThumbnail;
        {
            AssetBrowserArtifactTelemetryAccumulatorScope resultLookupTelemetry{
                resultLookupElapsed};
            foundThumbnail = m_thumbnailResultsByItemKey.find(itemThumbnailKey);
        }
        const auto ThumbnailResultMatchesRequestCacheKey = [](
                                                               const NLS::Editor::AssetThumbnailServiceResult& result,
                                                               const std::string& currentRequestCacheKey)
        {
            return result.cacheEntry.has_value() && result.cacheEntry->cacheKey == currentRequestCacheKey;
        };
        if (foundThumbnail != m_thumbnailResultsByItemKey.end() && foundThumbnail->second.status == NLS::Editor::AssetThumbnailServiceStatus::Fresh && NLS::Editor::AssetBrowserThumbnailResultHasDisplayImage(foundThumbnail->second))
        {
            const auto key = foundThumbnail->second.imagePath.lexically_normal().generic_string();
            m_thumbnailTexturesFailedToLoad.erase(key);
            QueueCachedThumbnailTextureLoad(
                foundThumbnail->second.imagePath,
                CachedThumbnailTextureColorSpace(foundThumbnail->second));
        }
        std::optional<NLS::Editor::AssetThumbnailRequest> request;
        {
            AssetBrowserArtifactTelemetryAccumulatorScope buildRequestTelemetry{
                buildRequestElapsed};
            request = NLS::Editor::BuildAssetThumbnailRequestForItem(
                projectRoot,
                item,
                nextSize,
                m_pendingThumbnailRequestContext);
        }
        if (!request)
        {
            RecordAssetBrowserThumbnailRequestBuildFailureTelemetry(itemThumbnailKey);
            continue;
        }
        const auto currentRequestCacheKey = NLS::Editor::BuildAssetThumbnailCacheKey(*request);
        const auto currentPresentationKey = NLS::Editor::BuildAssetThumbnailPresentationKey(*request);
        if (!currentPresentationKey.empty())
        {
            auto& itemKeys = m_thumbnailItemKeyByPresentationKey[currentPresentationKey];
            if (std::find(itemKeys.begin(), itemKeys.end(), itemThumbnailKey) == itemKeys.end())
                itemKeys.push_back(itemThumbnailKey);
        }
        const bool isVisible = m_visibleThumbnailItemKeys.contains(itemThumbnailKey);
        const auto promoteFreshCache = [&](const AssetThumbnailCacheEvaluation& evaluation)
        {
            if (evaluation.status != AssetThumbnailCacheStatus::Fresh || !evaluation.entry)
                return false;

            AssetThumbnailServiceResult cached;
            cached.status = AssetThumbnailServiceStatus::Fresh;
            cached.presentationState = ThumbnailPresentationState::Ready;
            cached.previewQuality = ThumbnailPreviewQuality::Canonical;
            cached.presentationKey = currentPresentationKey;
            cached.requestRevision = foundThumbnail != m_thumbnailResultsByItemKey.end() ? foundThumbnail->second.requestRevision : request->requestRevision;
            cached.requestKind = static_cast<uint8_t>(request->kind);
            cached.sourceAssetPath = request->sourceAssetPath;
            cached.subAssetKey = request->subAssetKey;
            cached.artifactPath = request->artifactPath;
            cached.cacheEntry = evaluation.entry;
            cached.imagePath = evaluation.entry->imagePath;
            if (foundThumbnail != m_thumbnailResultsByItemKey.end())
                cached = PreserveAssetBrowserThumbnailRetainedImage(foundThumbnail->second, cached);
            m_thumbnailResultsByItemKey.insert_or_assign(itemThumbnailKey, cached);
            RegisterAssetBrowserThumbnailCacheKeyBinding(m_thumbnailItemKeyByCacheKey, cached.cacheEntry->cacheKey, itemThumbnailKey);

            const auto colorSpace = CachedThumbnailTextureColorSpace(cached);
            m_thumbnailTexturesFailedToLoad.erase(cached.imagePath.lexically_normal().generic_string());
            if (isVisible && ResolveCachedThumbnailTextureHandle(cached.imagePath, false, colorSpace).textureHandle)
                MarkContentDirty();
            else
                QueueCachedThumbnailTextureLoad(cached.imagePath, colorSpace);
            return true;
        };
        if (!isVisible)
        {
            // Adjacent rows may read the cache but must never start rendering a miss.
            if (foundThumbnail == m_thumbnailResultsByItemKey.end() && !m_thumbnailService.IsPresentationInvalidated(*request))
                promoteFreshCache(EvaluateAssetThumbnailCache(*request, AssetThumbnailCacheIntegrityMode::Fast));
            continue;
        }
        if (foundThumbnail != m_thumbnailResultsByItemKey.end())
        {
            if (foundThumbnail->second.status == NLS::Editor::AssetThumbnailServiceStatus::Fresh && NLS::Editor::AssetBrowserThumbnailResultHasDisplayImage(foundThumbnail->second) && ThumbnailResultMatchesRequestCacheKey(foundThumbnail->second, currentRequestCacheKey) && !m_thumbnailService.IsPresentationInvalidated(*request))
            {
                continue;
            }
            if (NLS::Editor::AssetBrowserThumbnailResultNeedsCanonicalRecovery(
                    foundThumbnail->second)
                &&
                // A completed writer can finish after deferred artifact
                // resolution or a freshness revision changed the cache key.
                // Re-evaluate the current request instead of requiring the old
                // Pending result to carry the exact same key.
                !currentRequestCacheKey.empty())
            {
                const auto evaluation = NLS::Editor::EvaluateAssetThumbnailCache(
                    *request,
                    NLS::Editor::AssetThumbnailCacheIntegrityMode::Fast);
                if (promoteFreshCache(evaluation))
                    continue;
            }
        }
        {
            auto prioritizedRequest = *request;
            prioritizedRequest.priority = NLS::Editor::ThumbnailRequestPriority::Visible;
            if (prioritizedRequest.kind == NLS::Editor::AssetThumbnailKind::MaterialSphere && NLS::Core::ServiceLocator::Contains<NLS::Editor::MaterialEditingService>())
            {
                auto& materialService = NLS::Core::ServiceLocator::Get<NLS::Editor::MaterialEditingService>();
                std::shared_ptr<NLS::Editor::MaterialEditSession> materialSession = materialService.Find(item.absolutePath);
                if (materialSession == nullptr && !item.sourceAssetPath.empty())
                    materialSession = materialService.Find(std::filesystem::path(projectRoot) / item.sourceAssetPath);
                if (materialSession != nullptr && materialSession->document.IsDirty() && materialSession->preview != nullptr)
                {
                    prioritizedRequest.temporaryMaterialOverride = materialSession->preview;
                    prioritizedRequest.dependencyStamp += "|material-edit:" + std::to_string(materialSession->document.Revision());
                    m_materialThumbnailEditRevisions[item.sourceAssetPath] = materialSession->document.Revision();
                }
            }
            NLS::Editor::AssetThumbnailServiceResult thumbnail;
            {
                AssetBrowserArtifactTelemetryAccumulatorScope requestPreviewTelemetry{
                    requestPreviewElapsed};
                thumbnail = m_thumbnailService.RequestAssetPreview(prioritizedRequest);
            }
            RecordAssetBrowserThumbnailResultTelemetry(
                thumbnail,
                NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawGenerationScopeRequestPreview);
            if (NLS::Editor::ShouldRetryAssetBrowserThumbnailRequestAfterBackpressure(
                    thumbnail.diagnostic))
            {
                // Queue capacity is transient. Keep this item at the head of the
                // remaining scope so a later frame retries it after the service pump.
                --m_pendingThumbnailScopeOffset;
                break;
            }
            foundThumbnail = m_thumbnailResultsByItemKey.find(itemThumbnailKey);
            bool replaceThumbnailResult = foundThumbnail == m_thumbnailResultsByItemKey.end();
            if (!replaceThumbnailResult)
            {
                const auto& existing = foundThumbnail->second;
                const bool existingHasDisplay = NLS::Editor::AssetBrowserThumbnailResultHasDisplayImage(existing);
                const bool incomingHasDisplay = NLS::Editor::AssetBrowserThumbnailResultHasDisplayImage(thumbnail);
                const bool existingCanonical = existing.presentationState == NLS::Editor::ThumbnailPresentationState::Ready && existing.previewQuality == NLS::Editor::ThumbnailPreviewQuality::Canonical;
                const bool incomingCanonical = thumbnail.presentationState == NLS::Editor::ThumbnailPresentationState::Ready && thumbnail.previewQuality == NLS::Editor::ThumbnailPreviewQuality::Canonical;
                const bool completesSamePresentation = NLS::Editor::AssetBrowserThumbnailResultCompletesSamePresentation(
                    existing,
                    thumbnail);
                replaceThumbnailResult = !NLS::Editor::AssetBrowserThumbnailResultRegressesSamePresentation(
                                             existing,
                                             thumbnail)
                                         && (!NLS::Editor::AssetBrowserThumbnailResultIsOlder(existing, thumbnail) || completesSamePresentation) && (!existingHasDisplay || incomingHasDisplay || completesSamePresentation) && (!existingCanonical || incomingCanonical);
            }
            if (replaceThumbnailResult)
            {
                if (foundThumbnail != m_thumbnailResultsByItemKey.end())
                {
                    foundThumbnail->second = NLS::Editor::PreserveAssetBrowserThumbnailRetainedImage(
                        foundThumbnail->second,
                        thumbnail);
                }
                else
                {
                    m_thumbnailResultsByItemKey.emplace(itemThumbnailKey, thumbnail);
                }
                // A disk hit becomes drawable only after the texture upload completes.
                const bool needsUpload = thumbnail.status == AssetThumbnailServiceStatus::Fresh && !thumbnail.gpuTexture.IsValid() && !thumbnail.imagePath.empty();
                if (!needsUpload || ResolveCachedThumbnailTextureHandle(thumbnail.imagePath, false, CachedThumbnailTextureColorSpace(thumbnail)).textureHandle)
                    MarkContentDirty();
            }
            if (thumbnail.status == NLS::Editor::AssetThumbnailServiceStatus::Fresh && !thumbnail.imagePath.empty())
            {
                const auto key = thumbnail.imagePath.lexically_normal().generic_string();
                m_thumbnailTexturesFailedToLoad.erase(key);
                QueueCachedThumbnailTextureLoad(
                    thumbnail.imagePath,
                    CachedThumbnailTextureColorSpace(thumbnail));
            }
            if (thumbnail.cacheEntry.has_value())
            {
                NLS::Editor::RegisterAssetBrowserThumbnailCacheKeyBinding(
                    m_thumbnailItemKeyByCacheKey,
                    thumbnail.cacheEntry->cacheKey,
                    itemThumbnailKey);
            }
        }
    }
    if (processedThisFrame)
    {
        RefreshVisibleThumbnailImagePaths();
        StartQueuedCachedThumbnailTextureDecodes(kMaxAssetBrowserThumbnailTextureLoadsPerFrame);
    }
    if (m_pendingThumbnailScopeOffset >= m_pendingThumbnailScopeItems.size())
    {
        m_pendingThumbnailScopeItems.clear();
        m_pendingThumbnailScopeOffset = 0u;
        m_pendingThumbnailRequestContext = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
        m_pendingThumbnailRequestContext.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
        m_thumbnailScopeBuildInProgress = false;
    }
    RecordAssetBrowserArtifactTelemetryStage(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawGenerationScopeSelectItems,
        selectItemsElapsed,
        scopeTelemetryPath,
        scopeTelemetryItemCount,
        kAssetBrowserThumbnailUiDrawTelemetryMinimum);
    RecordAssetBrowserArtifactTelemetryStage(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawGenerationScopeBuildKey,
        buildKeyElapsed,
        scopeTelemetryPath,
        scopeTelemetryItemCount,
        kAssetBrowserThumbnailUiDrawTelemetryMinimum);
    RecordAssetBrowserArtifactTelemetryStage(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawGenerationScopeItemKey,
        itemKeyElapsed,
        scopeTelemetryPath,
        scopeTelemetryItemCount,
        kAssetBrowserThumbnailUiDrawTelemetryMinimum);
    RecordAssetBrowserArtifactTelemetryStage(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawGenerationScopeResultLookup,
        resultLookupElapsed,
        scopeTelemetryPath,
        scopeTelemetryItemCount,
        kAssetBrowserThumbnailUiDrawTelemetryMinimum);
    RecordAssetBrowserArtifactTelemetryStage(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawGenerationScopeBuildRequest,
        buildRequestElapsed,
        scopeTelemetryPath,
        scopeTelemetryItemCount,
        kAssetBrowserThumbnailUiDrawTelemetryMinimum);
    RecordAssetBrowserArtifactTelemetryStage(
        NLS::Core::ArtifactLoadTelemetryStage::ThumbnailUiDrawGenerationScopeRequestPreview,
        requestPreviewElapsed,
        scopeTelemetryPath,
        scopeTelemetryItemCount,
        kAssetBrowserThumbnailUiDrawTelemetryMinimum);
}

void AssetBrowser::OpenProjectGridItemProperties(
	const NLS::Editor::AssetBrowserItem& item)
{
	if (!NLS::Editor::BuildAssetBrowserWorkflowCapabilities(item).canOpenProperties)
		return;

	SelectProjectGridItem(item);
	auto& inspector = EDITOR_PANEL(Inspector, "Inspector");
	inspector.Open();
	inspector.Focus();
}

void AssetBrowser::PreviewProjectGridItem(
	const NLS::Editor::AssetBrowserItem& item)
{
	OpenProjectGridItemProperties(item);
	auto& assetView = EDITOR_PANEL(AssetView, "Asset View");
	const auto resourcePath = ProjectBrowserResourcePathForItem(item);
	if (item.type == NLS::Editor::AssetBrowserItemType::Model ||
		item.type == NLS::Editor::AssetBrowserItemType::Mesh)
	{
		if (auto* resource = NLS_SERVICE(NLS::Core::MeshManager).GetResource(resourcePath))
			assetView.SetResource(resource);
	}
	else if (item.type == NLS::Editor::AssetBrowserItemType::Material)
	{
		if (auto* resource = NLS_SERVICE(NLS::Core::MaterialManager).GetResource(resourcePath))
			assetView.SetResource(resource);
	}
	else if (item.type == NLS::Editor::AssetBrowserItemType::Texture)
	{
		if (auto* resource = NLS_SERVICE(NLS::Core::TextureManager).GetResource(resourcePath))
			assetView.SetResource(resource);
	}
	assetView.Open();
	assetView.Focus();
}

void AssetBrowser::RebuildProjectAssetPresentationAfterWorkflow()
{
	m_refreshRequested = false;
	StartVcsStatusRefresh();
	RefreshPreservingExpandedFolders();
}

void AssetBrowser::ScheduleProjectAssetPreimportForPath(
	std::string projectRelativePath)
{
	projectRelativePath = NormalizeProjectBrowserPath(std::move(projectRelativePath));
	if (projectRelativePath.empty())
		return;

	ScheduleProjectAssetPreimport({
		NLS::Editor::AssetPreimportReason::AssetCopiedOrMoved,
		{ std::move(projectRelativePath) }
	});
}

void AssetBrowser::ScheduleProjectAssetPreimportForPath(
	const std::filesystem::path& projectRelativePath)
{
	if (projectRelativePath.empty())
		return;

	ScheduleProjectAssetPreimportForPath(NormalizeProjectBrowserPath(projectRelativePath));
}

bool AssetBrowser::CopyProjectBrowserItemToFolder(
	const NLS::Editor::AssetBrowserItem& item,
	const std::filesystem::path& targetAbsoluteFolder)
{
	const auto source = item.absolutePath.lexically_normal();
	const auto target = targetAbsoluteFolder.lexically_normal();
	if (source.empty() || target.empty() ||
		!NLS::Core::FilesystemQuery::Exists(source).value ||
		!NLS::Core::FilesystemQuery::IsDirectory(target).value)
	{
		return false;
	}

	const bool isDirectory = NLS::Core::FilesystemQuery::IsDirectory(source).value;
	const bool isFile = NLS::Core::FilesystemQuery::IsRegularFile(source).value;
	if (!isDirectory && !isFile)
		return false;

	if (isDirectory)
	{
		const auto sourceText = source.generic_string();
		const auto targetText = target.generic_string();
		if (targetText == sourceText ||
			targetText.rfind(sourceText + "/", 0) == 0)
		{
			return false;
		}
	}

	const auto destination = BuildUniqueAssetPath(
		target,
		isDirectory ? source.filename().string() : source.stem().string(),
		isDirectory ? "" : source.extension().string());
	bool copied = false;
	if (isDirectory)
	{
		std::error_code error;
		if (!std::filesystem::is_empty(source, error) || error)
		{
			NLS_LOG_WARNING(std::string("Folder copy was rejected: ") +
				kTransactionalReferenceSnapshotRequired);
			return false;
		}
		const auto destinationProjectPath =
			EditorAssetFolderFromAbsolutePath(m_projectAssetFolder, destination.string());
		copied = !destinationProjectPath.empty() && ExecuteAssetBrowserUndoCommand(
			NLS::Editor::MakeCreateDirectoryCommand(
				ProjectRootFromAssetsFolder(m_projectAssetFolder),
				destination,
				destinationProjectPath.generic_string(),
				"Copy Folder"),
			"folder copy");
	}
	else
	{
		copied = ExecuteAssetBrowserUndoCommand(
			NLS::Editor::MakeDuplicateCommand(
				ProjectRootFromAssetsFolder(m_projectAssetFolder),
				source,
				destination,
				item.assetId.IsValid() ? item.assetId.ToString() : item.projectRelativePath),
			"copy");
	}
	if (!copied)
		return false;

	ScheduleProjectAssetPreimportForPath(EditorAssetPathFromAbsolutePath(m_projectAssetFolder, destination.string()));
	return true;
}

void AssetBrowser::PrepareFolderMove(const FolderMove& move)
{
    const auto prepare = [project = ProjectRootFromAssetsFolder(m_projectAssetFolder), move, progress = m_folderImportProgress]
    {
        if (!move.importDirectory)
            return PrepareProjectRename(project, move.source, move.destination, move.identifier);
        const auto target = BuildUniqueAssetPath(move.destination, move.identifier, "");
        const auto report = [&progress](size_t copied, size_t total)
        {
            std::lock_guard lock(progress->mutex);
            progress->counts.emplace(copied, total);
            progress->dirty = true;
        };
        return MakeImportDirectoryCommand(project, move.source, target, report);
    };
    try
    {
        m_preparedMove = ScheduleAssetBrowserJobFuture("AssetBrowser.PrepareFolderOperation", prepare);
    }
    catch (const std::exception& error)
    {
        NLS_LOG_WARNING("Failed to schedule folder operation for " + move.identifier + ": " + error.what());
    }
}

static uint64_t FolderImportDialogKey(const EditorTaskHandle& task)
{
    // Import jobs and editor tasks both allocate IDs starting at one.
    return (uint64_t{1} << 63) | task.Id();
}

void AssetBrowser::PresentFolderImportProgress(const FolderMove& move, const bool publishing)
{
    std::optional<std::pair<size_t, size_t>> counts;
    {
        std::lock_guard lock(m_folderImportProgress->mutex);
        if (!publishing && !m_folderImportProgress->dirty)
            return;
        counts = m_folderImportProgress->counts;
        m_folderImportProgress->dirty = false;
    }
    std::string label = "Scanning folder";
    float progress = 0.0f;
    if (counts)
    {
        const auto [copied, total] = *counts;
        label = copied == total ? "Verifying folder" : "Copying files " + std::to_string(copied) + "/" + std::to_string(total);
        // Verification and publication each account for one step after the copies.
        const auto completed = publishing ? total + 1 : copied;
        progress = static_cast<float>(completed) / static_cast<float>(total + 2);
    }
    if (publishing)
        label = "Publishing folder";
    label += " - " + move.identifier;
    m_moveTask.Update(label, progress);
    EDITOR_CONTEXT(PresentTaskProgress)(FolderImportDialogKey(m_moveTask), label, progress, {}, m_moveTask);
}

void AssetBrowser::FinishFolderMoveTask(const EditorTaskState state, const std::string& detail)
{
    if (m_folderImportProgress)
    {
        EDITOR_CONTEXT(CompleteTaskProgress)(FolderImportDialogKey(m_moveTask), detail, state);
        m_folderImportProgress.reset();
        return;
    }
    m_moveTask.Finish(state, detail);
}

void AssetBrowser::FinishFolderAssetImport(const EditorTaskState state)
{
    EDITOR_CONTEXT(CompleteTaskProgress)(NLS::Editor::Context::FolderAssetImportTaskKey, "Import assets", state);
    m_folderAssetImportTask = {};
}

void AssetBrowser::PumpFolderMoves()
{
    if (m_folderMoves.empty())
        return;

    const auto& move = m_folderMoves.front();
    try
    {
        // Each command must see reference edits made by the preceding move.
        if (!m_moveTask.IsRunning())
        {
            m_moveTask = EDITOR_CONTEXT(taskProgress).BeginTask(move.importDirectory ? "Import Folder" : "Move Asset", move.identifier);
            if (move.importDirectory)
                m_folderImportProgress = std::make_shared<FolderImportProgress>();
        }
        if (move.importDirectory)
            PresentFolderImportProgress(move, false);
        if (!m_preparedMove.valid())
            PrepareFolderMove(move);
        if (!m_preparedMove.valid())
        {
            FinishFolderMoveTask(EditorTaskState::Failed, move.identifier);
            m_folderMoves.pop();
            return;
        }
        if (m_preparedMove.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;

        auto command = m_preparedMove.get();
        if (move.importDirectory && command)
            PresentFolderImportProgress(move, true);
        const bool applied = ExecuteAssetBrowserUndoCommand(std::move(command), move.importDirectory ? "folder import" : "move");
        // Publishing queues the import through the undo notification. Keep the dialog alive
        // during catalog refresh and between the individual asset jobs.
        if (applied && move.importDirectory)
        {
            auto& browser = EDITOR_PANEL(NLS::Editor::AssetBrowser, "Asset Browser");
            auto& batch = browser.m_folderAssetImportTask;
            if (browser.m_projectAssetPreimportRunning && !batch.IsRunning())
            {
                const auto label = "Importing assets - " + move.identifier;
                batch = EDITOR_CONTEXT(taskProgress).BeginTask("Import Folder", label);
                EDITOR_CONTEXT(PresentTaskProgress)(NLS::Editor::Context::FolderAssetImportTaskKey, label, 0.0f, {}, batch);
            }
        }
        FinishFolderMoveTask(applied ? EditorTaskState::Succeeded : EditorTaskState::Failed, move.identifier);
        if (applied && move.importDirectory)
            RebuildProjectAssetPresentationAfterWorkflow();
    }
    catch (const std::exception& error)
    {
        FinishFolderMoveTask(EditorTaskState::Failed, error.what());
        NLS_LOG_WARNING("Folder operation failed for " + move.identifier + ": " + error.what());
    }
    m_folderMoves.pop();
}

bool AssetBrowser::SaveHierarchyObjectAsPrefabIntoFolder(
	Engine::GameObject* gameObject,
	const std::string& targetProjectRelativeFolder,
	const std::filesystem::path& targetAbsoluteFolder)
{
	if (gameObject == nullptr || targetProjectRelativeFolder.empty() || targetAbsoluteFolder.empty())
		return false;
    auto* editorContext = &NLS::Core::ServiceLocator::Get<NLS::Editor::Context>();
    const auto sceneTarget = NLS::Editor::InspectorTargetHandle::FromObject(
        *gameObject,
        NLS::Editor::InspectorTargetKind::GameObject);
    const auto sceneScope = NLS::Editor::MakeInspectorUndoScope(sceneTarget);

    std::error_code directoryError;
	const auto targetFolder = targetAbsoluteFolder.lexically_normal();
	if (!NLS::Core::FilesystemQuery::IsDirectory(targetFolder).value)
	{
		NLS_LOG_WARNING("Save As Prefab was rejected because the target folder is unavailable.");
		return false;
	}

	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
	if (projectRoot.empty())
		return false;

	const auto baseName = SanitizeAssetBrowserName(gameObject->GetName());
	std::filesystem::path prefabPath = targetFolder / (baseName + ".prefab");
	for (size_t suffix = 1u;
		NLS::Core::FilesystemQuery::Exists(prefabPath).value ||
			NLS::Core::FilesystemQuery::Exists(NLS::Core::GetAssetMetaPath(prefabPath)).value;
		++suffix)
	{
		if (suffix == 10000u)
		{
			NLS_LOG_WARNING("Save As Prefab was rejected because a unique destination path could not be allocated.");
			return false;
		}
		prefabPath = targetFolder / (baseName + " " + std::to_string(suffix) + ".prefab");
	}
	prefabPath = prefabPath.lexically_normal();

	const auto prefabResourcePath = NormalizeProjectBrowserPath(
		EditorAssetPathFromAbsolutePath(m_projectAssetFolder, prefabPath.string()));
	if (prefabResourcePath.empty() ||
		(prefabResourcePath != "Assets" && prefabResourcePath.compare(0u, 7u, "Assets/") != 0))
	{
		NLS_LOG_WARNING("Save As Prefab was rejected because the destination is outside the project Assets folder.");
		return false;
	}

	std::string owningSceneError;
	const auto sceneAssetId = NLS::Editor::ResolveOwningSceneAssetId(
		*gameObject,
		editorContext->sceneManager.GetCurrentScene(),
		editorContext->sceneManager.GetCurrentSceneSourcePath(),
		editorContext->activePrefabStage.has_value() ? &*editorContext->activePrefabStage : nullptr,
		owningSceneError);
	if (!sceneAssetId.has_value())
	{
		NLS_LOG_WARNING(
			"Save As Prefab was rejected because " +
			(owningSceneError.empty() ? std::string("the owning scene could not be resolved.") : owningSceneError + "."));
		return false;
	}

	auto command = MakeSaveHierarchyPrefabUndoCommand(
		*gameObject,
		sceneScope,
		projectRoot,
		prefabPath,
		prefabResourcePath,
		NLS::Core::AssetId::New(),
		*sceneAssetId);
	if (!command)
		return false;

	return ExecuteAssetBrowserUndoCommand(std::move(command), "save as Prefab");
}

bool AssetBrowser::IsProjectGridItemSelected(const AssetBrowserItem& item) const
{
    if (item.kind == AssetBrowserItemKind::Folder)
        return m_selectedProjectItem && AssetBrowserItemMatchesActionIdentity(item, *m_selectedProjectItem);

    const auto path = ProjectBrowserSelectionPathForItem(item);
    const auto& selection = EditorSelectionService::Get().GetSelection();
    return std::any_of(selection.targets.begin(), selection.targets.end(), [&](const auto& target)
                       {
        if (target.IsObjectTarget())
            return false;
        const std::string_view resource = target.resourcePath;
        return resource == path || (resource.starts_with("Assets/") && resource.substr(7u) == path); });
}

void AssetBrowser::PublishBrowserSelection(InspectorTargetSet selection)
{
    struct RestoreSelectionFlag
    {
        bool& flag;
        bool previous;
        ~RestoreSelectionFlag() { flag = previous; }
    } restore{m_internalSelectionChange, std::exchange(m_internalSelectionChange, true)};
    EditorSelectionService::Get().SetSelection(std::move(selection));
}

void AssetBrowser::SelectProjectGridItem(const AssetBrowserItem& item, uint32_t modifiers)
{
    m_pendingReveal.reset();
    m_revealSelectedItem = false;
    m_selectedDuringSearch = HasActiveSearch();
    m_selectedProjectItem = BuildAssetBrowserActionIdentity(item);
    const bool toggle = (modifiers & (UI::UIInputModifierControl | UI::UIInputModifierSuper)) != 0u;
    const bool extend = (modifiers & UI::UIInputModifierShift) != 0u;
    if (!extend || !m_selectionAnchor)
        m_selectionAnchor = m_selectedProjectItem;

    if (item.kind == AssetBrowserItemKind::Folder || ProjectBrowserSelectionPathForItem(item).empty())
    {
        PublishBrowserSelection({});
        return;
    }

    InspectorTargetSet selection;
    if (toggle)
    {
        selection = EditorSelectionService::Get().GetSelection();
        std::erase_if(selection.targets, [](const auto& target)
                      { return target.IsObjectTarget(); });
    }
    const auto target = ProjectBrowserSelectionTarget(item);
    if (extend && m_selectionAnchor && m_selectedProjectItem)
    {
        const auto range = UI::FindSelectionRange(m_projectDisplayItems, *m_selectionAnchor, *m_selectedProjectItem, [](const auto& row, const auto& identity)
                                                  { return AssetBrowserItemMatchesActionIdentity(row.item, identity); });
        if (range)
        {
            for (std::size_t index = range->first; index < range->end; ++index)
            {
                const auto& row = m_projectDisplayItems[index];
                if (row.item.kind != AssetBrowserItemKind::Folder && !ProjectBrowserSelectionPathForItem(row.item).empty())
                    selection.targets.push_back(ProjectBrowserSelectionTarget(row.item));
            }
            selection.activeTarget = target;
            PublishBrowserSelection(std::move(selection));
            return;
        }
        m_selectionAnchor = m_selectedProjectItem;
    }
    if (toggle && selection.Contains(target))
        std::erase(selection.targets, target);
    else
    {
        selection.targets.push_back(target);
        selection.activeTarget = target;
    }
    PublishBrowserSelection(std::move(selection));
}

void AssetBrowser::PrepareCSharpScriptDebugProject(
	const NLS::Editor::AssetBrowserItem& item)
{
	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);

	std::filesystem::path vscodePath;
	const auto configuredVscodePath =
		EDITOR_CONTEXT(projectSettings).GetOrDefault<std::string>("vscode_path", "");
	if (!configuredVscodePath.empty())
	{
		const auto candidate = std::filesystem::path(configuredVscodePath);
		if (candidate.is_absolute() && NLS::Core::FilesystemQuery::Exists(candidate).value)
			vscodePath = candidate;
		else
			NLS_LOG_WARNING(
				"Configured VS Code path is not an existing absolute path: " +
				configuredVscodePath);
	}

	const auto editorExecutable = NLS::Platform::GetCurrentExecutablePath();
	const auto brokerExecutable = editorExecutable.parent_path() /
#ifdef _WIN32
		"NullusDebugBroker.exe";
#else
		"NullusDebugBroker";
#endif
	const auto workspace = NLS::Editor::GenerateProjectDebugWorkspace(
		projectRoot,
		editorExecutable,
		brokerExecutable);
	if (!workspace.success)
	{
		NLS_LOG_ERROR("Could not generate the project C# debug workspace: " + workspace.errorMessage);
		return;
	}

	const auto projectOpen = NLS::Editor::ExternalCodeEditor::OpenDebugWorkspace(
		workspace.manifest,
		item.absolutePath,
		vscodePath);
	if (!projectOpen.success)
	{
		NLS_LOG_ERROR("Could not open generated C# project: " + projectOpen.errorMessage);
		return;
	}

	NLS_LOG_INFO(
		"C# project debug workspace opened for " + item.absolutePath.string() +
		". Press F5 in the IDE to reuse or start the matching Editor and attach C#.");
}

void AssetBrowser::PrepareLuaScriptDebugWorkspace(
	const NLS::Editor::AssetBrowserItem& item)
{
	const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
	if (projectRoot.empty())
	{
		NLS_LOG_ERROR("Cannot prepare Lua debugging: project root is empty.");
		return;
	}

	std::filesystem::path vscodePath;
	const auto configuredVscodePath =
		EDITOR_CONTEXT(projectSettings).GetOrDefault<std::string>("vscode_path", "");
	if (!configuredVscodePath.empty())
	{
		const auto candidate = std::filesystem::path(configuredVscodePath);
		if (candidate.is_absolute() && NLS::Core::FilesystemQuery::Exists(candidate).value)
			vscodePath = candidate;
		else
			NLS_LOG_WARNING(
				"Configured VS Code path is not an existing absolute path: " +
				configuredVscodePath);
	}

	NLS::Scripting::ScriptDebugSettings debugSettings;
	if (EDITOR_CONTEXT(scriptDebugService) != nullptr)
		debugSettings = EDITOR_CONTEXT(scriptDebugService)->GetSettings();
	debugSettings.enableLuaPanda = true;
	if (EDITOR_CONTEXT(scriptDebugService) != nullptr)
	{
		const auto status = EDITOR_CONTEXT(scriptDebugService)->SetSettings(debugSettings);
		if (!status.Succeeded())
			NLS_LOG_WARNING("LuaPanda debugging could not be enabled: " + status.message);
	}

	const auto editorExecutable = NLS::Platform::GetCurrentExecutablePath();
	const auto brokerExecutable = editorExecutable.parent_path() /
#ifdef _WIN32
		"NullusDebugBroker.exe";
#else
		"NullusDebugBroker";
#endif
	const auto workspace = NLS::Editor::GenerateProjectDebugWorkspace(
		projectRoot,
		editorExecutable,
		brokerExecutable,
		debugSettings.luaPandaPort,
		debugSettings.stopOnEntry);
	if (!workspace.success)
	{
		NLS_LOG_WARNING("Could not generate Lua project debug workspace: " + workspace.errorMessage);
		return;
	}

	if (vscodePath.empty())
	{
		NLS_LOG_WARNING(
			"LuaPanda configuration is ready, but no absolute VS Code path is configured; "
			"set project setting 'vscode_path' to attach LuaPanda automatically.");
	}

	const auto workspaceOpen = vscodePath.empty()
		? NLS::Editor::ExternalCodeEditor::OpenWorkspace(projectRoot, vscodePath)
		: NLS::Editor::ExternalCodeEditor::OpenDebugWorkspace(
			workspace.manifest,
			item.absolutePath,
			vscodePath);
	if (!workspaceOpen.success)
	{
		NLS_LOG_ERROR("Could not open Lua project workspace: " + workspaceOpen.errorMessage);
		return;
	}

	if (vscodePath.empty())
	{
		const auto sourceOpen = NLS::Editor::ExternalCodeEditor::Open(
			item.absolutePath,
			1,
			1,
			vscodePath);
		if (!sourceOpen.success)
			NLS_LOG_WARNING("Could not open Lua script source: " + sourceOpen.errorMessage);
	}

	NLS_LOG_INFO(
		"LuaPanda debugging prepared for " + item.absolutePath.string() +
		" (workspace opened, port=" + std::to_string(debugSettings.luaPandaPort) + ").");
}

void AssetBrowser::OpenProjectGridItem(
	const NLS::Editor::AssetBrowserItem& item)
{
	using NLS::Editor::AssetBrowserItemKind;
	using NLS::Editor::AssetBrowserItemType;

	if (item.kind == AssetBrowserItemKind::Folder)
	{
		SelectProjectFolder(item.projectRelativePath);
		return;
	}

	if (item.dragResourcePath.empty())
		return;

	auto scriptExtension = item.absolutePath.extension().string();
    if(item.kind==AssetBrowserItemKind::GeneratedSubAsset &&
        (item.artifactType==NLS::Core::ArtifactType::AnimationClip||item.artifactType==NLS::Core::ArtifactType::Skeleton||
         item.artifactType==NLS::Core::ArtifactType::Skin||item.artifactType==NLS::Core::ArtifactType::SkeletalMesh))
    {(void)OpenImportedAnimation(EDITOR_EXEC(GetPanelsManager()), item.absolutePath, item.subAssetKey);return;}
	std::transform(
		scriptExtension.begin(),
		scriptExtension.end(),
		scriptExtension.begin(),
		[](const unsigned char character) { return static_cast<char>(std::tolower(character)); });
	if (item.kind == AssetBrowserItemKind::SourceAsset &&
		item.type == AssetBrowserItemType::Script &&
		scriptExtension == ".cs")
	{
		SelectProjectGridItem(item);
		PrepareCSharpScriptDebugProject(item);
		return;
	}
	if (item.kind == AssetBrowserItemKind::SourceAsset &&
		item.type == AssetBrowserItemType::Script &&
		scriptExtension == ".lua")
	{
		SelectProjectGridItem(item);
		PrepareLuaScriptDebugWorkspace(item);
		return;
	}
	if (item.kind == AssetBrowserItemKind::SourceAsset && (scriptExtension == ".vfxscript" || scriptExtension == ".vfxemitter"))
	{
		SelectProjectGridItem(item);
		(void)OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::ParticleLibrary, item.absolutePath);
		return;
	}
    if(item.kind==AssetBrowserItemKind::SourceAsset && (scriptExtension==".animclip"||scriptExtension==".animgraph"||scriptExtension==".blendspace"||scriptExtension==".bonemask"))
    {(void)OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::Animation, item.absolutePath);return;}
	if (item.kind == AssetBrowserItemKind::SourceAsset && scriptExtension == ".vfx")
	{
		SelectProjectGridItem(item);
		(void)OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::Particle, item.absolutePath);
		return;
	}
        if (item.kind == AssetBrowserItemKind::SourceAsset && scriptExtension == ".inputactions")
        { (void)OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::Input, item.absolutePath); return; }
		if (item.kind == AssetBrowserItemKind::SourceAsset && scriptExtension == ".nxml")
	{
		SelectProjectGridItem(item);
		if (!OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::UiDocument, item.absolutePath))
			NLS_LOG_ERROR("Failed to open UI document in Designer: " + item.absolutePath.string());
		return;
	}

	if (item.type == AssetBrowserItemType::Scene)
	{
		EDITOR_EXEC(LoadSceneFromDisk(item.absolutePath.string(), true));
		return;
	}

	if (item.type == AssetBrowserItemType::Prefab)
	{
		const auto projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
        const auto databaseRoots = NLS::Editor::MakeProjectEditorAssetRoots(projectRoot);
        if (!NLS::Editor::AssetDatabase::Refresh(databaseRoots))
        {
			NLS_LOG_ERROR("Failed to refresh asset database before opening prefab: " + item.dragResourcePath);
			return;
		}
        if (!NLS::Editor::AssetDatabase::IsArtifactManifestCurrentForAssetPath(item.dragResourcePath, false, databaseRoots))
        {
			NLS_LOG_ERROR("Skipped opening stale prefab artifact: " + item.dragResourcePath);
			return;
		}

		const auto prefabSubAssetKey = item.subAssetKey.empty()
			? "prefab:" + std::filesystem::path(item.dragResourcePath).stem().generic_string()
			: item.subAssetKey;
        auto prefab = NLS::Editor::AssetDatabase::LoadPrefabArtifactAtPath(item.dragResourcePath, prefabSubAssetKey, databaseRoots);
        if (!prefab.has_value())
		{
			NLS_LOG_ERROR("Failed to load prefab artifact for prefab stage: " + item.dragResourcePath);
			return;
		}

		auto stage = NLS::Editor::PrefabUtilityFacade().LoadPrefabContents({
			&*prefab,
			prefab->assetId,
			prefabSubAssetKey,
			prefab->generatedModelPrefab || item.generatedReadOnly,
			item.dragResourcePath
		});
		if (stage.status != NLS::Editor::PrefabOperationStatus::Committed)
		{
			for (const auto& diagnostic : stage.diagnostics)
				NLS_LOG_ERROR(diagnostic.code + ": " + diagnostic.message);
			return;
		}

		// Replacing an open Stage destroys its stable object graph. Route the
		// transition through EditorActions so its current Undo generation is
		// invalidated before the new Stage receives a distinct generation.
		if (EDITOR_EXEC(GetContext()).activePrefabStage.has_value() &&
			!EDITOR_EXEC(CloseActivePrefabStage(false)))
		{
			NLS_LOG_ERROR("Failed to close the existing prefab stage before opening: " + item.dragResourcePath);
			return;
		}

		EDITOR_EXEC(GetContext()).activePrefabStage = std::move(stage.stage);
		EDITOR_EXEC(NotifyPrefabStageOpened());
		if (auto* hierarchy = EDITOR_EXEC(GetPanelsManager()).TryGetPanelAs<NLS::Editor::Hierarchy>("Hierarchy"))
			 hierarchy->InvalidateBuild();
		EDITOR_PANEL(NLS::Editor::SceneView, "Scene View").Focus();
		NLS_LOG_INFO("Opened prefab stage: " + item.dragResourcePath);
		return;
	}

	if (item.kind == AssetBrowserItemKind::SourceAsset &&
		item.type == AssetBrowserItemType::Material)
	{
        SelectProjectGridItem(item);
        (void)OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::Material, item.absolutePath);
        return;
	}
    if(item.kind==AssetBrowserItemKind::SourceAsset && (item.absolutePath.extension()==".shader" ||
        item.absolutePath.extension()==".shadergraph" || item.absolutePath.extension()==".shaderfunc"))
    {(void)OpenAssetDocument(EDITOR_EXEC(GetPanelsManager()), AssetDocumentEditor::Material, item.absolutePath);return;}

	SelectProjectGridItem(item);

	if (item.previewableInAssetView)
		PreviewProjectGridItem(item);
}

void AssetBrowser::StartWatchersAsync()
{
	const auto engineAssetFolder = m_engineAssetFolder;
	const auto projectAssetFolder = m_projectAssetFolder;
	try
	{
		m_watcherStartup = ScheduleAssetBrowserJobFuture(
			"AssetBrowser.WatcherStartup",
			[engineAssetFolder, projectAssetFolder]
			{
				WatcherStartupResult result;
				const auto engineWatcherStarted = result.engineAssetsWatcher.Start(engineAssetFolder);
				const auto projectWatcherStarted = result.projectAssetsWatcher.Start(projectAssetFolder);
				auto report = NLS::Editor::BuildAssetWatcherStartupReport(
					engineAssetFolder,
					engineWatcherStarted,
					projectAssetFolder,
					projectWatcherStarted);
				result.diagnostics = std::move(report.diagnostics);
				return result;
			});
		m_watchersStartupQueued = true;
	}
	catch (const std::exception& exception)
	{
		m_watchersStartupQueued = false;
		NLS_LOG_WARNING(std::string("Asset Browser watcher startup failed to schedule: ") + exception.what());
	}
	catch (...)
	{
		m_watchersStartupQueued = false;
		NLS_LOG_WARNING("Asset Browser watcher startup failed to schedule.");
	}
}

void AssetBrowser::StartWatchersSynchronously()
{
	m_watchersStartupQueued = true;
	const auto engineWatcherStarted = m_engineAssetsWatcher.Start(m_engineAssetFolder);
	const auto projectWatcherStarted = m_projectAssetsWatcher.Start(m_projectAssetFolder);
	auto report = NLS::Editor::BuildAssetWatcherStartupReport(
		m_engineAssetFolder,
		engineWatcherStarted,
		m_projectAssetFolder,
		projectWatcherStarted);
	for (const auto& diagnostic : report.diagnostics)
		NLS_LOG_WARNING(diagnostic.message);
}

const NLS::Editor::AssetFileIconSource* NLS::Editor::AssetBrowser::FindVisibleFileIcon(const std::string& key) const
{
    const auto row = m_visibleFileIcons.find(key);
    return row != m_visibleFileIcons.end() ? &row->second : m_pickerIcons.Find(key);
}

void NLS::Editor::AssetBrowser::ReleaseUnusedFileIcon(const std::string& key)
{
    if (m_visibleFileIcons.contains(key) || m_pickerIcons.IsWatched(key))
        return;
    if (!m_thumbnailTexturesDecoding.contains(key))
        m_thumbnailTexturesQueuedForLoad.erase(key);
    m_thumbnailTexturesUsedThisFrame.erase(key);
    m_thumbnailTexturesFailedToLoad.erase(key);
    m_thumbnailTextureColorSpacesByPath.erase(key);
    m_thumbnailTextureRetryAfterFrameByPath.erase(key);
}

void NLS::Editor::AssetBrowser::ReleasePickerIcons(const std::vector<std::string>& keys)
{
    if (keys.empty())
        return;
    for (const auto& key : keys)
        if (!m_visibleThumbnailImagePaths.contains(key))
            ReleaseUnusedFileIcon(key);
    std::erase_if(m_thumbnailTextureLoadQueue, [this](const auto& path)
                  { return !m_thumbnailTexturesQueuedForLoad.contains(path); });
}

std::unique_ptr<NLS::UI::Image> NLS::Editor::AssetBrowser::MakeReferenceImage(
    const std::string& name, const EditorAssetDragPayload& payload, const std::shared_ptr<uint64_t>& revision)
{
    if (GetEditorAssetDragPayloadArtifactType(payload) != Core::ArtifactType::Texture)
        return {};
    Core::AssetReference reference;
    reference.guid = GetEditorAssetDragPayloadGuid(payload);
    reference.path = GetEditorAssetDragPayloadPath(payload);
    reference.subAssetKey = GetEditorAssetDragPayloadSubAssetKey(payload);
    return MakeReferenceImage(name, reference, revision);
}

std::unique_ptr<NLS::UI::Image> NLS::Editor::AssetBrowser::MakeReferenceImage(
    const std::string& name, const Core::AssetReference& reference, const std::shared_ptr<uint64_t>& revision)
{
    if (!revision || !m_projectAssetDatabaseSnapshot)
        return {};
    const auto source = ResolveAssetFileIconSource(reference, *m_projectAssetDatabaseSnapshot);
    if (!source)
        return {};
    const auto key = m_pickerIcons.Watch(*source, revision);
    return MakeThumbnailImage(name, ResolveCachedThumbnailTextureHandle(key, true, Render::TextureColorSpace::Linear));
}

std::unique_ptr<NLS::UI::Image> NLS::Editor::AssetBrowser::MakeThumbnailImage(
    const std::string& name, const ThumbnailTextureHandle& texture, bool selected)
{
    if (!texture.textureHandle)
        return {};
    const auto id = UI::UnpackUiTextureId(reinterpret_cast<std::uintptr_t>(texture.textureHandle));
    if (!id || !id->IsValid())
        return {};
    auto image = std::make_unique<UI::Image>(name);
    UI::ImageOptions options;
    options.textureId = id->value;
    options.textureGeneration = id->generation;
    options.textureWidth = texture.width;
    options.textureHeight = texture.height;
    options.fit = UI::EImageFit::Contain;
    if (selected)
        options.tint = {0.85f, 0.9f, 1.0f, 1.0f};
    options.hasTextureUv = true;
    options.uvTopLeft = {texture.uv.u0, texture.uv.v0};
    options.uvBottomRight = {texture.uv.u1, texture.uv.v1};
    (void)image->Synchronize(options);
    image->SetInteractive(false);
    return image;
}

std::shared_ptr<const NLS::Editor::AssetThumbnailServiceResult> NLS::Editor::AssetBrowser::RequestSearchPreview(
    const EditorAssetDragPayload& payload, const bool selected)
{
    if (!m_projectAssetDatabaseSnapshot)
        return {};
    AssetBrowserItem item;
    item.assetId = GetEditorAssetDragPayloadAssetId(payload);
    item.sourceAssetPath = GetEditorAssetDragPayloadPath(payload);
    item.projectRelativePath = item.sourceAssetPath;
    item.subAssetKey = GetEditorAssetDragPayloadSubAssetKey(payload);
    item.artifactType = GetEditorAssetDragPayloadArtifactType(payload);
    item.type = AssetBrowserItemTypeForArtifact(item.artifactType, item.sourceAssetPath);
    if (!item.assetId.IsValid() || item.sourceAssetPath.empty())
        return {};
    const auto* manifest = AssetDatabase::FindPublishedManifest(*m_projectAssetDatabaseSnapshot, item.sourceAssetPath, item.assetId);
    if (!manifest || manifest->sourceAssetId != item.assetId)
        return {};
    const auto* artifact = item.subAssetKey.empty() ? manifest->FindPrimaryArtifact() : manifest->FindSubAsset(item.subAssetKey);
    if (!artifact || artifact->artifactType != item.artifactType)
        return {};
    item.artifactPath = artifact->artifactPath;
    if (artifact->subAssetKey != manifest->primarySubAssetKey)
        item.kind = AssetBrowserItemKind::GeneratedSubAsset;
    if (!CanGenerateAssetBrowserThumbnail(item))
        return {};
    if (item.artifactType == Core::ArtifactType::Texture && m_projectAssetDatabaseSnapshot->sources)
    {
        const auto* source = m_projectAssetDatabaseSnapshot->sources->FindById(item.assetId);
        if (source)
        {
            const auto size = Core::FilesystemQuery::FileSize(source->absolutePath);
            if (size.Ok() && CanUseSearchTextureObject(item, size.value))
            {
                if (auto texture = RequestSearchTexture(item))
                    return texture;
            }
        }
    }
    auto context = MakeAssetBrowserThumbnailRequestBuildContext(m_thumbnailFeatureConfig);
    context.assetDatabaseSnapshot = m_projectAssetDatabaseSnapshot;
    context.residentPrefabPreviewRegistry = m_residentPrefabPreviewRegistry;
    auto request = BuildAssetThumbnailRequestForItem(
        ProjectRootFromAssetsFolder(m_projectAssetFolder), item, kAssetBrowserStaticThumbnailSize, context);
    if (!request)
        return {};
    request->priority = selected ? ThumbnailRequestPriority::Visible : ThumbnailRequestPriority::Inspector;
    const auto key = BuildAssetThumbnailPresentationKey(*request);
    auto result = m_thumbnailService.RequestAssetPreview(*request);
    if (result.status == AssetThumbnailServiceStatus::Fresh && AssetBrowserThumbnailResultHasDisplayImage(result))
        return std::make_shared<const AssetThumbnailServiceResult>(std::move(result));
    if (result.status != AssetThumbnailServiceStatus::Pending || key.empty())
        return {};
    auto& channel = m_searchDeliveries[key];
    if (auto existing = channel.lock();
        existing && existing->requestRevision == result.requestRevision && existing->requestSessionId == result.requestSessionId)
        return existing;
    auto delivery = std::make_shared<AssetThumbnailServiceResult>(std::move(result));
    channel = delivery;
    return delivery;
}

std::unique_ptr<NLS::UI::Image> NLS::Editor::AssetBrowser::MakeSearchPreviewImage(
    const std::string& name, const AssetThumbnailServiceResult& result, const std::shared_ptr<uint64_t>& revision)
{
    if (!revision)
        return {};
    if (result.gpuTexture.IsValid() && m_assetThumbnailPool)
    {
        const auto& key = result.cacheEntry ? result.cacheEntry->cacheKey : result.presentationKey;
        if (key.empty() || !m_assetThumbnailPool->Publish(key, result.gpuTextureGeneration, result.gpuTexture))
            return {};
        m_pickerIcons.WatchImage(key, revision);
        m_searchGpuViews.insert_or_assign(key, result.gpuTextureGeneration);
        const auto gpu = m_assetThumbnailPool->Resolve(key, result.gpuTextureGeneration, m_thumbnailTextureFrameSerial);
        if (gpu.IsReady())
        {
            ThumbnailTextureHandle texture;
            texture.textureHandle = gpu.textureId;
            texture.width = gpu.width;
            texture.height = gpu.height;
            return MakeThumbnailImage(name, texture);
        }
    }
    if (result.imagePath.empty())
        return {};
    const auto key = result.imagePath.lexically_normal().generic_string();
    m_pickerIcons.WatchImage(key, revision);
    return MakeThumbnailImage(name, ResolveCachedThumbnailTextureHandle(result.imagePath, true, CachedThumbnailTextureColorSpace(result)));
}

void NLS::Editor::AssetBrowser::DeliverSearchPreview(const AssetThumbnailServiceResult& result)
{
    if (m_searchDeliveries.empty() || result.status != AssetThumbnailServiceStatus::Fresh || !AssetBrowserThumbnailResultHasDisplayImage(result))
        return;
    const auto it = m_searchDeliveries.find(result.presentationKey);
    if (it == m_searchDeliveries.end())
        return;
    auto delivery = it->second.lock();
    if (!delivery || delivery->requestSessionId != result.requestSessionId || delivery->requestRevision != result.requestRevision)
        return;
    *delivery = result;
    m_searchDeliveries.erase(it);
}

std::shared_ptr<const NLS::Editor::AssetThumbnailServiceResult> NLS::Editor::AssetBrowser::RequestSearchTexture(
    const AssetBrowserItem& item)
{
    if (m_thumbnailPipelineShutdown || item.artifactPath.empty() || !Core::ServiceLocator::Contains<Core::TextureManager>())
        return {};
    const auto path = AssetDatabase::ResolveArtifactPathAtPath(
                          *m_projectAssetDatabaseSnapshot, item.sourceAssetPath, item.subAssetKey)
                          .generic_string();
    if (path.empty())
        return {};
    if (auto existing = m_searchTextureLoads.find(path); existing != m_searchTextureLoads.end())
    {
        if (auto delivery = existing->second.delivery.lock())
            return delivery;
        if (existing->second.submitted)
            Core::ServiceLocator::Get<Core::TextureManager>().CancelAsyncArtifact(path);
        m_searchTextureLoads.erase(existing);
    }

    AssetThumbnailRequest request;
    request.projectRoot = ProjectRootFromAssetsFolder(m_projectAssetFolder);
    request.kind = AssetThumbnailKind::Texture;
    request.artifactType = item.artifactType;
    request.assetId = item.assetId;
    request.artifactPath = path;
    request.sourceAssetPath = item.sourceAssetPath;
    request.subAssetKey = item.subAssetKey;
    request.presentationKey = "search-texture/" + item.assetId.ToString() + "/" + path;
    auto result = m_thumbnailService.GetMiniThumbnail(request);
    if (result.gpuTexture.IsValid())
    {
        result.presentationKey = request.presentationKey;
        return std::make_shared<const AssetThumbnailServiceResult>(std::move(result));
    }

    auto& manager = Core::ServiceLocator::Get<Core::TextureManager>();
    const auto load = manager.TryRequestAsyncArtifactForPreview(path, true);
    if (load && !load->pending)
        return {};
    auto pending = std::make_shared<AssetThumbnailServiceResult>();
    pending->status = AssetThumbnailServiceStatus::Pending;
    pending->presentationState = ThumbnailPresentationState::Loading;
    pending->presentationKey = request.presentationKey;
    m_searchTextureLoads.emplace(path, SearchTextureLoad{std::move(request), pending, load.has_value()});
    return pending;
}

void NLS::Editor::AssetBrowser::PumpSearchTextures(const bool reset)
{
    if (reset)
        m_searchGpuViews.clear();
    else if (m_assetThumbnailPool)
    {
        std::erase_if(m_searchGpuViews, [this](const auto& entry)
                      {
            if (!m_pickerIcons.IsWatched(entry.first))
                return true;
            const auto view = m_assetThumbnailPool->Resolve(entry.first, entry.second, m_thumbnailTextureFrameSerial);
            if (!view.IsReady())
                m_pickerIcons.Notify(entry.first);
            return !view.IsReady(); });
    }
    if (m_searchIndexPreparation.valid() && (m_thumbnailPipelineShutdown || m_searchIndexPreparation.wait_for(std::chrono::seconds(0)) == std::future_status::ready))
    {
        // The job borrows the editor's texture manager. Only pipeline teardown may wait for it.
        m_searchIndexPreparation.wait();
        m_searchIndexPreparation = {};
    }
    if (m_searchTextureLoads.empty())
        return;
    if (!Core::ServiceLocator::Contains<Core::TextureManager>())
    {
        m_searchTextureLoads.clear();
        return;
    }

    auto& manager = Core::ServiceLocator::Get<Core::TextureManager>();
    std::unordered_set<std::string> active;
    for (auto it = m_searchTextureLoads.begin(); it != m_searchTextureLoads.end();)
    {
        auto& load = it->second;
        if (reset || load.delivery.expired())
        {
            if (load.submitted)
                manager.CancelAsyncArtifact(it->first);
            it = m_searchTextureLoads.erase(it);
            continue;
        }
        if (!load.submitted)
        {
            if (m_searchIndexPreparation.valid())
            {
                ++it;
                continue;
            }
            const auto submitted = manager.TryRequestAsyncArtifactForPreview(it->first, true);
            if (!submitted)
            {
                // A dirty alias index cannot be rebuilt by the non-blocking preview probe.
                try
                {
                    m_searchIndexPreparation = ScheduleAssetBrowserJobFuture(
                        "AssetBrowser.PrepareSearchTextureIndex", [&manager, path = it->first]
                        { (void)manager.PinArtifactResource(path); });
                }
                catch (const std::exception&)
                {
                    it = m_searchTextureLoads.erase(it);
                    continue;
                }
                ++it;
                continue;
            }
            load.submitted = submitted->pending;
            if (!load.submitted)
            {
                if (auto delivery = load.delivery.lock(); delivery && submitted->resource)
                {
                    *delivery = m_thumbnailService.GetMiniThumbnail(load.request);
                    delivery->presentationKey = load.request.presentationKey;
                }
                it = m_searchTextureLoads.erase(it);
                continue;
            }
        }
        active.insert(it->first);
        ++it;
    }
    if (active.empty())
        return;

    manager.PumpAsyncLoadsForPaths(active, 1u);
    using State = Core::TextureManager::AsyncArtifactLoadProbeResult;
    for (auto it = m_searchTextureLoads.begin(); it != m_searchTextureLoads.end();)
    {
        if (!it->second.submitted)
        {
            ++it;
            continue;
        }
        const auto state = manager.TryProbeAsyncArtifactLoad(it->first);
        if (state == State::Pending || state == State::Busy)
        {
            ++it;
            continue;
        }
        if (auto delivery = it->second.delivery.lock())
        {
            auto ready = m_thumbnailService.GetMiniThumbnail(it->second.request);
            ready.presentationKey = it->second.request.presentationKey;
            *delivery = std::move(ready);
        }
        it = m_searchTextureLoads.erase(it);
    }
}
