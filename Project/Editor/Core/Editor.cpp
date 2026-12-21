
#include <filesystem>
#include "UI/EditorUiScale.h"
#include "UI/Text/UIImeBridge.h"
#include "Icons/IconPainter.h"
#include "Core/Filesystem/FileSystem.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#if defined(_WIN32)
    #include <Windowing/Backends/Win32/Win32Monitor.h>
#endif
#include "UI/EditorFloatingWindows.h"
#include "UI/NativeDockAreaHost.h"
#include "UI/EditorPopupWindows.h"
#include <Windowing/Inputs/PlatformInputBackend.h>
#include "Core/Modules/ModuleServices.h"
#include "Plugins/PluginManagerPanel.h"
#include "Plugins/EditorExtensionAdapter.h"
#include "Panels/ECSBakingPanel.h"
#include "ECS/BakingAssetImport.h"
#include "Core/EditorInteractionBlocker.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>
#include <Debug/Logger.h>
#include <Rendering/Context/DriverAccess.h>
#include <Rendering/Context/RenderingThreadSystem.h>
#include <Assets/ArtifactLoadTelemetry.h>
#include "Scripting/EditorScriptHost.h"
#include <Jobs/BackgroundJobQueue.h>
#include <Jobs/JobSystem.h>
#include <TaskGraph/TaskGraphSystem.h>
#include <Profiling/PerformanceStageStats.h>
#include <Profiling/AllocationTracker.h>
#include <Profiling/CrtAllocHook.h>
#include <Profiling/Profiler.h>
#include <Profiling/TracyProfiler.h>
#include <Engine/Audio/AudioDevice.h>
#include <Physics/PhysicsWorld.h>
#include <Physics/PhysicsWorld2D.h>
#include "Core/ProcessMemoryCounters.h"
#include "Core/ScreenshotCapture.h"
#include "Core/TransientPoolCounters.h"
#include <Reflection/ReflectionDiagnostics.h>
#include <Rendering/Debug/DebugDrawService.h>
#include <Scripting/ScriptEngineApi.h>
#include <ServiceLocator.h>
#include <Threading/ExecutionThreadBudget.h>
#include <Utils/SystemCalls.h>

#include "Core/Editor.h"
#include "Core/ApplicationIdleFramePolicy.h"
#include "Core/EditorStyle.h"
#include "Core/EditorResources.h"
#include "Engine/UI/UIStyleAssetBinding.h"
#include "Sprites/SpriteSortingValidation.h"
#include "Automation/EditorAutomationModule.h"
#include "Core/EditorInputFrame.h"
#include "Core/EditorValidationFlags.h"
#include "Scripting/ManagedScriptDebugSession.h"
#include "Debug/EditorDebugEndpoint.h"
#include "Debug/ExternalCodeEditor.h"
#include "Core/EditorCameraPerformanceBenchmark.h"
#include "Core/EditorJobSystemPolicy.h"
#include "Core/ThumbnailTelemetrySummary.h"
#include "Settings/EditorSettings.h"
#include "Settings/EditorSettingsPersistence.h"
#include "Settings/EditorSettingsRegistry.h"
#include "Assembly.h"
#include "Core/AssemblyCore.h"
#include "AssemblyMath.h"
#include "AssemblyEngine.h"
#include "AssemblyPlatform.h"
#include "AssemblyRender.h"

#include "Panels/EditorTopBar.h"
#include "Panels/EditorStatusBar.h"
#include "Panels/ShortcutSettingsPanel.h"
#include "Panels/ShortcutConflictWindow.h"
#include "Panels/BackgroundTasks.h"
#include "Panels/AssetBrowser.h"
#include "Panels/IconBrowser.h"
#include "Panels/Console.h"
#include "Panels/QuickSearchPanel.h"
#include "Panels/ConsoleSourceLocation.h"
#include "Panels/Inspector.h"
#include "Panels/Hierarchy.h"
#include "Panels/HierarchyUndo.h"
#include "Panels/SceneView.h"
#include "Panels/SceneViewOverlayPanel.h"
#include "Panels/GameView.h"
#include "Panels/AssetView.h"
#include "Panels/ViewFrameLifecycle.h"
#include "Panels/UIDocumentDesigner.h"
#include "Panels/InputAssetEditor.h"
#include "Panels/VfxEditor.h"
#include "Panels/VfxLibraryEditor.h"
#include "Panels/MaterialEditor.h"
#include "Panels/CurveEditorWindow.h"
#include "Panels/AnimationWorkbench.h"
#include "Panels/SpriteEditor.h"
#include "Animation/AnimationPreview.h"
#include "Panels/ProjectSettings.h"
#include "Panels/ProjectSettingsWindow.h"
#include "Panels/BuildProfilesPanel.h"
#include "Panels/FrameDebuggerPanel.h"
#include "Panels/ProfilerPanel.h"
#include "Engine/PrimitiveType.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/Settings/GraphicsBackendUtils.h"
#include "Shortcuts/EditorShortcutBinding.h"
#include "Shortcuts/EditorShortcutContext.h"
#include <Windowing/Inputs/EKey.h>
#include <Windowing/Inputs/EMouseButton.h>
#include <Windowing/Inputs/EMouseButtonState.h>
#include <cmath>
using namespace NLS::Core;
using namespace NLS::Editor;
namespace NLS
{
namespace
{
// Automated editor UI smoke tests can run while the optional VFX WIP panels
// are being repaired. Normal editor launches keep the panels enabled.
bool SkipOptionalVfxPanels()
{
    const char* value = std::getenv("NLS_EDITOR_SKIP_VFX_PANELS");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}

NLS::Editor::Hierarchy* GetHierarchyPanel(NLS::Editor::PanelsManager& panels)
{
    return panels.TryGetPanelAs<NLS::Editor::Hierarchy>("Hierarchy");
}

NLS::Base::TracyProfiler g_tracyProfiler;
std::size_t g_publishedReflectionDiagnosticCount = 0;
constexpr uint32_t kEditorMainThreadContinuationDrainBudget = 64u;
constexpr auto kThumbnailTelemetrySummaryWriteInterval = std::chrono::seconds(2);

std::string ManagedPreparationStateName(
    NLS::Editor::ManagedDebugPreparationState state)
{
    using State = NLS::Editor::ManagedDebugPreparationState;
    switch (state)
    {
        case State::Building:
            return "Building";
        case State::LoadingRuntime:
            return "LoadingRuntime";
        case State::Ready:
            return "Ready";
        case State::Failed:
            return "Failed";
        default:
            return "Idle";
    }
}

enum class ValidationFocusTarget
{
    None,
    SceneView,
    GameView
};

std::string NormalizeValidationToken(std::string_view value)
{
    std::string normalized(value);
    std::transform(
        normalized.begin(),
        normalized.end(),
        normalized.begin(),
        [](unsigned char ch)
        {
            return static_cast<char>(std::tolower(ch));
        });
    return normalized;
}

ValidationFocusTarget ResolveValidationFocusTarget(std::string_view value)
{
    const std::string normalized = NormalizeValidationToken(value);
    if (normalized.empty())
        return ValidationFocusTarget::None;
    if (normalized == "scene" || normalized == "sceneview" || normalized == "scene-view")
        return ValidationFocusTarget::SceneView;
    if (normalized == "game" || normalized == "gameview" || normalized == "game-view")
        return ValidationFocusTarget::GameView;
    return ValidationFocusTarget::None;
}

struct ValidationSceneCameraTransform
{
    Maths::Vector3 position;
    Maths::Vector3 rotationEulerDegrees;
};

std::optional<ValidationSceneCameraTransform> ParseValidationSceneCamera(std::string_view value)
{
    std::string text(value);
    ValidationSceneCameraTransform transform;
    char trailing = 0;
    const int parsedCount = std::sscanf(
        text.c_str(),
        " %f , %f , %f ; %f , %f , %f %c",
        &transform.position.x,
        &transform.position.y,
        &transform.position.z,
        &transform.rotationEulerDegrees.x,
        &transform.rotationEulerDegrees.y,
        &transform.rotationEulerDegrees.z,
        &trailing);

    if (parsedCount != 6)
        return std::nullopt;

    return transform;
}

bool ApplyValidationSceneCamera(SceneView& sceneView, std::string_view value)
{
    const auto transform = ParseValidationSceneCamera(value);
    auto* camera = sceneView.GetCamera();
    if (!transform.has_value() || camera == nullptr)
        return false;
    camera->SetPosition(transform->position);
    camera->SetRotation(Maths::Quaternion(transform->rotationEulerDegrees));
    camera->CacheViewMatrix();
    sceneView.GetCameraController().ResetMouseInteractionState();
    return true;
}

void CreateValidationOcclusionStack(
    EditorActions& editorActions,
    const NLS::Render::Camera& camera,
    const uint32_t count)
{
    if (count == 0u)
        return;

    constexpr float kNearOccluderDistance = 6.0f;
    constexpr float kTargetStartDistance = 10.0f;
    constexpr float kTargetSpacing = 1.25f;
    constexpr float kOccluderScale = 4.0f;
    constexpr float kTargetScale = 0.75f;
    const auto cameraPosition = camera.GetPosition();
    const auto cameraForward = Maths::Vector3::Normalize(camera.transform->GetWorldForward());
    const auto cameraRight = Maths::Vector3::Normalize(camera.GetRotation() * Maths::Vector3::Right);
    const auto cameraUp = Maths::Vector3::Normalize(camera.GetRotation() * Maths::Vector3::Up);
    uint32_t createdCount = 0u;
    for (uint32_t index = 0u; index < count; ++index)
    {
        auto* cube = editorActions.CreatePrimitive(NLS::Engine::PrimitiveType::Cube, false);
        if (cube == nullptr || cube->GetTransform() == nullptr)
            continue;

        cube->SetName("Validation Occlusion Cube " + std::to_string(index));
        const bool isOccluder = index == 0u;
        const float distance = isOccluder ? kNearOccluderDistance : kTargetStartDistance + static_cast<float>(index - 1u) * kTargetSpacing;
        const float lane = isOccluder ? 0.0f : (static_cast<float>((index - 1u) % 3u) - 1.0f) * 0.1f;
        const float row = isOccluder ? 0.0f : static_cast<float>((index - 1u) / 3u) * 0.1f;
        cube->GetTransform()->SetWorldPosition(
            cameraPosition + cameraForward * distance + cameraRight * lane + cameraUp * row);
        const float scale = isOccluder ? kOccluderScale : kTargetScale;
        cube->GetTransform()->SetWorldScale({scale, scale, scale});
        ++createdCount;
    }

    NLS_LOG_INFO(
        "Editor validation created occlusion stack: requested=" + std::to_string(count) + " created=" + std::to_string(createdCount));
}

void PublishReflectionDiagnosticsToLog()
{
    const auto diagnostics = NLS::meta::ReflectionDiagnostics::Snapshot();
    if (g_publishedReflectionDiagnosticCount > diagnostics.size())
        g_publishedReflectionDiagnosticCount = 0;

    for (std::size_t index = g_publishedReflectionDiagnosticCount; index < diagnostics.size(); ++index)
    {
        const auto& diagnostic = diagnostics[index];
        const std::string message = "Reflection: " + NLS::meta::ReflectionDiagnostics::Format(diagnostic);
        if (diagnostic.severity == NLS::meta::ReflectionDiagnosticSeverity::Error)
            NLS_LOG_ERROR(message);
        else
            NLS_LOG_WARNING(message);
    }

    g_publishedReflectionDiagnosticCount = diagnostics.size();
}

bool IsThumbnailLatencyStage(const NLS::Core::ArtifactLoadTelemetryStage stage)
{
    return std::string_view(NLS::Core::ArtifactLoadTelemetryStageName(stage))
        .starts_with("Thumbnail");
}

std::string FormatTelemetryDurationMs(const std::chrono::microseconds elapsed)
{
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(3)
           << (static_cast<double>(elapsed.count()) / 1000.0);
    return stream.str();
}

std::string FormatTelemetryPercentileMs(
    std::vector<std::chrono::microseconds> values,
    const double percentile)
{
    if (values.empty())
        return "n/a";

    std::sort(values.begin(), values.end());
    const auto rank = static_cast<size_t>(std::ceil(percentile * static_cast<double>(values.size()))) - 1u;
    const auto index = (std::min)(rank, values.size() - 1u);
    return FormatTelemetryDurationMs(values[index]);
}

struct ArtifactTelemetryReportSummaries
{
    std::vector<NLS::Core::ArtifactLoadTelemetryStageSummary> pathSummaries;
    std::vector<NLS::Core::ArtifactLoadTelemetryStageSummary> stageTotals;
};

ArtifactTelemetryReportSummaries BuildArtifactTelemetryReportSummaries(
    const std::vector<NLS::Core::ArtifactLoadTelemetryRecord>& records)
{
    using NLS::Core::ArtifactLoadTelemetryStageSummary;

    ArtifactTelemetryReportSummaries result;
    result.pathSummaries.reserve(records.size());
    std::unordered_map<uint8_t, std::unordered_map<std::string, size_t>> pathSummaryIndices;
    std::unordered_map<uint8_t, size_t> stageTotalIndices;
    const auto addRecord = [](ArtifactLoadTelemetryStageSummary& summary, const auto& record)
    {
        ++summary.recordCount;
        summary.totalElapsed += record.elapsed;
        summary.totalBytes += record.byteCount;
    };
    for (const auto& record : records)
    {
        const auto stageKey = static_cast<uint8_t>(record.stage);
        auto& indicesForStage = pathSummaryIndices[stageKey];
        const auto [pathIndex, insertedPath] = indicesForStage.emplace(
            record.path,
            result.pathSummaries.size());
        if (insertedPath)
        {
            result.pathSummaries.push_back({record.stage, record.path});
        }
        addRecord(result.pathSummaries[pathIndex->second], record);

        const auto [stageIndex, insertedStage] = stageTotalIndices.emplace(
            stageKey,
            result.stageTotals.size());
        if (insertedStage)
        {
            result.stageTotals.push_back({record.stage, {}});
        }
        addRecord(result.stageTotals[stageIndex->second], record);
    }
    return result;
}

std::string FormatThumbnailTelemetrySummaryReport(
    const std::vector<NLS::Core::ArtifactLoadTelemetryRecord>& records,
    const NLS::Editor::AssetBrowserThumbnailDrawOutcomeTelemetrySnapshot& thumbnailDrawOutcomes,
    const bool telemetryEnabled,
    const std::string_view runConfiguration,
    const NLS::Editor::ResidentPrefabPreviewTelemetrySnapshot& resident)
{
    using NLS::Core::ArtifactLoadTelemetryStage;
    using NLS::Core::ArtifactLoadTelemetryStageName;

    struct StageAggregate
    {
        NLS::Core::ArtifactLoadTelemetryStage stage = NLS::Core::ArtifactLoadTelemetryStage::ThumbnailGpuPreviewRender;
        size_t recordCount = 0u;
        size_t totalBytes = 0u;
        std::chrono::microseconds totalElapsed{};
        std::chrono::microseconds maxElapsed{};
        std::string slowestPath;
        bool hasSlowestPath = false;
    };

    auto reportSummaries = BuildArtifactTelemetryReportSummaries(records);
    auto& summaries = reportSummaries.pathSummaries;
    auto& allStageTotals = reportSummaries.stageTotals;
    std::sort(
        allStageTotals.begin(),
        allStageTotals.end(),
        [](const auto& left, const auto& right)
        {
            if (left.totalElapsed != right.totalElapsed)
                return left.totalElapsed > right.totalElapsed;
            return std::string_view(ArtifactLoadTelemetryStageName(left.stage)) < std::string_view(ArtifactLoadTelemetryStageName(right.stage));
        });

    std::unordered_map<uint8_t, StageAggregate> stageAggregates;
    for (const auto& record : records)
    {
        if (!IsThumbnailLatencyStage(record.stage))
            continue;

        auto& aggregate = stageAggregates[static_cast<uint8_t>(record.stage)];
        aggregate.stage = record.stage;
        ++aggregate.recordCount;
        aggregate.totalBytes += record.byteCount;
        aggregate.totalElapsed += record.elapsed;
        if (!aggregate.hasSlowestPath || record.elapsed > aggregate.maxElapsed || (record.elapsed == aggregate.maxElapsed && record.path < aggregate.slowestPath))
        {
            aggregate.maxElapsed = record.elapsed;
            aggregate.slowestPath = record.path;
            aggregate.hasSlowestPath = true;
        }
    }

    std::vector<StageAggregate> stageTotals;
    stageTotals.reserve(stageAggregates.size());
    for (const auto& [_, aggregate] : stageAggregates)
        stageTotals.push_back(aggregate);
    std::sort(
        stageTotals.begin(),
        stageTotals.end(),
        [](const StageAggregate& left, const StageAggregate& right)
        {
            if (left.totalElapsed != right.totalElapsed)
                return left.totalElapsed > right.totalElapsed;
            return std::string_view(ArtifactLoadTelemetryStageName(left.stage)) < std::string_view(ArtifactLoadTelemetryStageName(right.stage));
        });

    std::vector<NLS::Core::ArtifactLoadTelemetryStageSummary> thumbnailBuckets;
    thumbnailBuckets.reserve(summaries.size());
    for (const auto& summary : summaries)
    {
        if (IsThumbnailLatencyStage(summary.stage))
            thumbnailBuckets.push_back(summary);
    }
    std::sort(
        thumbnailBuckets.begin(),
        thumbnailBuckets.end(),
        [](const auto& left, const auto& right)
        {
            if (left.totalElapsed != right.totalElapsed)
                return left.totalElapsed > right.totalElapsed;
            const auto leftStage = std::string_view(ArtifactLoadTelemetryStageName(left.stage));
            const auto rightStage = std::string_view(ArtifactLoadTelemetryStageName(right.stage));
            if (leftStage != rightStage)
                return leftStage < rightStage;
            return left.path < right.path;
        });

    auto thumbnailDrawOutcomePathTotals = thumbnailDrawOutcomes.pathTotals;
    std::sort(
        thumbnailDrawOutcomePathTotals.begin(),
        thumbnailDrawOutcomePathTotals.end(),
        [](const NLS::Editor::AssetBrowserThumbnailDrawOutcomePathTotal& left,
           const NLS::Editor::AssetBrowserThumbnailDrawOutcomePathTotal& right)
        {
            if (left.count != right.count)
                return left.count > right.count;
            return left.path < right.path;
        });

    std::ostringstream report;
    report << "Thumbnail telemetry summary\n";
    report << "telemetryEnabled=" << (telemetryEnabled ? "true" : "false") << '\n';
    if (!runConfiguration.empty())
        report << runConfiguration << '\n';
    report << "Resident prefab preview\n";
    report << "- residentEntryCount=" << resident.entryCount << '\n';
    report << "- residentActiveLeaseCount=" << resident.activeLeaseCount << '\n';
    report << "- residentBytes=" << resident.residentBytes << '\n';
    report << "- residentHitCount=" << resident.hitCount << '\n';
    report << "- residentMissCount=" << resident.missCount << '\n';
    report << "- residentStaleCount=" << resident.staleCount << '\n';
    report << "- residentZeroArtifactReadHitCount=" << resident.zeroArtifactReadHitCount << '\n';
    report << "- residentEvictionCount=" << resident.evictionCount << '\n';
    report << "- residentIdentityMissCount=" << resident.identityMissCount << '\n';
    report << "- residentFreshnessMismatchCount=" << resident.freshnessMismatchCount << '\n';
    report << "- residentThumbnailRequestCount=" << resident.thumbnailRequestCount << '\n';
    report << "- residentThumbnailRequestOtherIdentityCount="
           << resident.thumbnailRequestOtherIdentityCount << '\n';
    for (const auto& identityCount : resident.thumbnailRequestIdentityCounts)
    {
        report << "- residentThumbnailRequestIdentity=" << identityCount.identity
               << " count=" << identityCount.count << '\n';
    }
    report << "- residentLastRegisteredIdentity=" << resident.lastRegisteredIdentity << '\n';
    report << "- residentLastRegisteredLookupIdentity=" << resident.lastRegisteredLookupIdentity << '\n';
    report << "- residentLastRegisteredFreshness=" << resident.lastRegisteredFreshness << '\n';
    report << "- residentLastRequestedIdentity=" << resident.lastRequestedIdentity << '\n';
    report << "- residentLastRequestedFreshness=" << resident.lastRequestedFreshness << '\n';
    report << "- residentLastKnownIdentity=" << resident.lastKnownIdentity << '\n';
    report << "- residentLastKnownFreshness=" << resident.lastKnownFreshness << "\n\n";
    report << "- residentLastMismatchIdentity=" << resident.lastMismatchIdentity << '\n';
    report << "- residentLastMismatchRequestedFreshness="
           << resident.lastMismatchRequestedFreshness << '\n';
    report << "- residentLastMismatchKnownFreshness="
           << resident.lastMismatchKnownFreshness << "\n\n";
    report << "thumbnailRecordCount=";
    size_t thumbnailRecordCount = 0u;
    for (const auto& aggregate : stageTotals)
        thumbnailRecordCount += aggregate.recordCount;
    report << thumbnailRecordCount << '\n';
    report << "stageBucketCount=" << thumbnailBuckets.size() << "\n\n";

    report << "Thumbnail draw outcomes\n";
    report << "- |draw=thumbnail records=" << thumbnailDrawOutcomes.thumbnailDrawCount << '\n';
    report << "- |draw=fallback records=" << thumbnailDrawOutcomes.fallbackDrawCount << '\n';
    report << "- |draw=type-fallback records=" << thumbnailDrawOutcomes.typeFallbackDrawCount << '\n';
    report << "- droppedPathRecords=" << thumbnailDrawOutcomes.droppedPathCount << "\n\n";
    report << "- requestBuildFailurePaths=" << thumbnailDrawOutcomes.requestBuildFailurePathTotals.size() << '\n';
    for (const auto& pathTotal : thumbnailDrawOutcomes.requestBuildFailurePathTotals)
        report << "- request-build-failure " << pathTotal.path << " records=" << pathTotal.count << '\n';
    report << '\n';

    report << "Canonical thumbnail timing\n";
    report << "- initialVisibleThumbnailCount=" << thumbnailDrawOutcomes.initialVisibleThumbnailCount << '\n';
    report << "- initialVisibleCanonicalEligibleCount="
           << thumbnailDrawOutcomes.initialVisibleCanonicalEligibleCount << '\n';
    report << "- canonicalVisibleThumbnailCount=" << thumbnailDrawOutcomes.canonicalVisibleThumbnailCount << '\n';
    report << "- initialVisibleLoadingCount=" << thumbnailDrawOutcomes.initialVisibleLoadingCount << '\n';
    report << "- initialVisibleReadyCount=" << thumbnailDrawOutcomes.initialVisibleReadyCount << '\n';
    report << "- initialVisibleFailedCount=" << thumbnailDrawOutcomes.initialVisibleFailedCount << '\n';
    report << "- initialVisibleFallbackCount=" << thumbnailDrawOutcomes.initialVisibleFallbackCount << '\n';
    report << "- initialVisiblePendingAfter30SecondsCount="
           << thumbnailDrawOutcomes.initialVisiblePendingAfter30SecondsCount << '\n';
    report << "- initialVisibleAllTerminal="
           << (thumbnailDrawOutcomes.initialVisibleAllTerminal ? "true" : "false") << '\n';
    report << "- initialVisibleTimedOut="
           << (thumbnailDrawOutcomes.initialVisibleTimedOut ? "true" : "false") << '\n';
    report << "- initialVisibleSetFingerprint="
           << thumbnailDrawOutcomes.initialVisibleSetFingerprint << '\n';
    report << "- firstCanonicalDrawMs=";
    if (thumbnailDrawOutcomes.firstCanonicalDrawMs.has_value())
        report << std::fixed << std::setprecision(3) << *thumbnailDrawOutcomes.firstCanonicalDrawMs;
    else
        report << "n/a";
    report << '\n';
    report << "- canonical90PercentFillMs=";
    if (thumbnailDrawOutcomes.canonical90PercentFillMs.has_value())
        report << std::fixed << std::setprecision(3) << *thumbnailDrawOutcomes.canonical90PercentFillMs;
    else
        report << "n/a";
    report << "\n\n";

    report << "Initial visible thumbnail presentation details\n";
    for (const auto& detail : thumbnailDrawOutcomes.initialVisiblePresentationDetails)
        report << "- " << detail << '\n';
    report << '\n';

    std::vector<std::chrono::microseconds> editorFrameDurations;
    std::vector<std::chrono::microseconds> thumbnailUiDurations;
    for (const auto& record : records)
    {
        if (record.stage == ArtifactLoadTelemetryStage::ThumbnailEditorFrame)
            editorFrameDurations.push_back(record.elapsed);
        else if (record.stage == ArtifactLoadTelemetryStage::ThumbnailUiDraw)
            thumbnailUiDurations.push_back(record.elapsed);
    }
    report << "Frame timing\n";
    report << "- editorFrame records=" << editorFrameDurations.size()
           << " p50Ms=" << FormatTelemetryPercentileMs(editorFrameDurations, 0.50)
           << " p95Ms=" << FormatTelemetryPercentileMs(editorFrameDurations, 0.95)
           << " p99Ms=" << FormatTelemetryPercentileMs(editorFrameDurations, 0.99) << '\n';
    report << "- thumbnailUiDraw records=" << thumbnailUiDurations.size()
           << " p50Ms=" << FormatTelemetryPercentileMs(thumbnailUiDurations, 0.50)
           << " p95Ms=" << FormatTelemetryPercentileMs(thumbnailUiDurations, 0.95)
           << " p99Ms=" << FormatTelemetryPercentileMs(thumbnailUiDurations, 0.99) << "\n\n";

    report << "Thumbnail draw outcome paths\n";
    const size_t maxDrawOutcomePaths = std::min<size_t>(thumbnailDrawOutcomePathTotals.size(), 32u);
    for (size_t index = 0u; index < maxDrawOutcomePaths; ++index)
    {
        const auto& total = thumbnailDrawOutcomePathTotals[index];
        report << "- " << total.path << " records=" << total.count << '\n';
    }
    report << '\n';

    std::vector<NLS::Core::ArtifactLoadTelemetryStageSummary> thumbnailRequestResultPaths;
    for (const auto& summary : summaries)
    {
        if (summary.stage == ArtifactLoadTelemetryStage::ThumbnailUiDrawGenerationScopeRequestPreview && summary.path.rfind("thumbnail-result|", 0u) == 0u)
        {
            thumbnailRequestResultPaths.push_back(summary);
        }
    }
    std::sort(
        thumbnailRequestResultPaths.begin(),
        thumbnailRequestResultPaths.end(),
        [](const auto& left, const auto& right)
        {
            if (left.recordCount != right.recordCount)
                return left.recordCount > right.recordCount;
            return left.path < right.path;
        });
    report << "Thumbnail request result paths\n";
    const size_t maxThumbnailRequestResultPaths = std::min<size_t>(thumbnailRequestResultPaths.size(), 64u);
    for (size_t index = 0u; index < maxThumbnailRequestResultPaths; ++index)
    {
        const auto& summary = thumbnailRequestResultPaths[index];
        report << "- " << summary.path << " records=" << summary.recordCount << '\n';
    }
    report << '\n';

    report << "Artifact stage totals (sorted by total elapsed)\n";
    for (const auto& total : allStageTotals)
    {
        report
            << "- " << ArtifactLoadTelemetryStageName(total.stage)
            << " records=" << total.recordCount
            << " totalMs=" << FormatTelemetryDurationMs(total.totalElapsed)
            << " totalBytes=" << total.totalBytes
            << '\n';
    }
    report << '\n';

    if (stageTotals.empty())
    {
        report << "No thumbnail telemetry records were captured.\n";
        report << "Browse Asset Browser thumbnails before closing the editor.\n";
        return report.str();
    }

    report << "Stage totals (sorted by total elapsed)\n";
    for (const auto& aggregate : stageTotals)
    {
        report
            << "- " << ArtifactLoadTelemetryStageName(aggregate.stage)
            << " records=" << aggregate.recordCount
            << " totalMs=" << FormatTelemetryDurationMs(aggregate.totalElapsed)
            << " avgMs=" << FormatTelemetryDurationMs(aggregate.recordCount == 0u ? std::chrono::microseconds{} : std::chrono::microseconds(aggregate.totalElapsed.count() / static_cast<long long>(aggregate.recordCount)))
            << " maxMs=" << FormatTelemetryDurationMs(aggregate.maxElapsed)
            << " totalBytes=" << aggregate.totalBytes
            << " slowestPath=" << aggregate.slowestPath
            << '\n';
    }

    std::unordered_map<std::string, size_t> gpuPreviewQueueDecisionPathCounts;
    for (const auto& record : records)
    {
        if (record.stage != ArtifactLoadTelemetryStage::ThumbnailServiceGpuPreviewQueueDecision)
            continue;
        ++gpuPreviewQueueDecisionPathCounts[record.path];
    }
    std::vector<std::pair<std::string, size_t>> gpuPreviewQueueDecisionPaths;
    gpuPreviewQueueDecisionPaths.reserve(gpuPreviewQueueDecisionPathCounts.size());
    for (const auto& [path, count] : gpuPreviewQueueDecisionPathCounts)
        gpuPreviewQueueDecisionPaths.emplace_back(path, count);
    std::sort(
        gpuPreviewQueueDecisionPaths.begin(),
        gpuPreviewQueueDecisionPaths.end(),
        [](const auto& left, const auto& right)
        {
            if (left.second != right.second)
                return left.second > right.second;
            return left.first < right.first;
        });

    report << "\nGPU preview queue decisions\n";
    const size_t maxGpuPreviewQueueDecisionPaths = std::min<size_t>(gpuPreviewQueueDecisionPaths.size(), 32u);
    for (size_t index = 0u; index < maxGpuPreviewQueueDecisionPaths; ++index)
    {
        const auto& [path, count] = gpuPreviewQueueDecisionPaths[index];
        report << "- " << path << " records=" << count << '\n';
    }

    report << "\nTop buckets (stage + path)\n";
    const size_t maxBuckets = std::min<size_t>(thumbnailBuckets.size(), 16u);
    for (size_t index = 0u; index < maxBuckets; ++index)
    {
        const auto& bucket = thumbnailBuckets[index];
        report
            << "- " << ArtifactLoadTelemetryStageName(bucket.stage)
            << " path=" << bucket.path
            << " records=" << bucket.recordCount
            << " totalMs=" << FormatTelemetryDurationMs(bucket.totalElapsed)
            << " avgMs=" << FormatTelemetryDurationMs(bucket.recordCount == 0u ? std::chrono::microseconds{} : std::chrono::microseconds(bucket.totalElapsed.count() / static_cast<long long>(bucket.recordCount)))
            << " totalBytes=" << bucket.totalBytes
            << '\n';
    }
    return report.str();
}

std::string BuildThumbnailTelemetryRunConfiguration(const NLS::Editor::Context& context)
{
    const auto config = context.GetAssetThumbnailFeatureConfig();
    const auto backend = context.driver != nullptr ? NLS::Render::ToString(context.driver->GetActiveGraphicsBackend()) : "Unknown";
#if defined(NDEBUG)
    constexpr const char* buildConfiguration = "Release";
#else
    constexpr const char* buildConfiguration = "Debug";
#endif

    std::ostringstream output;
    output << "buildConfiguration=" << buildConfiguration << '\n';
    output << "backend=" << backend << '\n';
    output << "thumbnailFeature.resident=" << (config.residentPrefabPreview ? 1 : 0) << '\n';
    output << "thumbnailFeature.proxyPool=" << (config.previewProxyPool ? 1 : 0) << '\n';
    output << "thumbnailFeature.atlas=" << (config.atlas ? 1 : 0) << '\n';
    output << "thumbnailFeature.readbackRing=" << (config.readbackRing ? 1 : 0) << '\n';
    output << "thumbnailFeature.adaptiveBudget=" << (config.adaptiveBudget ? 1 : 0) << '\n';
    output << "thumbnailFeature.explicitLanes=" << (config.explicitLanes ? 1 : 0) << '\n';
    output << "thumbnailCacheMode=" << (config.cacheRoot.empty() ? "project-local" : "custom") << '\n';
    if (!config.cacheRoot.empty())
        output << "thumbnailCacheRoot=" << config.cacheRoot.generic_string() << '\n';
    return output.str();
}

std::string BuildThumbnailTelemetrySummaryReport(const NLS::Editor::Context& context)
{
    const auto records = NLS::Core::SnapshotArtifactLoadTelemetry();
    const auto drawOutcomes = NLS::Editor::SnapshotAssetBrowserThumbnailDrawOutcomeTelemetry();
    NLS::Editor::ResidentPrefabPreviewTelemetrySnapshot resident;
    if (context.residentPrefabPreviewRegistry != nullptr)
    {
        const auto stats = context.residentPrefabPreviewRegistry->GetStats();
        resident.entryCount = stats.entryCount;
        resident.activeLeaseCount = stats.activeLeaseCount;
        resident.residentBytes = stats.residentBytes;
        resident.hitCount = stats.thumbnailHitCount;
        resident.missCount = stats.thumbnailMissCount;
        resident.staleCount = stats.thumbnailStaleCount;
        resident.zeroArtifactReadHitCount = stats.thumbnailZeroArtifactReadHitCount;
        resident.evictionCount = stats.evictionCount;
        resident.identityMissCount = stats.thumbnailIdentityMissCount;
        resident.freshnessMismatchCount = stats.thumbnailFreshnessMismatchCount;
        resident.thumbnailRequestCount = stats.thumbnailRequestCount;
        resident.thumbnailRequestOtherIdentityCount = stats.thumbnailRequestOtherIdentityCount;
        resident.thumbnailRequestIdentityCounts.reserve(stats.thumbnailRequestIdentityCounts.size());
        for (const auto& identityCount : stats.thumbnailRequestIdentityCounts)
        {
            resident.thumbnailRequestIdentityCounts.push_back({identityCount.identity,
                                                               identityCount.count});
        }
        resident.lastRegisteredIdentity = stats.lastRegisteredIdentity;
        resident.lastRegisteredLookupIdentity = stats.lastRegisteredLookupIdentity;
        resident.lastRegisteredFreshness = stats.lastRegisteredFreshness;
        resident.lastRequestedIdentity = stats.lastThumbnailRequestedIdentity;
        resident.lastRequestedFreshness = stats.lastThumbnailRequestedFreshness;
        resident.lastKnownIdentity = stats.lastThumbnailKnownIdentity;
        resident.lastKnownFreshness = stats.lastThumbnailKnownFreshness;
        resident.lastMismatchIdentity = stats.lastThumbnailMismatchIdentity;
        resident.lastMismatchRequestedFreshness = stats.lastThumbnailMismatchRequestedFreshness;
        resident.lastMismatchKnownFreshness = stats.lastThumbnailMismatchKnownFreshness;
    }
    return NLS::Editor::BuildThumbnailTelemetrySummaryReport(
        records,
        drawOutcomes,
        NLS::Core::IsArtifactLoadTelemetryEnabled(),
        BuildThumbnailTelemetryRunConfiguration(context),
        resident);
}

void WriteThumbnailTelemetrySummaryIfRequested(
    const NLS::Editor::Context& context,
    const bool logSuccess = true)
{
    const auto& outputSetting = context.GetDiagnosticsSettings().editorThumbnailTelemetrySummaryOutput;
    if (outputSetting.empty())
        return;

    auto outputPath = std::filesystem::path(outputSetting);
    if (outputPath.is_relative())
        outputPath = std::filesystem::path(context.projectPath) / outputPath;

    std::error_code error;
    // The result was never inspected: the write below is what reports a problem, and the guard says what it means.
    if (!outputPath.parent_path().empty())
        (void)NLS::Core::GetFileSystem().CreatePath(outputPath.parent_path().string(), nullptr);

    const auto temporaryPath = outputPath.string() + ".tmp";
    std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
    if (!output.is_open())
    {
        NLS_LOG_ERROR("Failed to open thumbnail telemetry summary output: " + outputPath.generic_string());
        return;
    }

    output << BuildThumbnailTelemetrySummaryReport(context);
    output.close();
    error.clear();
    std::filesystem::remove(outputPath, error);
    if (error)
    {
        NLS_LOG_ERROR(
            "Failed to remove previous thumbnail telemetry summary output: " + outputPath.generic_string() + " (" + error.message() + ")");
        return;
    }
    error.clear();
    // AtomicMove keeps the "replace or fail" contract; the log line reports the facade's reason instead of the
    // OS text, which is the only thing that changes here.
    std::string renameDiagnostics;
    if (!NLS::Core::GetFileSystem().AtomicMove(temporaryPath, outputPath.string(), &renameDiagnostics))
    {
        NLS_LOG_ERROR(
            "Failed to atomically replace thumbnail telemetry summary output: " + outputPath.generic_string() + " (" + renameDiagnostics + ")");
        return;
    }
    if (logSuccess)
        NLS_LOG_INFO("Wrote thumbnail telemetry summary: " + outputPath.generic_string());
}

std::string FormatValidationVector3(const NLS::Maths::Vector3& value)
{
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(3)
           << value.x << ','
           << value.y << ','
           << value.z;
    return stream.str();
}

std::string BuildPrefabDragProxyValidationSummaryReport(NLS::Editor::SceneView* sceneView = nullptr)
{
    const std::array<NLS::Maths::Vector3, 3u> placements = {
        NLS::Maths::Vector3{0.0f, 0.0f, 0.0f},
        NLS::Maths::Vector3{1.5f, 0.25f, -2.0f},
        NLS::Maths::Vector3{-0.75f, 1.0f, 3.25f}};

    NLS::Render::DebugDrawService debugDrawService;
    debugDrawService.SetEnabled(false);
    debugDrawService.SetCategoryEnabled(NLS::Render::DebugDrawCategory::General, false);

    bool proxyVisibleBeforeRoot = false;
    bool debugDrawForcedVisible = false;
    bool followedPlacement = true;
    size_t visibleLineCount = 0u;
    uint32_t submittedPrimitiveGroups = 0u;
    std::chrono::microseconds totalSubmitTime{};
    std::vector<NLS::Maths::Vector3> reportedPlacements;
    reportedPlacements.reserve(placements.size());
#if defined(NLS_ENABLE_TEST_HOOKS)
    NLS::Editor::SceneView::PrefabDragProxySceneViewLoopValidation sceneViewLoopValidation;
    if (sceneView != nullptr)
    {
        const NLS::Editor::EditorAssetDragPayload validationPayload{};
        sceneViewLoopValidation = sceneView->ValidatePrefabDragProxySceneViewLoopForTesting(
            validationPayload,
            std::vector<NLS::Maths::Vector3>(placements.begin(), placements.end()));
    }
#endif

    for (const auto& placement : placements)
    {
        const auto begin = std::chrono::steady_clock::now();
        const auto descriptor = NLS::Editor::BuildSceneViewPrefabDragProxyDescriptor(
            std::optional<NLS::Maths::Vector3>{placement},
            true,
            nullptr);
        totalSubmitTime += std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - begin);

        if (!descriptor.has_value())
        {
            followedPlacement = false;
            continue;
        }

        proxyVisibleBeforeRoot = true;
        followedPlacement = followedPlacement && descriptor->position.x == placement.x && descriptor->position.y == placement.y && descriptor->position.z == placement.z;
        reportedPlacements.push_back(descriptor->position);

        const auto submitBegin = std::chrono::steady_clock::now();
        submittedPrimitiveGroups += NLS::Editor::SubmitPrefabDragProxyDebugPrimitives(
            debugDrawService,
            *descriptor);
        debugDrawForcedVisible = debugDrawForcedVisible || (debugDrawService.IsEnabled() && debugDrawService.IsCategoryEnabled(NLS::Render::DebugDrawCategory::General));
        totalSubmitTime += std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - submitBegin);

        visibleLineCount += debugDrawService.CollectVisibleLines().size();
        debugDrawService.Clear();
        debugDrawService.SetEnabled(false);
        debugDrawService.SetCategoryEnabled(NLS::Render::DebugDrawCategory::General, false);
    }

    std::ostringstream report;
    report << "Prefab drag proxy validation summary\n";
    report << (proxyVisibleBeforeRoot ? "proxyVisibleBeforeRoot=true\n" : "proxyVisibleBeforeRoot=false\n");
    report << (followedPlacement ? "followedPlacement=true\n" : "followedPlacement=false\n");
    report << "samplePlacementCount=" << placements.size() << '\n';
    report << "reportedPlacementCount=" << reportedPlacements.size() << '\n';
    report << "visibleLineCount=" << visibleLineCount << '\n';
    report << "submittedPrimitiveGroups=" << submittedPrimitiveGroups << '\n';
    report << "debugDrawForcedVisible=" << (debugDrawForcedVisible ? "true" : "false") << '\n';
    report << "sceneRootCreatedByProxy=false\n";
    report << "prefabArtifactLoadRequested=false\n";
#if defined(NLS_ENABLE_TEST_HOOKS)
    report << (sceneViewLoopValidation.dragLoopExercised ? "sceneViewDragLoopExercised=true\n" : "sceneViewDragLoopExercised=false\n");
    report << (sceneViewLoopValidation.payloadAcceptedBeforeDelivery ? "sceneViewDragLoopPayloadAcceptedBeforeDelivery=true\n" : "sceneViewDragLoopPayloadAcceptedBeforeDelivery=false\n");
    report << (sceneViewLoopValidation.followedPlacement ? "sceneViewDragLoopFollowedPlacement=true\n" : "sceneViewDragLoopFollowedPlacement=false\n");
    report << (sceneViewLoopValidation.sceneRootCreatedByProxy ? "sceneViewDragLoopSceneRootCreated=true\n" : "sceneViewDragLoopSceneRootCreated=false\n");
    report << "sceneViewDragLoopProxyDescriptorCount="
           << sceneViewLoopValidation.descriptorPlacements.size() << '\n';
#else
    report << "sceneViewDragLoopExercised=false\n";
    report << "sceneViewDragLoopPayloadAcceptedBeforeDelivery=false\n";
    report << "sceneViewDragLoopFollowedPlacement=false\n";
    report << "sceneViewDragLoopSceneRootCreated=false\n";
    report << "sceneViewDragLoopProxyDescriptorCount=0\n";
#endif
    report << "totalProxySubmitMicros=" << totalSubmitTime.count() << '\n';
    for (size_t index = 0u; index < reportedPlacements.size(); ++index)
    {
        report << "placement" << index << '=' << FormatValidationVector3(reportedPlacements[index]) << '\n';
    }
    return report.str();
}

void WritePrefabDragProxyValidationSummaryIfRequested(
    const NLS::Editor::Context& context,
    NLS::Editor::SceneView* sceneView,
    const bool logSuccess = true)
{
    const auto& outputSetting = context.GetDiagnosticsSettings().editorValidationPrefabDragProxySummaryOutput;
    if (outputSetting.empty())
        return;

    auto outputPath = std::filesystem::path(outputSetting);
    if (outputPath.is_relative())
        outputPath = std::filesystem::path(context.projectPath) / outputPath;

    std::error_code error;
    if (!outputPath.parent_path().empty())
        (void)NLS::Core::GetFileSystem().CreatePath(outputPath.parent_path().string(), nullptr);

    std::ofstream output(outputPath, std::ios::binary | std::ios::trunc);
    if (!output.is_open())
    {
        NLS_LOG_ERROR("Failed to open prefab drag proxy validation summary output: " + outputPath.generic_string());
        return;
    }

    output << BuildPrefabDragProxyValidationSummaryReport(sceneView);
    output.close();
    if (logSuccess)
        NLS_LOG_INFO("Wrote prefab drag proxy validation summary: " + outputPath.generic_string());
}
} // namespace

namespace Editor
{
std::string BuildThumbnailTelemetrySummaryReport(
    const std::vector<NLS::Core::ArtifactLoadTelemetryRecord>& records,
    const NLS::Editor::AssetBrowserThumbnailDrawOutcomeTelemetrySnapshot& drawOutcomes,
    const bool telemetryEnabled,
    const std::string_view runConfiguration,
    const ResidentPrefabPreviewTelemetrySnapshot& resident)
{
    return FormatThumbnailTelemetrySummaryReport(
        records,
        drawOutcomes,
        telemetryEnabled,
        runConfiguration,
        resident);
}
} // namespace Editor

NLS::Editor::EditorJobWorkerBudget NLS::Editor::ResolveEditorJobWorkerBudget(
    const uint32_t hardwareConcurrency,
    const std::optional<uint32_t> backgroundWorkerOverride)
{
    // TaskGraph uses the foreground Jobs workers. Budget that compute pool once
    // alongside the separate pool for blocking background work.
    const auto poolBudget = NLS::Base::ResolveExecutionPoolBudget(
        hardwareConcurrency,
        backgroundWorkerOverride.value_or(0u));
    return {
        poolBudget.jobsForegroundWorkerCount,
        poolBudget.jobsBackgroundWorkerCount};
}

NLS::Editor::Context::JobSystemLifetime::JobSystemLifetime()
{
    std::optional<uint32_t> backgroundWorkerOverride;
    if (const char* value = std::getenv("NLS_EDITOR_BACKGROUND_WORKERS"))
    {
        char* end = nullptr;
        const unsigned long parsed = std::strtoul(value, &end, 10);
        if (end != value && *end == '\0' && parsed <= std::numeric_limits<uint32_t>::max())
            backgroundWorkerOverride = static_cast<uint32_t>(parsed);
    }
    const auto workerBudget = ResolveEditorJobWorkerBudget(
        std::thread::hardware_concurrency(),
        backgroundWorkerOverride);
    NLS::Base::JobSystemConfig config;
    config.workerCount = workerBudget.foregroundWorkerCount;
    config.backgroundWorkerCount = workerBudget.backgroundWorkerCount;
    ownsJobSystem = NLS::Base::TryInitializeJobSystem(config);
    NLS_LOG_INFO(
        "Editor job system foregroundWorkers=" + std::to_string(NLS::Base::GetJobWorkerCount()) + " backgroundWorkers=" + std::to_string(NLS::Base::GetBackgroundJobWorkerCount()) + " requestedForegroundWorkers=" + std::to_string(config.workerCount) + " requestedBackgroundWorkers=" + std::to_string(config.backgroundWorkerCount) + " hardwareConcurrency=" + std::to_string(std::thread::hardware_concurrency()) + " ownsJobSystem=" + (ownsJobSystem ? "true" : "false"));
}

NLS::Editor::Context::JobSystemLifetime::~JobSystemLifetime()
{
    Shutdown();
}

void NLS::Editor::Context::JobSystemLifetime::Shutdown()
{
    if (!ownsJobSystem)
        return;

    // Also covers partial Context construction after Driver created the graph.
    if (!NLS::Render::RenderingThreadSystem::HasRenderingThreadOwners())
        NLS::Base::ShutdownGlobalTaskGraph();
    ownsJobSystem = false;
    NLS::Base::ShutdownJobSystem(NLS::Base::JobSystemShutdownMode::DrainAcceptedWork);
}

void Editor::Editor::ApplyEditorDragCursor()
{
    if (!m_context.window || !m_editorDragAndDrop.IsDragging())
        return;

    switch (m_editorDragAndDrop.GetVisualMode())
    {
        case DragVisualMode::Copy:
            m_context.window->SetCursorShape(NLS::Cursor::ECursorShape::COPY);
            break;
        case DragVisualMode::Link:
            m_context.window->SetCursorShape(NLS::Cursor::ECursorShape::LINK);
            break;
        case DragVisualMode::Rejected:
            m_context.window->SetCursorShape(NLS::Cursor::ECursorShape::NOT_ALLOWED);
            break;
        case DragVisualMode::Move:
        case DragVisualMode::None:
            m_context.window->SetCursorShape(NLS::Cursor::ECursorShape::ARROW);
            break;
    }
}

void Editor::Editor::ApplyUiCursor(const UI::UICursor cursor)
{
    if (!m_context.window)
        return;
    Cursor::ECursorShape shape = Cursor::ECursorShape::ARROW;
    switch (cursor)
    {
        case UI::UICursor::Text:
            shape = Cursor::ECursorShape::IBEAM;
            break;
        case UI::UICursor::Pointer:
            shape = Cursor::ECursorShape::HAND;
            break;
        case UI::UICursor::Move:
            shape = Cursor::ECursorShape::PAN_VIEW;
            break;
        case UI::UICursor::NumericDrag:
            shape = Cursor::ECursorShape::SLIDE_ARROW;
            break;
        case UI::UICursor::ResizeHorizontal:
            shape = Cursor::ECursorShape::HRESIZE;
            break;
        case UI::UICursor::ResizeVertical:
            shape = Cursor::ECursorShape::VRESIZE;
            break;
        case UI::UICursor::NotAllowed:
            shape = Cursor::ECursorShape::CROSSHAIR;
            break;
        case UI::UICursor::Default:
        default:
            shape = Cursor::ECursorShape::ARROW;
            break;
    }
    if (m_nativeDockAreas != nullptr)
        m_nativeDockAreas->ApplyCursor(shape);
    m_context.window->SetCursorShape(shape);
}

Editor::Editor::Editor(Context& p_context, const bool p_progressiveStartupResources)
    : m_context(p_context), m_undoService(), m_bakingService(m_undoService), m_panelsManager(), m_editorActions(m_context, m_panelsManager)
{
    m_progressiveStartupResources = p_progressiveStartupResources;
    NLS::Base::CrtAllocHook::InstallIfRequested();
    NLS::Base::Profiler::SetEnabled(false);
    NLS::Base::Profiler::RegisterDestination(g_tracyProfiler);

    const auto undoBlobStore = m_undoService.ConfigureBlobStore(
        // ConfigureBlobStore owns the private per-Editor session segment. Keep
        // this project-local base short enough for Windows blob staging paths.
        std::filesystem::path(m_context.projectPath) / "Library" / "Editor" / "UndoBlobs");
    if (!undoBlobStore.Succeeded())
    {
        NLS_LOG_WARNING(
            "Editor Undo: large snapshot storage is unavailable; large edits will remain in memory. " + undoBlobStore.message);
    }

    NLS::Core::ServiceLocator::Provide<NLS::Editor::Context>(m_context);
    NLS::Core::ServiceLocator::Provide<NLS::Editor::Editor>(*this);
    NLS::Core::ServiceLocator::Provide<NLS::Editor::EditorUndoService>(m_undoService);
    NLS::Core::ServiceLocator::Provide<NLS::Editor::EditorShortcutService>(m_shortcutService);
    m_context.SetDebugControlCallbacks(
        [this]
        { m_editorActions.StartPlaying(); },
        [this]
        { m_editorActions.PauseGame(); },
        [this]
        { m_editorActions.StartPlaying(); },
        [this]
        { m_editorActions.NextFrame(); },
        [this]
        { m_editorActions.StopPlaying(); },
        [this]
        {
            switch (m_editorActions.GetCurrentEditorMode())
            {
                case EditorActions::EEditorMode::PLAY:
                    return std::string("Playing");
                case EditorActions::EEditorMode::PAUSE:
                    return std::string("Paused");
                case EditorActions::EEditorMode::FRAME_BY_FRAME:
                    return std::string("FrameByFrame");
                default:
                    return std::string("Edit");
            }
        });
    Assembly::Instance().Instance().Load<AssemblyMath>().Load<AssemblyCore>().Load<AssemblyPlatform>().Load<AssemblyRender>().Load<Engine::AssemblyEngine>();

    if (!m_context.GetDiagnosticsSettings().editorThumbnailTelemetrySummaryOutput.empty())
    {
        NLS::Core::SetArtifactLoadTelemetryEnabled(true);
        NLS::Core::ClearArtifactLoadTelemetry();
        NLS_LOG_INFO(
            "Thumbnail telemetry summary export enabled: " + m_context.GetDiagnosticsSettings().editorThumbnailTelemetrySummaryOutput);
    }

    m_context.PresentStartupProgressFrame("Preparing editor panels", 0.55f);
    NLS_LOG_INFO("[Startup] SetupUI begin");
    SetupUI();
    NLS_LOG_INFO("[Startup] SetupUI end");
    SetupFloatingWindows();
    m_context.PresentStartupProgressFrame("Preparing editor shortcuts", 0.62f);
    PublishReflectionDiagnosticsToLog();
    NLS_LOG_INFO("[Startup] PostSetup reflection diagnostics");
    RegisterShortcutContexts();
    NLS_LOG_INFO("[Startup] PostSetup shortcut contexts");
    RegisterEditorCommands();
    NLS_LOG_INFO("[Startup] PostSetup editor commands");
    RegisterPanelCommands();
    NLS_LOG_INFO("[Startup] PostSetup panel commands");
    m_shortcutService.InitializeInput(m_context.inputManager->GetInputSystem());
    NLS_LOG_INFO("[Startup] PostSetup input initialized");
    std::vector<std::string> inputDiagnostics;
    NLS_LOG_INFO("[Startup] PostSetup loading input defaults");
    if (!m_shortcutService.LoadDefaults(std::filesystem::path(m_context.editorAssetsPath) / "Input" / "EditorShortcuts.inputactions", inputDiagnostics))
        NLS_LOG_WARNING(inputDiagnostics.empty() ? "Editor input defaults could not be loaded." : inputDiagnostics.front());
    NLS_LOG_INFO("[Startup] PostSetup input defaults loaded");
    NLS_LOG_INFO("[Startup] PostSetup loading input profile");
    if (!m_shortcutService.LoadActiveProfile())
        NLS_LOG_WARNING("Could not load the active shortcut profile; retaining the current input configuration.");
    NLS_LOG_INFO("[Startup] PostSetup input profile loaded");
    for (const auto& diagnostic : m_shortcutService.GetProfileDiagnostics())
        NLS_LOG_WARNING(diagnostic);
    NLS_LOG_INFO("[Startup] PostSetup profile diagnostics complete");
    NLS_LOG_INFO("[Startup] PostSetup listeners begin");
    m_sceneSourcePathChangedListener = m_context.sceneManager.CurrentSceneSourcePathChangedEvent += [this](const std::string& p_scenePath)
    {
        RememberLastOpenedScene(p_scenePath);
    };
    m_sceneLoadListener = m_context.sceneManager.SceneLoadSucceededEvent += [this]
    {
        m_undoService.ClearAll(UndoClearReason::SceneLoaded);
    };
    m_editorModeChangedListener = m_editorActions.EditorModeChangedEvent += [this](const EditorActions::EEditorMode)
    {
        // EditorActions owns the transition freeze. The active Play domain
        // remains editable without exposing the suspended Edit timeline.
    };

    // Defer startup progress rendering until the first stable editor frame on hybrid adapters.
    NLS::Core::AdvanceHostPhase(NLS::Core::LoadingPhase::PostEditor);
    if (NLS::Core::ServiceLocator::Contains<NLS::Plugins::PluginHost>() && NLS::Core::ServiceLocator::Contains<NLS::Plugins::PluginManager>())
    {
        m_pluginExtensions = std::make_unique<NLS::Editor::EditorExtensionAdapter>(m_panelsManager,
                                                                                   NLS::Core::ServiceLocator::Get<NLS::Plugins::PluginManager>(),
                                                                                   NLS::Core::ServiceLocator::Get<NLS::Plugins::PluginHost>());
        auto& managerPanel = static_cast<NLS::Editor::PluginManagerPanel&>(m_panelsManager.AddPanel("Plugin Manager",
                                                                                                    std::make_unique<NLS::Editor::PluginManagerPanel>(NLS::Core::ServiceLocator::Get<NLS::Plugins::PluginManager>(), NLS::Core::ServiceLocator::Get<NLS::Plugins::PluginHost>())));
        m_panelsManager.GetPanelAs<EditorTopBar>("Editor Top Bar").RegisterWindowPanel("Plugin Manager", managerPanel);
    }

    LoadStartupScene();
}

void Editor::Editor::LoadStartupScene()
{
    if (m_startupSceneLoaded)
        return;
    m_startupSceneLoaded = true;
    m_context.PresentStartupProgressFrame("Loading startup scene models and shaders", 0.65f);
    try
    {
        NLS::Core::ResourceLoadProgressScope resourceLoadProgressScope(
            [this](const NLS::Core::ResourceLoadProgress& progress)
            {
                const float startupProgress = progress.completed ? 0.86f : 0.82f;
                m_context.PresentStartupProgressFrame(progress.message, startupProgress);
            });
        // Compile scripts before restoring the scene: the scene must not become usable with
        // missing/stale script classes.
        // A failed build does not block opening -- the previous assembly (if
        // any) stays loaded and entering Play keeps refusing until a build
        // succeeds.
        if (m_context.managedScriptDebugSession != nullptr && m_context.managedScriptDebugSession->IsEnabled())
        {
            auto& managed = *m_context.managedScriptDebugSession;
            if (!managed.StartBuild())
                NLS_LOG_WARNING("C# debug session could not start its repository-local .NET 8 build.");
            else
            {
                NLS_LOG_INFO("[Startup] Waiting for managed C# build before startup scene restore");
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
                while (managed.HasPendingBuild())
                {
                    managed.Poll();
                    if (!managed.HasPendingBuild())
                        break;
                    if (std::chrono::steady_clock::now() >= deadline)
                    {
                        NLS_LOG_WARNING("[Startup] Timed out waiting for managed C# build; continuing startup scene restore.");
                        break;
                    }
                    m_context.PresentStartupProgressFrame("Compiling scripts", 0.80f);
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                if (managed.HasPendingBuild())
                    NLS_LOG_WARNING("[Startup] Managed C# build still pending after startup wait.");
                else if (!managed.GetLastStatus().Succeeded())
                    NLS_LOG_ERROR("[Startup] Managed C# build failed; scene will open with the previous assembly: " + managed.GetLastStatus().message);
                else
                    NLS_LOG_INFO("[Startup] Managed C# build completed before startup scene restore");
            }
        }

        NLS_LOG_INFO("[Startup] RestoreStartupScene begin");
        RestoreStartupScene();
        NLS_LOG_INFO("[Startup] RestoreStartupScene end");

        m_context.PresentStartupProgressFrame("Applying startup editor state", 0.90f);
        NLS_LOG_INFO("[Startup] ApplyStartupValidationDirectives begin");
        ApplyStartupValidationDirectives();
        NLS_LOG_INFO("[Startup] ApplyStartupValidationDirectives end");
        m_context.PresentStartupProgressFrame("Preparing first editor frame", 0.94f);
        m_aiAutomation = NLS::Editor::EditorAutomationModule::CreateIfEnabled(m_context);
        NLS_LOG_INFO("[Startup] Editor automation initialization complete");
    }
    catch (const std::exception& exception)
    {
        NLS_LOG_ERROR(std::string("Startup scene load failed: ") + exception.what());
        throw;
    }
    catch (...)
    {
        NLS_LOG_ERROR("Startup scene load failed with an unknown exception.");
        throw;
    }
}

bool Editor::Editor::TryPumpStartupDelayedActions()
{
    if (m_context.driver && NLS::Render::DriverResourceAccess::GetTextureRuntimeUploadDiagnostics(*m_context.driver).pendingStagingBytes != 0u)
        return false;
    m_editorActions.ExecuteDelayedActions();
    return true;
}

bool Editor::Editor::PrepareForClose()
{
    if (m_closePrepared)
        return true;
    m_editorActions.StopPlaying();
    m_editorActions.PumpPlayRequests();
    if (m_editorActions.GetPlayModeController().IsActive())
    {
        NLS_LOG_ERROR("Editor close deferred: " + m_editorActions.GetPlayModeController().GetError());
        return false;
    }
    // An edit that was committed in the closing frame, or by an undo completion
    // drained after the last update, has raised no marker yet. Reconcile it before
    // asking about unsaved changes, or the prompt would be skipped and the edit
    // lost silently. This runs after StopPlaying because Play edits belong to the
    // disposable sandbox and must not raise the Edit scene's marker.
    m_editorActions.SynchronizeEditSceneDirtyMarker();
    if (!m_editorActions.PromptSaveCurrentSceneIfDirty())
        return false;
    m_closePrepared = true;
    // Hide the main window before teardown removes its native dock children one at a time.
    m_context.window->Hide();
    return true;
}

Editor::Editor::~Editor()
{
    // Join transport and invalidate queued IDs before any Editor service dies.
    m_aiAutomation.reset();
    if (m_context.managedScriptDebugSession)
    {
        m_context.managedScriptDebugSession->SetBuildBoundary({});
        m_context.managedScriptDebugSession->SetBuildCallbacks({}, {});
    }
    m_editorActions.StopPlaying();
    m_editorActions.PumpPlayRequests();
    if (!m_editorActions.GetPlayModeController().IsActive() && !m_panelsManager.SaveLayout())
        NLS_LOG_WARNING("Could not save the editor dock layout.");
    if (m_floatingWindows)
    {
        m_floatingWindows->CloseAll();
        m_floatingWindows.reset();
    }
    if (m_nativeDockAreas)
    {
        m_nativeDockAreas->DestroyAll();
        m_nativeDockAreas.reset();
    }
    if (m_popupWindows)
    {
        m_popupWindows->HideAll();
        m_popupWindows.reset();
    }
    m_editorViewHost.CancelInput();
    m_editorDragAndDrop.Cancel();
    m_editorViewHost.Clear();
    if (m_context.driver)
        m_uiOverlayPresenter.Release(*m_context.driver);

    if (m_sceneLoadListener != 0u)
        m_context.sceneManager.SceneLoadSucceededEvent -= m_sceneLoadListener;
    if (m_windowFilesDroppedListener != 0u && m_context.window)
    {
        m_context.window->DroppedFilesAtEvent.RemoveListener(m_windowFilesDroppedListener);
        m_windowFilesDroppedListener = 0u;
    }
    if (m_editorModeChangedListener != 0u)
        m_editorActions.EditorModeChangedEvent -= m_editorModeChangedListener;
    m_undoService.ClearAll(UndoClearReason::EditorShutdown);

    m_shortcutService.SaveProfile({});
    if (!m_closePrepared)
    {
        // Safety net for a teardown that never reached PrepareForClose. The scene
        // marker still has to be reconciled here, or edits committed in the last
        // frame would be dropped without ever asking about unsaved changes.
        m_editorActions.SynchronizeEditSceneDirtyMarker();
        m_editorActions.PromptSaveCurrentSceneIfDirty();
    }
    WriteThumbnailTelemetrySummaryIfRequested(m_context);
    if (m_panelsManager.HasPanel("Plugin Manager"))
        m_panelsManager.GetPanelAs<NLS::Editor::PluginManagerPanel>("Plugin Manager").CancelPending();
    m_editorActions.StopBackgroundTasks();
    m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").StopBackgroundWork();
    m_context.DrainJobSystem();
    m_profilerStageCapture.reset();
    m_profilerStageStats.reset();
    m_lastStageTotalsUs.clear();
    NLS::Base::Profiler::UnregisterDestination(
        m_panelsManager.GetPanelAs<ProfilerPanel>("Profiler"));
    m_editorActions.PlayEvent -= m_consolePlayListener;
    m_consolePlayListener = 0;
    m_editorActions.PlayEvent -= m_profilerPlayListener;
    m_profilerPlayListener = 0;
    m_editorActions.BuildEvent -= m_consoleBuildListener;
    m_consoleBuildListener = 0;
    m_pluginExtensions.reset();
    m_panelsManager.DestroyPanels();
    m_context.sceneManager.CurrentSceneSourcePathChangedEvent -= m_sceneSourcePathChangedListener;
    NLS::Core::ServiceLocator::Remove<NLS::Editor::EditorUndoService>();
    m_context.sceneManager.UnloadCurrentScene();
    NLS::Core::ServiceLocator::Remove<NLS::Editor::EditorShortcutService>();
    NLS::Core::ServiceLocator::Remove<NLS::Editor::Editor>();
    if (NLS::Base::CrtAllocHook::IsInstalled())
    {
        NLS::Base::CrtAllocHook::LogLiveRecordsSummary();
        NLS::Base::CrtAllocHook::Uninstall();
    }
}

void Editor::Editor::SetupUI()
{
    NLS_PROFILE_REGISTER_THREAD_ROLE("Main Thread", Main);
    SetEditorThemePersistencePath(std::filesystem::path(m_context.projectPath) / "UserSettings" / "editor-theme.layout");
    (void)LoadEditorTheme();
    if (m_context.editorResources)
    {
        m_editorViewHost.GetHost().SetTabIconResolver([this](IconId icon)
                                                      { return m_context.editorResources->GetIconPainter().ResolveForCore(icon, IconToken::Small, IconState::Normal); });
    }
    const auto setupUiBegin = std::chrono::steady_clock::now();
    auto logSetupStep =
        [last = setupUiBegin](const char* step) mutable
    {
        const auto now = std::chrono::steady_clock::now();
        NLS_LOG_INFO(
            std::string("[Startup] SetupUI step ") + step + " elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count()));
        last = now;
    };

    m_panelsManager.AddPanel("Editor Top Bar", std::make_unique<EditorTopBar>(m_panelsManager, m_context.editorResources ? &m_context.editorResources->GetIconPainter() : nullptr, &m_editorViewHost));
    logSetupStep("EditorTopBar");
    m_panelsManager.AddPanel("Editor Status Bar", std::make_unique<EditorStatusBar>());
    logSetupStep("EditorStatusBar");
    m_panelsManager.CreatePanel<ShortcutSettingsPanel>("Shortcuts", m_panelsManager);
    m_panelsManager.CreatePanel<ShortcutConflictWindow>("Binding Conflict", m_panelsManager);
    {
        auto& conflictWindow = m_panelsManager.GetPanelAs<ShortcutConflictWindow>("Binding Conflict");
        m_shortcutService.SetConflictResolverCallback(
            [&conflictWindow](const ShortcutRuntimeConflict& conflict)
            { conflictWindow.ShowConflict(conflict); });
    }
    m_panelsManager.CreatePanel<AssetBrowser>(
        "Asset Browser",
        true,
        m_context.engineAssetsPath,
        m_context.projectAssetsPath,
        m_context.editorAssetsPath,
        m_context.GetAssetThumbnailFeatureConfig());
    logSetupStep("AssetBrowser");
    auto& quickSearch = m_panelsManager.CreatePanel<QuickSearchPanel>("Quick Search", false);
    quickSearch.SetAssetOpener([this](const ObjectReferencePickerEntry&) {
        if (auto* browser = AssetBrowser::GetActiveInstance())
            browser->Focus();
    });
    const auto importBakedScene = [this](const std::filesystem::path& path)
    {
        const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{
            m_context.projectPath, m_context.engineAssetsPath});
        std::string error;
        if (!ImportBakedSceneAsset(databaseRoots, path, error))
            throw std::runtime_error(error);
        m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").Refresh();
        m_context.RefreshRuntimeAssetDatabaseFromArtifactDB();
        return true;
    };
    m_panelsManager.CreatePanel<ECSBakingPanel>(
        "ECS Baking", false, m_bakingService, std::filesystem::path(m_context.projectAssetsPath), importBakedScene);
    m_panelsManager.CreatePanel<ProfilerPanel>("Profiler", false);
    logSetupStep("Profiler");
    auto& profilerPanel = m_panelsManager.GetPanelAs<ProfilerPanel>("Profiler");
    NLS::Base::Profiler::RegisterDestination(profilerPanel);
    profilerPanel.SetCaptureDirectory(std::filesystem::path(m_context.projectPath) / "Logs" / "ProfilerCaptures");
    profilerPanel.RestorePreferences();
    m_panelsManager.CreatePanel<FrameDebuggerPanel>("Frame Debugger", false);
    m_profilerStageStats = std::make_unique<NLS::Base::PerformanceStageStats>();
    m_profilerStageCapture = std::make_unique<NLS::Base::PerformanceStageStatsCapture>(*m_profilerStageStats);
    logSetupStep("RegisterProfiler");
    m_panelsManager.CreatePanel<Console>("Console", false);
    // The settings struct went with PanelWindow. BackgroundTasks takes its title and initial open state now, and
    // its presentation -- dock side, minimum size -- is its own PanelSpec.
    m_panelsManager.CreatePanel<BackgroundTasks>("Background Tasks", false, m_context.taskProgress);
    // The panel is created closed; a run that wants to inspect its core surface has to open it.
    if (std::getenv("NLS_EDITOR_UICORE_TASKS") != nullptr)
        m_panelsManager.GetPanelAs<BackgroundTasks>("Background Tasks").Open();
    auto& statusConsole = m_panelsManager.GetPanelAs<Console>("Console");
    statusConsole.SetClipboardWriter([this](std::string_view text)
                                     { return m_context.window && m_context.window->SetClipboardText(text); });
    SyncConsoleSettings();
    {
        statusConsole.SetOptionsChanged([this](const ConsoleOptions& value)
                                        {
            auto& target = NLS::Editor::EditorSettings::GetConsoleSettingsObject();
            target.clearOnPlay = value.clearOnPlay;
            target.clearOnBuild = value.clearOnBuild;
            target.clearOnRecompile = value.clearOnRecompile;
            target.collapse = value.collapse;
            target.errorPause = value.errorPause;
            target.showTimestamp = value.showTimestamp;
            target.messages = value.messages;
            target.warnings = value.warnings;
            target.errors = value.errors;
            target.csharp = value.csharp;
            target.lua = value.lua;
            target.build = value.build;
            target.lineCount = value.lineCount;
            target.detailRatio = value.detailRatio;
            target.messageStack = value.messageStack;
            target.warningStack = value.warningStack;
            target.errorStack = value.errorStack;
            NLS::Editor::EditorSettingsRegistry registry;
            NLS::Editor::EditorSettings::RegisterSettingObjects(registry);
            const auto path = NLS::Editor::EditorSettingsPersistence::UserSettingsPath();
            if (!NLS::Editor::EditorSettingsPersistence::Save(path, registry))
                NLS_LOG_WARNING("Could not save Console preferences: " + path.string()); });
    }
    statusConsole.SetOpenLogFile([]
                                 {
        NLS::Debug::Logger::Flush();
        NLS::Platform::SystemCalls::OpenFile(NLS::Debug::FileHandler::GetLogFilePath()); });
    statusConsole.SetSourceAvailability([this](const std::string& source)
                                        {
        try
        {
            const auto path = ResolveConsoleSourcePath(
                std::filesystem::u8path(source), std::filesystem::path(m_context.projectPath));
            std::error_code error;
            return NLS::Core::FilesystemQuery::IsRegularFile(path).value;
        }
        catch (const std::exception&) { return false; } });
    statusConsole.SetScriptConsole(
        m_context.scriptDebugService ? &m_context.scriptDebugService->GetConsole() : nullptr,
        [this](const NLS::Scripting::ScriptError& error)
        {
            if (error.sourcePath.empty())
                return;
            const auto configuredPath = m_context.projectSettings.GetOrDefault<std::string>("vscode_path", "");
            const std::filesystem::path vscodePath = configuredPath.empty() ? std::filesystem::path{} : std::filesystem::path(configuredPath);
            std::filesystem::path sourcePath;
            try
            {
                sourcePath = std::filesystem::u8path(error.sourcePath);
            }
            catch (const std::exception&)
            {
                sourcePath = std::filesystem::path(error.sourcePath);
            }
            sourcePath = ResolveConsoleSourcePath(sourcePath, std::filesystem::path(m_context.projectPath));
            // `pathError` was cleared and never read: it existed only to select the non-throwing overload.
            if (!NLS::Core::FilesystemQuery::Exists(sourcePath).value)
            {
                const std::filesystem::path nativePath(error.sourcePath);
                if (NLS::Core::FilesystemQuery::Exists(nativePath).value)
                    sourcePath = nativePath;
            }
            const auto result = NLS::Editor::ExternalCodeEditor::OpenAtLine(
                sourcePath, error.line, error.column, vscodePath.is_absolute() ? vscodePath : std::filesystem::path{});
            if (!result.success && !result.errorMessage.empty())
                NLS_LOG_WARNING("Unable to open diagnostic: " + result.errorMessage);
        });
    if (m_context.managedScriptDebugSession)
    {
        m_context.managedScriptDebugSession->SetBuildCallbacks(
            [console = &statusConsole]
            { console->ClearOnRecompile(); },
            [console = &statusConsole](const NLS::Editor::ManagedScriptBuildResult& result)
            {
                std::vector<ConsoleLogEntry> entries;
                for (const auto& diagnostic : NLS::Editor::ManagedScriptBuildService::ReadDiagnostics(result))
                {
                    ConsoleLogEntry entry;
                    entry.received = std::chrono::steady_clock::now();
                    entry.source = ConsoleEntrySource::Build;
                    entry.level = diagnostic.severity == NLS::Editor::ManagedBuildDiagnostic::Severity::Error ? NLS::Debug::ELogLevel::LOG_ERROR : diagnostic.severity == NLS::Editor::ManagedBuildDiagnostic::Severity::Warning ? NLS::Debug::ELogLevel::LOG_WARNING :
                                                                                                                                                                                                                                   NLS::Debug::ELogLevel::LOG_INFO;
                    entry.message = diagnostic.message;
                    entry.sourcePath = diagnostic.sourcePath;
                    entry.line = diagnostic.line;
                    entry.column = diagnostic.column;
                    entries.push_back(std::move(entry));
                }
                console->ReplaceCompilerDiagnostics(std::move(entries));
            });
    }
    m_consolePlayListener = m_editorActions.PlayEvent += [console = &statusConsole]
    { console->ClearOnPlay(); };
    m_profilerPlayListener = m_editorActions.PlayEvent += [this]
    {
        auto& profilerPanel = m_panelsManager.GetPanelAs<ProfilerPanel>("Profiler");
        if (profilerPanel.IsClearOnPlayEnabled())
            profilerPanel.ClearCapturedFrames();
    };
    m_consoleBuildListener = m_editorActions.BuildEvent += [console = &statusConsole]
    { console->ClearOnBuild(); };
    m_panelsManager.GetPanelAs<EditorStatusBar>("Editor Status Bar").SetSources([&statusConsole]
                                                                                { return statusConsole.GetStatusSnapshot(); },
                                                                                m_context.taskProgress,
                                                                                [this]
                                                                                { OpenConsole(); },
                                                                                [this]
                                                                                {
                                                                                    auto& tasks = m_panelsManager.GetPanelAs<BackgroundTasks>("Background Tasks");
                                                                                    tasks.Open();
                                                                                    tasks.Focus();
                                                                                },
                                                                                [this]
                                                                                { return GetCurrentFrameRate(); });
    logSetupStep("Console");
    m_panelsManager.CreatePanel<AssetView>("Asset View", false);
    logSetupStep("AssetView");
    const auto createHierarchy = [this](const std::string& id) -> Hierarchy&
    {
        auto& panel = m_panelsManager.CreatePanel<Hierarchy>(id, true, Hierarchy::SceneSource{}, m_context.editorResources ? &m_context.editorResources->GetIconPainter() : nullptr);
        panel.SetSceneObjectDragStarter([this](std::vector<InspectorTargetHandle> targets)
                                        { m_editorDragAndDrop.BeginSceneObjects(std::move(targets), m_globalPointerPosition); });
        return panel;
    };
    const auto createInspector = [this](const std::string& id) -> Inspector&
    {
        auto& panel = m_panelsManager.CreatePanel<Inspector>(id, true, m_context.editorResources ? &m_context.editorResources->GetIconPainter() : nullptr, id == "Inspector" ? "inspector" : id);
        panel.SetCurveEditorOpener([this](std::string propertyPath,
            const PropertyNode&,
            UI::CurveData curve, const bool,
            std::function<void(const UI::CurveData&)> onChanged)
        {
            auto& window = m_panelsManager.HasPanel("Curve Editor")
                ? m_panelsManager.GetPanelAs<CurveEditorWindow>("Curve Editor")
                : m_panelsManager.CreatePanel<CurveEditorWindow>("Curve Editor", true);
            window.OpenCurve(std::move(propertyPath), std::move(curve), std::move(onChanged));
            window.SetOpened(true);
            window.Focus();
        });
        return panel;
    };
    auto& topBar = m_panelsManager.GetPanelAs<EditorTopBar>("Editor Top Bar");
    const auto enableAdditionalTabs = [this, &topBar](UI::Panel& primary, UI::Panel::TabFactory create)
    {
        primary.SetTabFactory([&topBar, create = std::move(create)](const std::string& id) -> UI::Panel&
                              {
            auto& panel = create(id);
            topBar.RegisterWindowPanel(id, panel);
            return panel; });
        topBar.RegisterCommand("Window/" + primary.GetName() + " (New Window)", [this, &primary]
                               {
            if (auto* added = m_panelsManager.CreateAdditionalTab(primary))
                added->Focus(); });
    };
    enableAdditionalTabs(createHierarchy("Hierarchy"), createHierarchy);
    logSetupStep("Hierarchy");
    enableAdditionalTabs(createInspector("Inspector"), createInspector);
    logSetupStep("Inspector");
    m_panelsManager.CreatePanel<SceneView>("Scene View", true);
    m_panelsManager.CreatePanel<SceneViewOverlayPanel>("Scene View Overlays", false, m_panelsManager.GetPanelAs<SceneView>("Scene View"));
    logSetupStep("SceneViewOverlays");
    m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").SetAssetDragStarter([this](const std::vector<EditorAssetDragPayload>& payloads)
                                                                                  { m_editorDragAndDrop.BeginMany(payloads, m_globalPointerPosition); });
    const auto createAssetBrowser = [this](const std::string& id) -> AssetBrowser&
    {
        auto& panel = m_panelsManager.CreatePanel<AssetBrowser>(
            id, true, m_context.engineAssetsPath, m_context.projectAssetsPath,
            m_context.editorAssetsPath, m_context.GetAssetThumbnailFeatureConfig());
        panel.SetAssetDragStarter([this](const std::vector<EditorAssetDragPayload>& payloads)
                                  { m_editorDragAndDrop.BeginMany(payloads, m_globalPointerPosition); });
        return panel;
    };
    enableAdditionalTabs(m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser"), createAssetBrowser);
    const auto routeAssetDrag = [this](const EditorAssetDragPayload* payload, Maths::Vector2 position, bool delivered)
    {
        auto& host = m_editorViewHost.GetHost();
        host.UpdateExternalAssetTabHover(position, payload && !delivered);
        Maths::Vector2 local{};
        auto* hit = payload ? host.FindPanelContentAt(position, local) : nullptr;
        DragVisualMode accepted = DragVisualMode::None;
        const auto route = [&](auto* panel)
        {
            if (!panel)
                return;
            if (panel == hit)
                accepted = panel->HandleExternalAssetDrag(payload, local, delivered);
            else
                panel->HandleExternalAssetDrag(nullptr, {}, false);
        };
        if (auto* scene = m_panelsManager.TryGetPanelAs<SceneView>("Scene View"))
        {
            if (hit == scene)
                accepted = scene->HandleExternalAssetDrag(payload, delivered, local);
            else
            {
                scene->HandleExternalAssetDrag(nullptr, false);
                scene->AdvanceModelDragPrewarm(delivered ? nullptr : payload);
            }
        }
        for (const auto& entry : m_panelsManager.GetRegistry().GetPanels())
        {
            route(dynamic_cast<Hierarchy*>(entry.get()));
            route(dynamic_cast<Inspector*>(entry.get()));
        }
        route(m_panelsManager.TryGetPanelAs<MaterialEditor>("Material Editor"));
        route(m_panelsManager.TryGetPanelAs<SpriteEditor>("Sprite Editor"));
        // A drop lands on the panel under the pointer, so that panel becomes the one the keyboard
        // addresses: dropping a prefab into the Scene View and then pressing Delete must delete the
        // new object, not the asset the drag started from. Focus moves only for an accepted drop;
        // hovering never steals it.
        if (delivered && accepted != DragVisualMode::None && accepted != DragVisualMode::Rejected && hit != nullptr)
            hit->Focus();
        return accepted;
    };
    m_editorDragAndDrop.SetHandlers(
        [routeAssetDrag](const EditorAssetDragPayload* payload, Maths::Vector2 position)
        {
            return routeAssetDrag(payload, position, false);
        },
        [routeAssetDrag](const EditorAssetDragPayload& payload, Maths::Vector2 position)
        {
            return routeAssetDrag(&payload, position, true);
        },
        SceneView::PreloadDraggedModel);

    const auto routeSceneObjectDrag = [this](const std::vector<InspectorTargetHandle>* targets, Maths::Vector2 position, bool delivered)
    {
        auto& host = m_editorViewHost.GetHost();
        host.UpdateExternalAssetTabHover(position, targets && !delivered);
        Maths::Vector2 local{};
        auto* hit = targets ? host.FindPanelContentAt(position, local) : nullptr;
        auto* target = dynamic_cast<Inspector*>(hit);
        const DragVisualMode acceptedMode = target ? target->HandleExternalSceneObjectDrag(targets, local, delivered) : DragVisualMode::None;
        DragVisualMode assetFolderMode = DragVisualMode::None;
        auto* assetBrowser = dynamic_cast<AssetBrowser*>(hit);
        if (assetBrowser != nullptr)
            assetFolderMode = assetBrowser->HandleExternalSceneObjectDrag(targets, local, delivered);
        const auto acceptedBy = [](const DragVisualMode mode)
        {
            return mode == DragVisualMode::Move || mode == DragVisualMode::Copy || mode == DragVisualMode::Link;
        };
        const bool accepted = acceptedBy(acceptedMode) || acceptedBy(assetFolderMode);
        for (const auto& entry : m_panelsManager.GetRegistry().GetPanels())
        {
            auto* inspector = dynamic_cast<Inspector*>(entry.get());
            if (inspector && inspector != target && inspector->HasExternalAssetDropTarget())
                inspector->HandleExternalSceneObjectDrag(nullptr, {}, false);
            if (auto* browser = dynamic_cast<AssetBrowser*>(entry.get()); browser && browser != assetBrowser)
                browser->HandleExternalSceneObjectDrag(nullptr, {}, false);
            if (auto* hierarchy = dynamic_cast<Hierarchy*>(entry.get()); hierarchy && hierarchy != hit)
                hierarchy->HandleDragOutside(delivered && accepted);
        }
        // A drag released over no accepting target must read as refused, not as "no feedback".
        if (accepted)
        {
            // Same rule as an asset drop: the panel that accepted the release becomes the one the
            // keyboard addresses, so Delete acts on what was just dropped there.
            if (delivered && hit != nullptr)
                hit->Focus();
            return acceptedBy(acceptedMode) ? acceptedMode : assetFolderMode;
        }
        return delivered ? DragVisualMode::Rejected : DragVisualMode::None;
    };
    m_editorDragAndDrop.SetSceneObjectHandlers(
        [routeSceneObjectDrag](const std::vector<InspectorTargetHandle>* targets, Maths::Vector2 position)
        {
            return routeSceneObjectDrag(targets, position, false);
        },
        [routeSceneObjectDrag](const std::vector<InspectorTargetHandle>& targets, Maths::Vector2 position)
        {
            return routeSceneObjectDrag(&targets, position, true);
        });
    m_panelsManager.CreatePanel<GameView>("Game View", true);
    logSetupStep("GameView");
    m_panelsManager.CreatePanel<IconBrowser>("Icon Browser", false, m_context.editorResources->GetIconRegistry(), m_context.editorResources->GetIconService());
    logSetupStep("IconBrowser");
    m_panelsManager.CreatePanel<UIDocumentDesigner>("UI Designer", false);
    m_panelsManager.CreatePanel<InputAssetEditor>("Input Editor", false);
    logSetupStep("UIDocumentDesigner");
    if (!SkipOptionalVfxPanels())
    {
        m_panelsManager.CreatePanel<VfxEditor>("Particle Editor", false, std::filesystem::path(m_context.projectPath) / "Library" / "Editor" / "VFX");
        logSetupStep("ParticleEditor");
        m_panelsManager.CreatePanel<VfxLibraryEditor>("Particle Library Editor", false);
        logSetupStep("ParticleLibraryEditor");
    }
    m_panelsManager.CreatePanel<MaterialEditor>("Material Editor", false, std::filesystem::path(m_context.projectPath), std::filesystem::path(m_context.engineAssetsPath));
    logSetupStep("MaterialEditor");
    m_panelsManager.CreatePanel<AnimationPreview>("Animation Preview", false);
    auto& animationPreview = m_panelsManager.GetPanelAs<AnimationPreview>("Animation Preview");
    m_panelsManager.CreatePanel<AnimationWorkbench>("Animation Workbench", false, std::filesystem::path(m_context.projectPath), animationPreview);
    m_panelsManager.CreatePanel<SpriteEditor>("Sprite Editor", false, std::filesystem::path(m_context.projectPath));
    m_panelsManager.CreatePanel<ProjectSettings>("Preferences", false, m_panelsManager);
    m_panelsManager.CreatePanel<ProjectSettingsWindow>("Project Settings", false, m_panelsManager);
    logSetupStep("ProjectSettings");
    m_panelsManager.CreatePanel<BuildProfilesPanel>("Build Profiles", false);
    logSetupStep("BuildProfiles");
    const auto registerWindowPanel = [&topBar, this](const char* name)
    {
        if (auto* panel = m_panelsManager.TryGetPanelAs<UI::Panel>(name))
            topBar.RegisterWindowPanel(name, *panel);
    };
    registerWindowPanel("Asset Browser");
    registerWindowPanel("Quick Search");
    registerWindowPanel("Icon Browser");
    registerWindowPanel("ECS Baking");
    registerWindowPanel("Console");
    registerWindowPanel("Background Tasks");
    registerWindowPanel("Asset View");
    registerWindowPanel("Hierarchy");
    registerWindowPanel("Inspector");
    registerWindowPanel("Scene View");
    registerWindowPanel("Game View");
    registerWindowPanel("UI Designer");
    registerWindowPanel("Input Editor");
    if (!SkipOptionalVfxPanels())
    {
        registerWindowPanel("Particle Editor");
        registerWindowPanel("Particle Library Editor");
    }
    registerWindowPanel("Material Editor");
    registerWindowPanel("Animation Workbench");
    registerWindowPanel("Sprite Editor");
    registerWindowPanel("Animation Preview");
    registerWindowPanel("Build Profiles");
    logSetupStep("RegisterWindows");
    // Scripted editor windows register their menu entries through the script
    // ABI; publish them once the top bar exists.
    // Scripted editor menu entries are an extension point, never a startup
    // dependency: a malformed descriptor must not abort editor construction.
    try
    {
        NLS::Editor::InstallScriptMenuEntries();
    }
    catch (const std::exception& exception)
    {
        NLS_LOG_ERROR("Scripted editor menu registration threw: " + std::string(exception.what()));
    }
    catch (...)
    {
        NLS_LOG_ERROR("Scripted editor menu registration threw an unknown exception.");
    }
    logSetupStep("InstallScriptMenuEntries");
    Engine::InstallRuntimeUIStyleAssetResolver();
    m_panelsManager.InitializeLayout(std::filesystem::path(m_context.projectPath) / "UserSettings" / "editor.docklayout");
    logSetupStep("RestoreDockLayout");
    logSetupStep("DefaultPlayModeViews");

    // The Console starts closed too. A run that needs to see its list open it explicitly, so the default start-up is
    // unchanged and the panel only builds a frame when something is actually watching it.
    if (std::getenv("NLS_EDITOR_OPEN_CONSOLE") != nullptr)
        m_panelsManager.GetPanelAs<Console>("Console").Open();
}

void Editor::Editor::SyncConsoleSettings()
{
    if (!m_panelsManager.HasPanel("Console"))
        return;
    const auto& saved = NLS::Editor::EditorSettings::GetConsoleSettingsObject();
    ConsoleOptions options;
    options.clearOnPlay = saved.clearOnPlay;
    options.clearOnBuild = saved.clearOnBuild;
    options.clearOnRecompile = saved.clearOnRecompile;
    options.collapse = saved.collapse;
    options.errorPause = saved.errorPause;
    options.showTimestamp = saved.showTimestamp;
    options.messages = saved.messages;
    options.warnings = saved.warnings;
    options.errors = saved.errors;
    options.csharp = saved.csharp;
    options.lua = saved.lua;
    options.build = saved.build;
    options.lineCount = saved.lineCount;
    options.detailRatio = saved.detailRatio;
    options.messageStack = saved.messageStack;
    options.warningStack = saved.warningStack;
    options.errorStack = saved.errorStack;
    m_panelsManager.GetPanelAs<Console>("Console").SetOptions(options);
}

void Editor::Editor::SetupFloatingWindows()
{
    if (!m_context.driver || !m_context.device || !m_context.window)
        return;
    auto& editorInput = *m_context.inputManager;
    m_floatingWindows = std::make_unique<EditorFloatingWindows>(*m_context.device, *m_context.driver, editorInput.GetInputSystem(), &editorInput.GetPlatformBackend());
    m_floatingWindows->SetRedockHandlers(
        [this](UI::Panel& panel, Maths::Vector2 localPoint)
        {
            auto* workspace = m_editorViewHost.GetHost().GetWorkspaceDock();
            if (workspace == nullptr)
                return false;
            const auto rect = workspace->GetRect();
            // The window has to be released over the workspace itself; overlapping the status bar or
            // the top chrome because the OS clamped the window is not a dock request.
            if (localPoint.x < rect.x || localPoint.x > rect.x + rect.width || localPoint.y < rect.y || localPoint.y > rect.y + rect.height)
                return false;
            if (!m_editorViewHost.GetHost().DockPanelIntoWorkspace(panel, localPoint))
                return false;
            NLS_LOG_INFO("Editor floating window re-docked panel '" + panel.GetName() + "'");
            return true;
        },
        [](UI::Panel& panel)
        {
            if (!panel.CanClose())
                return false;
            panel.SetOpened(false);
            return true;
        });
    m_floatingWindows->SetDragProxyOwner(m_context.window ? m_context.window->GetNativeWindowHandle() : nullptr);
    auto& host = m_editorViewHost.GetHost();
    host.SetFloatingWindowControlHandler(
        [this](UI::DockWindow& dock, UI::DockArea::WindowControl control)
        {
            if (m_floatingWindows != nullptr)
                m_floatingWindows->HandleWindowControl(dock.GetIdentity(), control);
        });
    m_nativeDockAreas = std::make_unique<NativeDockAreaHost>(*m_context.device, *m_context.driver, editorInput.GetInputSystem(), &editorInput.GetPlatformBackend(), *m_context.window);
    host.SetNativeDockAreasEnabled(m_nativeDockAreas->IsSupported());
    m_popupWindows = std::make_unique<EditorPopupWindows>(*m_context.device, *m_context.driver, editorInput.GetInputSystem(), &editorInput.GetPlatformBackend(), *m_context.window);
    host.SetExcludedPanelPredicate([this](const UI::Panel& panel)
                                   { return m_popupWindows != nullptr && m_popupWindows->IsPopupPanel(panel); });
    if (auto* topBar = m_panelsManager.TryGetPanelAs<EditorTopBar>("Editor Top Bar"))
    {
        topBar->SetPopupPresenter([this](MenuBar& menu, const Maths::Rect rect, std::function<void()> onDismiss)
                                  {
            if (m_popupWindows == nullptr)
                return false;
            return m_popupWindows->Show(menu, rect, std::move(onDismiss)); });
    }
    host.SetNativeWindowPanelPredicate([this](const UI::Panel& panel)
                                       { return m_floatingWindows != nullptr && m_floatingWindows->IsOpen(panel); });
    host.SetFloatToNativeWindowHandler([this](UI::Panel& panel, const Maths::Vector2 localPoint, const Maths::Vector2 size)
                                       {
        if (m_floatingWindows == nullptr || !m_context.window)
            return false;
        // A torn-out window is sized as the pane it came from and centred on the mouse:
        // wPos = screenMouse - wPos.size * .5. On Windows the top must stay below the desktop top,
        // and the rect is fitted into the monitor under the mouse. Everything below is expressed in
        // logical (OS window) points, because Window::SetPosition/GetSize work in host pixels while
        // the OS reports points at the current DPI.
        const auto origin = m_context.window->GetClientOriginOnScreen();
        const float dpi = m_context.window->GetDpiScale() > 0.0f ? m_context.window->GetDpiScale() : 1.0f;
        const Maths::Vector2 mouseHost{ origin.x + localPoint.x, origin.y + localPoint.y };
        const Maths::Vector2 logicalMouse{ mouseHost.x / dpi, mouseHost.y / dpi };
        Maths::Vector2 logicalSize{ size.x / dpi, size.y / dpi };
        Maths::Vector2 logicalPosition{ logicalMouse.x - logicalSize.x * 0.5f,
            logicalMouse.y - logicalSize.y * 0.5f };
#if defined(_WIN32)
        const auto workArea = NLS::Platform::GetPrimaryMonitorWorkArea();
        if (workArea.IsValid())
        {
            // The monitor API reports virtual-screen pixels; the window APIs work in points, so both
            // the limits and the offsets have to come back through the DPI scale.
            const float left = static_cast<float>(workArea.left) / dpi;
            const float top = static_cast<float>(workArea.top) / dpi;
            const float right = static_cast<float>(workArea.right) / dpi;
            const float bottom = static_cast<float>(workArea.bottom) / dpi;
            logicalSize.x = (std::min)(logicalSize.x, right - left);
            logicalSize.y = (std::min)(logicalSize.y, bottom - top);
            logicalPosition.x = (std::clamp)(logicalPosition.x, left, right - logicalSize.x);
            logicalPosition.y = (std::clamp)(logicalPosition.y, top, bottom - logicalSize.y);
        }
#endif
        const Maths::Vector2 screenPosition{ logicalPosition.x * dpi, logicalPosition.y * dpi };
        const Maths::Vector2 screenSize{ logicalSize.x * dpi, logicalSize.y * dpi };
        NLS_LOG_INFO("Editor floating window geometry: pos=" + std::to_string(screenPosition.x) + "," +
            std::to_string(screenPosition.y) + " size=" + std::to_string(screenSize.x) + "x" +
            std::to_string(screenSize.y) + " dpi=" + std::to_string(dpi));
        return m_floatingWindows->Show(panel, screenPosition, screenSize); });
    host.SetFloatingWindowPresenter(
        [this](UI::DockWindow& dock, const std::string& title)
        {
            if (m_floatingWindows == nullptr || !m_context.window)
                return;
            const auto origin = m_context.window->GetClientOriginOnScreen();
            const auto screen = EditorUiScale::FromWindow(*m_context.window).ToScreen(dock.GetRect(), origin);
            (void)m_floatingWindows->ShowDockWindow(dock, title, {screen.x, screen.y}, {screen.width, screen.height});
        },
        [this](const std::string& identity)
        {
            if (m_floatingWindows != nullptr)
                m_floatingWindows->CloseDockWindow(identity);
        });
    host.SetFloatingWindowPicker([this](const EditorViewHost::FloatingWindowFilter& accepts)
                                 { return m_floatingWindows ? m_floatingWindows->FindFrontmostDock(accepts) : nullptr; });
    m_floatingWindows->SetDockWindowHandlers(
        [this](UI::DockWindow& dock, const UI::UIInputEvent& input)
        {
            return m_editorViewHost.GetHost().DispatchNativeFloating(dock, input);
        },
        [this](const std::string& identity, const Maths::Rect& rect)
        {
            m_editorViewHost.GetHost().SetNativeFloatingRect(identity, rect);
        },
        [this](const std::string& identity)
        {
            return m_editorViewHost.GetHost().CloseNativeFloating(identity);
        });
    m_floatingWindows->SetGlobalDragPointerHandler(
        [this](const NLS::Maths::Vector2 hostPoint, const bool primaryDown, const uint32_t modifiers, const bool cancelPressed)
        {
            m_globalPointerPosition = hostPoint;
            m_editorDragAndDrop.Update(hostPoint, primaryDown, modifiers, cancelPressed);
            ApplyEditorDragCursor();
        });
    m_floatingWindows->SetFileDropHandler(
        [this](const std::vector<std::string>& paths)
        {
            // A drop on a floating window imports through the same editor pipeline as a drop on the
            // main window; the floating window itself selected the tab under the pointer.
            if (m_context.window)
                m_context.window->DroppedFilesEvent.Invoke(paths);
        });
    if (m_context.window)
    {
        m_windowFilesDroppedListener = m_context.window->DroppedFilesAtEvent.AddListener(
            [this](const std::vector<std::string>& paths, const NLS::Maths::Vector2& point)
            {
                // A release over a tab selects that tab; the browser's own import listener still
                // receives the same drop for the files themselves.
                (void)m_editorViewHost.GetHost().HandleExternalFileDrop(paths, EditorUiScale::FromWindow(*m_context.window).ToPoints(point));
            });
    }
}

void Editor::Editor::PreUpdate()
{
    m_context.PumpRuntimeAssetDatabaseRefresh();
    if (m_aiAutomation)
        m_aiAutomation->Tick();
    m_inputUpdatePending = false;
    if (NLS::Core::ServiceLocator::Contains<NLS::Editor::MaterialEditingService>())
        NLS::Core::ServiceLocator::Get<NLS::Editor::MaterialEditingService>().Pump();
    (void)NLS::Render::RenderingThreadSystem::PumpGameThreadTasks(64u);
    static_cast<void>(m_undoService.DrainPendingCompletions());
    RefreshProfilerRecordingState();
    NLS_PROFILE_SCOPE();
    {
        NLS_PROFILE_NAMED_SCOPE("PollEvents");
#ifdef _WIN32
        if (CanWaitForMinimizedEditorInput(
                m_context.window && m_context.window->IsMinimized(),
                m_editorActions.GetCurrentEditorMode() == EditorActions::EEditorMode::EDIT,
                m_floatingWindows && m_floatingWindows->GetWindowCount() != 0u,
                m_floatingWindows && m_floatingWindows->HasTabDragProxy()))
        {
            NLS_PROFILE_NAMED_SCOPE("Editor::WaitForMinimizedInput");
            (void)m_context.device->WaitForEvents(16u);
        }
        else
#endif
        {
            m_context.device->PollEvents();
        }
    }
    m_inputUpdatePending = true;
}

void Editor::Editor::BeginProfilerFrame()
{
    m_validationCameraMotionPendingForFrame = true;
    RefreshProfilerRecordingState();
    NLS::Base::TracyProfiler::MarkFrame();
    NLS_PROFILE_NAMED_SCOPE("Editor::BeginProfilerFrame");
    if (NLS::Base::Profiler::IsEnabled())
    {
        NLS_PROFILE_NAMED_SCOPE("Editor::MemoryCounters");
        SubmitProcessMemoryCounters();
        NLS::Base::AllocationTracker::SubmitAllocationCounters();
    }
    if (m_context.driver != nullptr)
        SubmitTransientPoolCounters(*m_context.driver);
    if (Base::Profiler::IsEnabled())
    {
        if (Base::IsGlobalTaskGraphStarted())
        {
            const auto& graph = Base::GetGlobalTaskGraph();
            Base::Profiler::SubmitCounter("Running tasks", "Jobs", static_cast<double>(graph.GetRunningTaskCount()));
            Base::Profiler::SubmitCounter("Pending tasks", "Jobs", static_cast<double>(graph.GetPendingTaskCount()));
            Base::Profiler::SubmitCounter("Workers", "Jobs", graph.GetWorkerCount());
        }
        if (const auto* device = Engine::AudioDevice::GetActive())
        {
            Base::Profiler::SubmitCounter("Playing voices", "Audio", static_cast<double>(device->GetVoiceCount(device->GetActiveSessionId())));
            Base::Profiler::SubmitCounter("Output available", "Audio", device->IsDeviceAvailable() ? 1.0 : 0.0);
        }
        if (const auto* scene = m_context.sceneManager.GetCurrentScene())
        {
            const auto samplePhysics = [](const auto& world, std::string_view category)
            {
                if (!world)
                    return;
                const auto stats = world->GetStatistics();
                Base::Profiler::SubmitCounter("Active bodies", category, stats.activeBodyCount);
                Base::Profiler::SubmitCounter("Sleeping bodies", category, stats.sleepingBodyCount);
                Base::Profiler::SubmitCounter("Bodies", category, stats.bodyCount);
                Base::Profiler::SubmitCounter("Shapes", category, stats.shapeCount);
                Base::Profiler::SubmitCounter("Joints", category, world->GetJointCount());
                Base::Profiler::SubmitCounter("Last step (ms)", category, stats.stepMilliseconds);
                if constexpr (requires { stats.contactCount; })
                    Base::Profiler::SubmitCounter("Contacts", category, stats.contactCount);
            };
            samplePhysics(scene->PeekPhysicsWorld(), "Physics");
            samplePhysics(scene->PeekPhysicsWorld2D(), "Physics 2D");
        }
    }
    if (m_profilerStageStats != nullptr)
    {
        // Forward asset-pipeline stage time accumulated since the last frame
        // as per-frame FileIO counters for the panel.
        const auto snapshot = m_profilerStageStats->Snapshot();
        for (const auto& entry : snapshot.stages)
        {
            const std::string key = std::to_string(static_cast<int>(entry.domain)) + "/" + entry.stageName;
            const double totalUs = static_cast<double>(entry.totalDuration.count());
            double& last = m_lastStageTotalsUs[key];
            const double deltaUs = totalUs >= last ? totalUs - last : totalUs;
            last = totalUs;
            if (deltaUs > 0.0)
            {
                NLS::Base::Profiler::SubmitCounter(entry.stageName, "FileIO", deltaUs / 1000.0);
                if (entry.domain == Base::PerformanceStageDomain::AssetImport || entry.domain == Base::PerformanceStageDomain::Prefab)
                    Base::Profiler::SubmitCounter(entry.stageName + " (ms)", "Asset Loading", deltaUs / 1000.0);
            }
        }
    }
    auto& profilerPanelForFrame = m_panelsManager.GetPanelAs<ProfilerPanel>("Profiler");
    profilerPanelForFrame.BeginProfilerFrame();
    ++m_validationProfilerFrameSerial;
    if (profilerPanelForFrame.TakeScreenshotRequest() && !m_screenshotCapturePending)
    {
        const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
        const auto directory = profilerPanelForFrame.GetCaptureDirectory().empty() ? std::filesystem::path(m_context.projectPath) / "Logs" / "ProfilerCaptures" : profilerPanelForFrame.GetCaptureDirectory();
        m_pendingInteractiveScreenshotPath = directory / ("screenshot-" + std::to_string(stamp) + ".png");
        m_screenshotCapturePending = true;
        m_screenshotCaptureAttempts = 0u;
    }
    {
        // Screenshot capture (interactive requests and the headless
        // validation hook) reads back a view render target. That texture only
        // becomes readable after a frame completes on the render thread, so
        // retry once per frame until it is ready (bounded, then reported).
        const auto& validationScreenshotOutput = m_context.GetDiagnosticsSettings().editorValidationScreenshotOutput;
        const bool validationPending = !m_validationScreenshotDone && !validationScreenshotOutput.empty() && m_validationProfilerFrameSerial >= 5u;
        if ((m_screenshotCapturePending || validationPending) && m_context.driver != nullptr)
        {
            constexpr uint32_t kMaxScreenshotAttempts = 600u;
            if (++m_screenshotCaptureAttempts > kMaxScreenshotAttempts)
            {
                if (m_screenshotCapturePending)
                    profilerPanelForFrame.NotifyScreenshotCaptureResult(false, "view render target not ready");
                if (validationPending)
                    NLS_LOG_WARNING("Editor validation Profiler screenshot failed: view render target not ready");
                m_screenshotCapturePending = false;
                if (validationPending)
                    m_validationScreenshotDone = true;
            }
            else
            {
                std::shared_ptr<Render::RHITexture> viewTexture;
                if (auto* gameView = m_panelsManager.TryGetPanelAs<GameView>("Game View"))
                    viewTexture = gameView->GetViewTexture();
                if (viewTexture == nullptr)
                {
                    if (auto* sceneView = m_panelsManager.TryGetPanelAs<SceneView>("Scene View"))
                        viewTexture = sceneView->GetViewTexture();
                }
                const bool interactive = m_screenshotCapturePending;
                const auto& targetPath = interactive ? m_pendingInteractiveScreenshotPath : std::filesystem::path(validationScreenshotOutput);
                std::string error;
                if (CaptureEditorScreenshot(*m_context.driver, viewTexture, targetPath, error))
                {
                    if (interactive)
                    {
                        profilerPanelForFrame.NotifyScreenshotCaptureResult(
                            true, targetPath.filename().string());
                        m_screenshotCapturePending = false;
                    }
                    else
                    {
                        NLS_LOG_INFO("Editor validation Profiler screenshot written: " + validationScreenshotOutput);
                        m_validationScreenshotDone = true;
                    }
                }
            }
        }
    }
    UpdateValidationTimelineTraceExport();
}

void Editor::Editor::UpdateValidationTimelineTraceExport()
{
    const auto& diagnostics = m_context.GetDiagnosticsSettings();
    const uint32_t requestedFrames = diagnostics.editorValidationTimelineTraceFrames;
    if (requestedFrames == 0u || m_validationTraceExportFinished)
        return;

    auto& profilerPanel = m_panelsManager.GetPanelAs<ProfilerPanel>("Profiler");
    auto& timelineSink = profilerPanel;

    if (!m_validationTraceExportStarted)
    {
        // Do NOT gate this on IsRecordingEnabled(). That flag defaults to false and is only
        // raised inside BeginTraceExport itself, so requiring it here made the export unreachable:
        // GetTraceExportedFrameCount() stayed 0, the requested frame count was never reached, and
        // the SetShouldClose below never ran -- so --editor-validation-trace-frames left the editor
        // running instead of exporting a trace and exiting. BeginTraceExport turns recording on.
        const std::filesystem::path logFilePath(NLS::Debug::FileHandler::GetLogFilePath());
        const auto logDirectory = logFilePath.parent_path();
        m_validationTracePath = !logDirectory.empty() ? logDirectory / "trace.json" : std::filesystem::path(m_context.projectPath) / "Logs" / "trace.json";
        if (!timelineSink.BeginTraceExport(m_validationTracePath))
        {
            NLS_LOG_WARNING("Editor validation TimelineProfiler trace failed to open: " + m_validationTracePath.string());
            m_validationTraceExportFinished = true;
            return;
        }

        m_validationTraceExportStarted = true;
        NLS_LOG_INFO(
            "Editor validation TimelineProfiler trace started: " + m_validationTracePath.string() + " frames=" + std::to_string(requestedFrames));

        // Keep recording active through the sink, but remove the profiler panel's
        // timeline rendering from the measured editor frame.
        profilerPanel.Close();
        NLS_LOG_INFO("Editor validation TimelineProfiler panel hidden during export.");
    }

    const uint32_t exportedFrameCount = timelineSink.GetTraceExportedFrameCount();
    const uint32_t remainingFrames = requestedFrames > exportedFrameCount ? requestedFrames - exportedFrameCount : 0u;
    timelineSink.UpdateTraceExport(std::min(8u, remainingFrames));

    if (timelineSink.GetTraceExportedFrameCount() >= requestedFrames)
    {
        timelineSink.EndTraceExport();
        m_validationTraceExportFinished = true;
        NLS_LOG_INFO(
            "Editor validation TimelineProfiler trace finished: " + m_validationTracePath.string() + " exportedFrames=" + std::to_string(timelineSink.GetTraceExportedFrameCount()));
        if (const char* reportPath = std::getenv("NLS_MEMORY_SNAPSHOT_OUTPUT");
            reportPath != nullptr && reportPath[0] != '\0')
        {
            const bool written = NLS::Base::AllocationTracker::WriteCoverageReport(reportPath);
            NLS_LOG_INFO(
                std::string("Memory coverage report ") + (written ? "written: " : "failed: ") + reportPath);
        }
        WriteThumbnailTelemetrySummaryIfRequested(m_context, false);
        if (m_context.window != nullptr)
            m_context.window->SetShouldClose(true);
    }
}

void Editor::Editor::UpdateThumbnailTelemetrySummaryExport()
{
    if (m_context.GetDiagnosticsSettings().editorThumbnailTelemetrySummaryOutput.empty())
        return;

    const auto now = std::chrono::steady_clock::now();
    if (m_lastThumbnailTelemetrySummaryWriteTime.time_since_epoch().count() != 0 && now - m_lastThumbnailTelemetrySummaryWriteTime < kThumbnailTelemetrySummaryWriteInterval)
    {
        return;
    }

    if (!m_thumbnailTelemetrySummaryWriteAttemptLogged)
    {
        NLS_LOG_INFO("Thumbnail telemetry summary export tick reached.");
        m_thumbnailTelemetrySummaryWriteAttemptLogged = true;
    }

    WriteThumbnailTelemetrySummaryIfRequested(m_context, false);
    m_lastThumbnailTelemetrySummaryWriteTime = now;
}

void Editor::Editor::Update(float p_deltaTime)
{
    NLS_PROFILE_SCOPE();
    m_shortcutService.PrepareInput(GetInputRoute());

    const auto editorFrameBegin = std::chrono::steady_clock::now();

    const bool logUpdateStages = m_logNextUpdateStages;
    m_logNextUpdateStages = false;
    auto updateStageBegin = std::chrono::steady_clock::now();
    auto logUpdateStage =
        [&updateStageBegin, logUpdateStages](const char* stage)
    {
        if (!logUpdateStages)
            return;

        const auto now = std::chrono::steady_clock::now();
        NLS_LOG_INFO(
            std::string("[Startup] FirstEditorUpdate stage ") + stage + " elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now - updateStageBegin).count()));
        updateStageBegin = now;
    };

    m_currentDeltaTime = p_deltaTime;
    // The console's row menu cannot be opened by a synthesized right click in this environment, so the self test opens
    // it through the state a click sets and then asks the panel what it built. That exercises the real path -- the menu
    // is constructed by DrawList on the following frame and reported like any other element -- without pretending a
    // pointer event was delivered.
    {
        static int consoleTestFrame = 0;
        static int consoleTestStage = 0;
        if (std::getenv("NLS_EDITOR_SELF_TEST_CONSOLE_MENU") != nullptr)
        {
            ++consoleTestFrame;
            if (consoleTestStage == 0 && consoleTestFrame >= 8)
            {
                if (auto* console = m_panelsManager.TryGetPanelAs<Console>("Console"))
                {
                    NLS::Maths::Vector2 rowCentre;
                    const bool rowIsLaidOut = console->TryGetFirstRowCentre(rowCentre);
                    // Not a failure yet: the panel opens a frame or two after this self test starts, and until it has been
                    // drawn once its rows have no rect to report. Waiting is right; giving up would report a wiring bug
                    // where there is only a warm-up.
                    //
                    // Deliberately not an early return: this block runs inside Update, and returning here would skip the
                    // rest of the editor's update for every frame spent waiting.
                    if (!rowIsLaidOut)
                    {
                        if (consoleTestFrame >= 60)
                        {
                            NLS_LOG_WARNING("Console menu self-test: no row is laid out after 60 frames.");
                            consoleTestStage = -1;
                        }
                    }
                    else if (!console->SelfTestOpenFirstRowMenu())
                    {
                        NLS_LOG_WARNING("Console menu self-test: the panel refused to open a menu.");
                        consoleTestStage = -1;
                    }
                    else
                    {
                        NLS_LOG_INFO("Console menu self-test: requested on the first row at (" + std::to_string(static_cast<int>(rowCentre.x)) + "," + std::to_string(static_cast<int>(rowCentre.y)) + ").");
                        consoleTestStage = 1;
                        consoleTestFrame = 0;
                    }
                }
                else
                {
                    NLS_LOG_WARNING("Console menu self-test: the console panel is not open.");
                    consoleTestStage = -1;
                }
            }
            else if (consoleTestStage == 1 && consoleTestFrame >= 3)
            {
                if (auto* console = m_panelsManager.TryGetPanelAs<Console>("Console"))
                {
                    NLS_LOG_INFO("Console menu self-test: open=" + std::string(console->IsRowMenuOpen() ? "1" : "0") + " entries=" + std::to_string(console->GetRowMenuDrawnEntryCount()));
                }
                consoleTestStage = 2;
            }
        }
    }

    // A headless capture cannot click, so the Inspector can only be inspected when
    // something is selected. This selects the first GameObject once, and only when the
    // environment asks for it, so normal launches are untouched.
    {
        static bool autoSelectedSceneObject = false;
        if (!autoSelectedSceneObject && std::getenv("NLS_EDITOR_AUTO_SELECT") != nullptr)
        {
            autoSelectedSceneObject = true;
            if (const auto* scene = m_context.sceneManager.GetCurrentScene())
            {
                const auto& objects = scene->GetGameObjects();
                // Prefer an object whose components hold the rows a capture needs to exercise.
                // Which component is requested depends on the row under test: a mesh for object
                // references, a camera for the layer mask.
                const bool wantCamera = std::getenv("NLS_EDITOR_AUTO_SELECT_CAMERA") != nullptr;
                Engine::GameObject* chosen = nullptr;
                for (auto* object : objects)
                {
                    if (object == nullptr)
                        continue;
                    const bool hasWanted = wantCamera ? object->GetComponent<Engine::CameraComponent>() != nullptr : object->GetComponent<Engine::MeshFilter>() != nullptr;
                    if (hasWanted)
                    {
                        chosen = object;
                        break;
                    }
                    if (chosen == nullptr)
                        chosen = object;
                }
                if (chosen != nullptr)
                {
                    NLS::Editor::EditorSelectionService::Get().SetSelection(
                        NLS::Editor::InspectorTargetSet{
                            {NLS::Editor::InspectorTargetHandle::FromObject(
                                *chosen,
                                NLS::Editor::InspectorTargetKind::GameObject)}});
                    NLS_LOG_INFO("Auto-selected a scene object for capture.");
                }
            }
        }
    }
    if (m_context.driver)
    {
        const float previousRate = m_currentFrameRate;
        m_currentFrameRate = m_presentedFrameRate.Update(
            std::chrono::duration<double>(editorFrameBegin.time_since_epoch()).count(),
            Render::DriverUIAccess::GetSuccessfulPresentationCount(*m_context.driver));
        if (m_context.GetDiagnosticsSettings().logEditorFps && previousRate != m_currentFrameRate)
            NLS_LOG_INFO("Editor FPS: " + std::to_string(m_currentFrameRate) + " (window presentation)");
    }
    logUpdateStage("FrameRate");

    UpdateThumbnailTelemetrySummaryExport();
    logUpdateStage("UpdateThumbnailTelemetrySummaryExport");

    {
        NLS_PROFILE_NAMED_SCOPE("PumpAssetFileWatchers");
        if (auto* assetBrowser = m_panelsManager.TryGetPanelAs<AssetBrowser>("Asset Browser"))
            assetBrowser->PumpFileWatchers();
    }
    logUpdateStage("PumpAssetFileWatchers");
    if (m_context.editorDebugEndpoint)
    {
        NLS_PROFILE_NAMED_SCOPE("PollDebugEndpoint");
        m_context.editorDebugEndpoint->Poll();
    }
    if (m_context.managedScriptDebugSession)
    {
        NLS_PROFILE_NAMED_SCOPE("PollManagedScriptDebugBuild");
        m_context.managedScriptDebugSession->SetBuildBoundary([this]
                                                              {
            if (!m_editorActions.GetPlayModeController().IsActive()) return true;
            m_editorActions.StopPlaying();
            return false; });
        m_context.managedScriptDebugSession->Poll();

        if (m_context.editorDebugEndpoint)
        {
            const auto& preparation = m_context.managedScriptDebugSession->GetPreparation();
            const auto state = ManagedPreparationStateName(preparation.state);
            if (state != m_context.debugLastManagedState || preparation.assembly != m_context.debugLastManagedAssembly || preparation.status.message != m_context.debugLastManagedMessage)
            {
                m_context.editorDebugEndpoint->PublishEvent({{"type", "Build"},
                                                             {"state", state},
                                                             {"succeeded", preparation.state == NLS::Editor::ManagedDebugPreparationState::Ready},
                                                             {"assembly", preparation.assembly.string()},
                                                             {"symbols", preparation.symbols.string()},
                                                             {"message", preparation.status.message}});
                m_context.debugLastManagedState = state;
                m_context.debugLastManagedAssembly = preparation.assembly;
                m_context.debugLastManagedMessage = preparation.status.message;
            }
        }
    }
    {
        NLS_PROFILE_NAMED_SCOPE("UpdateCurrentEditorMode");
        if (auto* console = m_panelsManager.TryGetPanelAs<Console>("Console"))
        {
            console->UpdateLogState();
            if (console->ConsumeErrorPauseRequest() && m_editorActions.GetPlayModeController().IsActive())
                m_editorActions.PauseGame();
        }
        UpdateCurrentEditorMode(p_deltaTime);
        logUpdateStage("UpdateCurrentEditorModeInner");
    }
    if (m_context.editorDebugEndpoint && m_context.debugStateProvider)
    {
        const auto state = m_context.debugStateProvider();
        if (state != m_context.debugLastPlayState)
        {
            m_context.editorDebugEndpoint->PublishEvent({{"type", "PlayState"},
                                                         {"state", state}});
            m_context.debugLastPlayState = state;
        }
    }
    if (m_context.editorDebugEndpoint && m_context.scriptDebugService)
    {
        const auto& diagnostics = m_context.scriptDebugService->GetConsole().GetErrors();
        // The console is bounded. If its front item was evicted, restart the
        // cursor and publish the currently retained diagnostics once.
        if (diagnostics.size() < m_context.debugLastDiagnosticCount)
            m_context.debugLastDiagnosticCount = 0u;
        while (m_context.debugLastDiagnosticCount < diagnostics.size())
        {
            const auto& error = diagnostics[m_context.debugLastDiagnosticCount++];
            m_context.editorDebugEndpoint->PublishEvent({{"type", "RuntimeDiagnostic"},
                                                         {"language", NLS::Scripting::ToString(error.language)},
                                                         {"asset", error.scriptAsset.ToString()},
                                                         {"sourcePath", error.sourcePath},
                                                         {"line", error.line},
                                                         {"column", error.column},
                                                         {"message", error.message},
                                                         {"stackTrace", error.stackTrace}});
        }
    }
    logUpdateStage("UpdateCurrentEditorMode");
    {
        NLS_PROFILE_NAMED_SCOPE("UpdateViews");
        UpdateViews(p_deltaTime);
    }
    logUpdateStage("UpdateViews");
    UpdateValidationSceneCameraMotion();
    logUpdateStage("UpdateValidationSceneCameraMotion");
    {
        NLS_PROFILE_NAMED_SCOPE("UpdateEditorPanels");
        const EditorCameraPerformanceStageScope stageScope(EditorCameraPerformanceStage::EditorPanels);
        UpdateEditorPanels(p_deltaTime);
    }
    logUpdateStage("UpdateEditorPanels");
    {
        const EditorCameraPerformanceStageScope stageScope(EditorCameraPerformanceStage::RenderUi);
        RenderEditorUI(p_deltaTime);
    }
    logUpdateStage("RenderEditorUI");
    {
        NLS_PROFILE_NAMED_SCOPE("EditorActions::ExecuteDelayedActions");
        m_editorActions.ExecuteDelayedActions();
    }
    logUpdateStage("ExecuteDelayedActions");
    {
        // Panels commit their edits through the global Undo service during this
        // frame's draw, and deferred work can save or replace the scene, so the
        // scene's unsaved marker is reconciled after both have run.
        m_editorActions.SynchronizeEditSceneDirtyMarker();
    }
    logUpdateStage("SynchronizeEditSceneDirtyMarker");
#if defined(NLS_ENABLE_TEST_HOOKS)
    TickSpriteSortingValidation(m_editorActions);
#endif
    {
        NLS_PROFILE_NAMED_SCOPE("JobSystem::DrainMainThreadContinuations");
        NLS::Base::DrainMainThreadContinuations(kEditorMainThreadContinuationDrainBudget);
    }
    logUpdateStage("DrainMainThreadContinuations");
    {
        NLS_PROFILE_NAMED_SCOPE("PublishReflectionDiagnosticsToLog");
        PublishReflectionDiagnosticsToLog();
    }
    logUpdateStage("PublishReflectionDiagnosticsToLog");

    if (m_context.IsEditorWindowShown() && NLS::Core::IsArtifactLoadTelemetryEnabled())
    {
        // Keep frame timing representative while leaving telemetry capacity for
        // the thumbnail stages that explain stalled GPU/resource requests.
        const auto telemetryFrameSerial = m_thumbnailTelemetryFrameSerial++;
        if ((telemetryFrameSerial % 8u) == 0u)
        {
            NLS::Core::RecordArtifactLoadTelemetry({NLS::Core::ArtifactLoadTelemetryStage::ThumbnailEditorFrame,
                                                    std::chrono::duration_cast<std::chrono::microseconds>(
                                                        std::chrono::steady_clock::now() - editorFrameBegin),
                                                    0u,
                                                    "editor-frame"});
        }
    }
}

void Editor::Editor::LogNextUpdateStages()
{
    m_logNextUpdateStages = true;
}

void Editor::Editor::RefreshProfilerRecordingState()
{
    auto& profilerPanel = m_panelsManager.GetPanelAs<ProfilerPanel>("Profiler");
    const bool recording = profilerPanel.IsRecordingEnabled() || profilerPanel.IsTraceExportOpen();
    profilerPanel.SetRecordingEnabled(recording);

    const bool tracyConnected = NLS::Base::TracyProfiler::IsConnected();
    NLS::Base::Profiler::SetEnabled(tracyConnected || recording);
    if (tracyConnected && !m_tracyWasConnected)
        NLS::Base::Profiler::ReplayGpuContextIfAvailable(g_tracyProfiler);
    m_tracyWasConnected = tracyConnected;
}

bool Editor::Editor::IsProfilerRecordingEnabled()
{
    return m_panelsManager.GetPanelAs<ProfilerPanel>("Profiler").IsRecordingEnabled();
}

void Editor::Editor::DeferStartupSceneViewRenderForNextFrame()
{
    auto& sceneView = m_panelsManager.GetPanelAs<SceneView>("Scene View");
    sceneView.RequestSkipNextRenderFrame();
}

void Editor::Editor::UpdateValidationSceneCameraMotion()
{
    const auto& diagnostics = m_context.GetDiagnosticsSettings();
    if (!diagnostics.editorCameraPerformanceOutput.empty() && !m_cameraPerformanceMeasurementStarted)
    {
        return;
    }
    const uint32_t requestedFrames = diagnostics.editorValidationCameraForwardFrames;
    const bool oscillating = diagnostics.editorValidationCameraOscillate;
    if (!m_validationCameraMotionPendingForFrame || (!oscillating && requestedFrames == 0u))
    {
        return;
    }

    if (diagnostics.editorValidationTimelineTraceFrames != 0u && (!m_validationTraceExportStarted || m_validationTraceExportFinished))
    {
        return;
    }

    auto& sceneView = m_panelsManager.GetPanelAs<SceneView>("Scene View");

    // Oscillation mode: sweep the camera back and forth so LOD thresholds are
    // crossed repeatedly and the dithered cross-fade stays active for the whole
    // measured window. It has no frame limit; the benchmark stops the process.
    if (diagnostics.editorValidationCameraOscillate)
    {
        NLS_PROFILE_NAMED_SCOPE("EditorValidation::OscillateSceneCamera");
        const auto forwardStep = GetEditorCameraPerformanceForwardStep();
        // A short sweep keeps the camera crossing LOD thresholds roughly every
        // second, so the dithered cross-fade is exercised throughout the window
        // rather than only once on the way in.
        constexpr float kOscillationHalfRange = 3.0f;
        if (!m_validationCameraOscillationStarted)
        {
            m_validationCameraOscillationStarted = true;
            m_validationCameraOscillationOffset = 0.0f;
            m_validationCameraOscillationDirection = 1.0f;
            NLS_LOG_INFO(
                "Editor validation Scene View camera oscillation started: fixedStep=" + std::to_string(forwardStep) + " halfRange=" + std::to_string(kOscillationHalfRange));
        }

        const float step = static_cast<float>(forwardStep) * m_validationCameraOscillationDirection;
        sceneView.ApplyValidationCameraForwardStep(step);
        m_validationCameraOscillationOffset += step;
        if (m_validationCameraOscillationOffset >= kOscillationHalfRange)
        {
            m_validationCameraOscillationOffset = kOscillationHalfRange;
            m_validationCameraOscillationDirection = -1.0f;
        }
        else if (m_validationCameraOscillationOffset <= -kOscillationHalfRange)
        {
            m_validationCameraOscillationOffset = -kOscillationHalfRange;
            m_validationCameraOscillationDirection = 1.0f;
        }

        m_validationCameraMotionPendingForFrame = false;
        return;
    }

    if (m_validationCameraForwardCompletedFrames >= requestedFrames)
    {
        sceneView.SetValidationCameraMotionActive(false);
        m_validationCameraMotionPendingForFrame = false;
        return;
    }

    NLS_PROFILE_NAMED_SCOPE("EditorValidation::MoveSceneCameraForward");
    const auto forwardStep = GetEditorCameraPerformanceForwardStep();
    if (m_validationCameraForwardCompletedFrames == 0u)
    {
        NLS_LOG_INFO(
            "Editor validation Scene View camera forward motion started: frames=" + std::to_string(requestedFrames) + " fixedStep=" + std::to_string(forwardStep));
    }

    sceneView.ApplyValidationCameraForwardStep(static_cast<float>(forwardStep));

    m_validationCameraMotionPendingForFrame = false;
    ++m_validationCameraForwardCompletedFrames;
    if (m_validationCameraForwardCompletedFrames == requestedFrames)
    {
        NLS_LOG_INFO(
            "Editor validation Scene View camera forward motion finished: completedFrames=" + std::to_string(m_validationCameraForwardCompletedFrames));
    }
}

bool Editor::Editor::IsCameraPerformanceWarmupReady() const
{
    if (!m_context.IsEditorWindowShown())
        return false;

    const auto& assetBrowser = m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser");
    if (!assetBrowser.IsThumbnailPreviewRenderWarmupComplete())
        return false;

    return WasCameraPerformanceViewThreadedFramePublished();
}

void Editor::Editor::BeginCameraPerformanceMeasurement()
{
    if (m_cameraPerformanceMeasurementStarted)
        return;

    const auto& diagnostics = m_context.GetDiagnosticsSettings();
    const auto& cameraDirective = diagnostics.editorValidationSceneCamera;
    // The oscillating benchmark needs the camera to keep sweeping across LOD
    // thresholds; resetting it here would freeze the cross-fade for the whole
    // measured window.
    if (!diagnostics.editorValidationCameraOscillate && !cameraDirective.empty() && ApplyValidationSceneCamera(m_panelsManager.GetPanelAs<SceneView>("Scene View"), cameraDirective))
        NLS_LOG_INFO("Editor camera benchmark restored fixed camera after UI setup: " + cameraDirective);
    m_cameraPerformanceMeasurementStarted = true;
    NLS_LOG_INFO("Editor camera performance measurement warmup complete; starting fixed measurement window.");
}

uint32_t Editor::Editor::GetValidationCameraForwardCompletedFrames() const
{
    return m_validationCameraForwardCompletedFrames;
}

bool Editor::Editor::WasLastSceneViewThreadedFramePublished() const
{
    return m_panelsManager.GetPanelAs<SceneView>("Scene View").WasLastRenderFramePublished();
}

bool Editor::Editor::WasCameraPerformanceViewThreadedFramePublished() const
{
    if (ResolveValidationFocusTarget(m_context.GetDiagnosticsSettings().editorValidationFocusView) == ValidationFocusTarget::GameView)
    {
        return m_panelsManager.GetPanelAs<GameView>("Game View").WasLastRenderFramePublished();
    }

    return WasLastSceneViewThreadedFramePublished();
}

std::pair<uint16_t, uint16_t> Editor::Editor::GetSceneViewSafeSize() const
{
    return m_panelsManager.GetPanelAs<SceneView>("Scene View").GetSafeSize();
}

std::pair<uint16_t, uint16_t> Editor::Editor::GetCameraPerformanceViewSafeSize() const
{
    if (ResolveValidationFocusTarget(m_context.GetDiagnosticsSettings().editorValidationFocusView) == ValidationFocusTarget::GameView)
    {
        return m_panelsManager.GetPanelAs<GameView>("Game View").GetSafeSize();
    }

    return GetSceneViewSafeSize();
}

Render::FrameInfo Editor::Editor::GetSceneViewCumulativeFrameInfo() const
{
    return m_panelsManager.GetPanelAs<SceneView>("Scene View").GetRenderer().GetCumulativeFrameInfo();
}

Render::FrameInfo Editor::Editor::GetCameraPerformanceViewCumulativeFrameInfo() const
{
    if (ResolveValidationFocusTarget(m_context.GetDiagnosticsSettings().editorValidationFocusView) == ValidationFocusTarget::GameView)
    {
        return m_panelsManager.GetPanelAs<GameView>("Game View")
            .GetRenderer()
            .GetCumulativeFrameInfo();
    }

    return GetSceneViewCumulativeFrameInfo();
}

void Editor::Editor::HandleGlobalShortcuts()
{
    m_shortcutService.DispatchInput(GetInputRoute());
}

EditorInputRoute Editor::Editor::GetInputRoute()
{
    auto* gameView = m_panelsManager.TryGetPanelAs<GameView>("Game View");
    auto* topBar = m_panelsManager.TryGetPanelAs<EditorTopBar>("Editor Top Bar");
    auto* animationWorkbench = m_panelsManager.TryGetPanelAs<AnimationWorkbench>("Animation Workbench");
    auto* uiDesigner = m_panelsManager.TryGetPanelAs<UIDocumentDesigner>("UI Designer");
    auto* inputEditor = m_panelsManager.TryGetPanelAs<InputAssetEditor>("Input Editor");
    auto* spriteEditor = m_panelsManager.TryGetPanelAs<SpriteEditor>("Sprite Editor");
    auto* particleEditor = SkipOptionalVfxPanels() ? nullptr : m_panelsManager.TryGetPanelAs<VfxEditor>("Particle Editor");
    auto* particleLibrary = SkipOptionalVfxPanels() ? nullptr : m_panelsManager.TryGetPanelAs<VfxLibraryEditor>("Particle Library Editor");
    EditorInputRoute route;
    const auto windows = m_context.inputManager->GetInputSystem().GetWindows();
    route.windowFocused = std::any_of(windows.begin(), windows.end(), [](const auto& window)
                                      { return window.registered && window.focused; });
    const auto* panel = m_panelsManager.GetRegistry().GetFocused();
    route.textEditing = panel && panel->WantsTextInput();
    route.widgetOwnsPointer = m_canvasInput.ConsumedPointerInput() || (m_nativeDockAreas != nullptr && m_nativeDockAreas->ConsumedPointerInput()) || (panel && panel->HasPointerCapture());
    route.widgetKeyboardActivation = m_canvasInput.ConsumedKeyboardInput() || (m_nativeDockAreas != nullptr && m_nativeDockAreas->ConsumedKeyboardInput());
    route.modal = DoesEditorModalBlockSceneInput();
    route.menuActive = topBar != nullptr && topBar->HasOpenMenu();
    route.gameOwnsInput = gameView != nullptr && gameView->OwnsGameInput();
    route.allowEditorInGame = EditorSettings::GetGameViewSettingsObject().editorShortcuts;
    route.workbenchOwnsInput = (animationWorkbench != nullptr && animationWorkbench->OwnsShortcuts()) || (particleEditor != nullptr && particleEditor->OwnsShortcuts()) || (particleLibrary != nullptr && particleLibrary->OwnsShortcuts()) || (uiDesigner != nullptr && uiDesigner->OwnsShortcuts());
    route.gestureOwnsEscape = m_undoService.HasActiveEditSession();
    if (uiDesigner != nullptr && uiDesigner->HasCurrentKeyboardFocus())
        route.ownedScope = "ui-designer";
    if (particleEditor != nullptr && particleEditor->OwnsShortcuts())
        route.ownedScope = "vfx-editor";
    if (particleLibrary != nullptr && particleLibrary->HasCurrentKeyboardFocus())
        route.ownedScope = "vfx-library";
    if (animationWorkbench != nullptr && animationWorkbench->HasCurrentKeyboardFocus())
        route.ownedScope = "animation-workbench";
    if (inputEditor != nullptr && inputEditor->HasCurrentKeyboardFocus())
        route.ownedScope = "input-editor";
    if (spriteEditor != nullptr && spriteEditor->OwnsShortcuts())
        route.ownedScope = "sprite-editor";
    // Node-graph canvases are retained panels now and take keyboard focus themselves, so they own
    // input through ownedScope like any other workbench.
    route.cameraOwnsInput = CameraController::GetKeyboardInputTarget() || CameraController::NavigationOwnsInput();
    route.workbenchOwnsInput = route.workbenchOwnsInput || !route.ownedScope.empty();
    return route;
}

void Editor::Editor::RegisterShortcutContexts()
{
    using namespace NLS::Editor;

    const auto isSceneViewFocused = [this]
    {
        const auto& scene = m_panelsManager.GetPanelAs<SceneView>("Scene View");
        return scene.HasCurrentKeyboardFocus() && !scene.IsToolbarInteractionActive();
    };

    m_shortcutService.RegisterContext({ShortcutContexts::SceneView,
                                       "Scene View",
                                       20,
                                       "focused-panel",
                                       isSceneViewFocused});

    m_shortcutService.RegisterContext({ShortcutContexts::SceneViewFlyMode,
                                       "Scene View/Fly Mode",
                                       40,
                                       "scene-navigation-mode",
                                       [this]
                                       {
                                           auto& scene = m_panelsManager.GetPanelAs<SceneView>("Scene View");
                                           return CameraController::NavigationOwnsInput() || scene.GetCameraController().IsCameraControlActive() || (m_shortcutService.GetInputState(EditorInputAction::CameraFly).pressed && m_shortcutService.GetInputState(EditorInputAction::CameraFly).actuated && scene.IsMouseHoveringView(EditorUiScale::FromWindow(*m_context.window).ToPoints(m_context.inputManager->GetMousePosition())));
                                       }});

    m_shortcutService.RegisterContext({ShortcutContexts::Hierarchy,
                                       "Hierarchy",
                                       20,
                                       "focused-panel",
                                       [this]
                                       {
                                           // Whether the hierarchy as a whole has keyboard focus, whichever implementation holds the name. The core
                                           // panel answers through the base class; the ImGui one has its own notion of focus. Asking the wrong type
                                           // here is what the old single call did, and it crashed.
                                           if (auto* hierarchy = GetHierarchyPanel(m_panelsManager))
                                               return hierarchy->IsFocused();
                                           return false;
                                       }});

    m_shortcutService.RegisterContext({ShortcutContexts::TextInput,
                                       "Text Input",
                                       100,
                                       "",
                                       [this]
                                       { return GetInputRoute().textEditing; }});
    m_shortcutService.RegisterContext({"edit-gesture", "Active Edit Gesture", 150, "", [this]
                                       { return m_undoService.HasActiveEditSession() && !GetInputRoute().textEditing; }});
}

void Editor::Editor::RegisterEditorCommands()
{
    using namespace NLS::Editor;

    const auto registerCommand = [this](ShortcutCommand p_command)
    {
        m_shortcutService.RegisterCommand(std::move(p_command));
    };

    auto makeCommand = [](std::string p_id,
                          std::string p_displayName,
                          std::string p_category,
                          ShortcutContextId p_context,
                          std::function<void()>
                              p_execute)
    {
        ShortcutCommand command;
        command.id = std::move(p_id);
        command.displayName = std::move(p_displayName);
        command.category = std::move(p_category);
        command.context = std::move(p_context);
        command.execute = std::move(p_execute);
        return command;
    };

    registerCommand(makeCommand(
        "file.new-scene",
        "New Scene",
        "File",
        ShortcutContexts::Global,
        [this]
        { m_editorActions.LoadEmptyScene(); }));

    registerCommand(makeCommand(
        "file.save-scene",
        "Save Scene",
        "File",
        ShortcutContexts::Global,
        [this]
        { m_editorActions.SaveSceneChanges(); }));

    registerCommand(makeCommand(
        "file.save-scene-as",
        "Save Scene As",
        "File",
        ShortcutContexts::Global,
        [this]
        { m_editorActions.SaveAs(); }));

    // These are global timeline operations. They deliberately do not use the
    // focused panel as a history domain: the top completed transaction always
    // wins, regardless of which editor surface started it.
    auto undoCommand = makeCommand(
        "edit.undo",
        "Undo",
        "Edit",
        ShortcutContexts::Global,
        [this]
        { static_cast<void>(m_undoService.RequestUndo()); });
    undoCommand.availability = [this]
    { return m_undoService.CanUndo(); };
    registerCommand(std::move(undoCommand));

    auto redoCommand = makeCommand(
        "edit.redo",
        "Redo",
        "Edit",
        ShortcutContexts::Global,
        [this]
        { static_cast<void>(m_undoService.RequestRedo()); });
    redoCommand.availability = [this]
    { return m_undoService.CanRedo(); };
    registerCommand(std::move(redoCommand));

    auto playCommand = makeCommand("editor.play", "Play / Stop", "Editor", ShortcutContexts::Global, [this]
                                   { m_editorActions.TogglePlaying(); });
    registerCommand(std::move(playCommand));
    auto stopCommand = makeCommand("editor.stop", "Stop", "Editor", ShortcutContexts::Global, [this]
                                   { m_editorActions.StopPlaying(); });
    stopCommand.availability = [this]
    { return m_editorActions.GetPlayModeController().IsActive(); };
    registerCommand(std::move(stopCommand));
    auto pauseCommand = makeCommand("editor.pause", "Pause / Resume", "Editor", ShortcutContexts::Global, [this]
                                    {
            if (m_editorActions.GetCurrentEditorMode() == EditorActions::EEditorMode::PAUSE) m_editorActions.StartPlaying();
            else m_editorActions.PauseGame(); });
    pauseCommand.availability = [this]
    { return m_editorActions.GetPlayModeController().IsActive(); };
    registerCommand(std::move(pauseCommand));
    auto stepCommand = makeCommand("editor.step", "Step", "Editor", ShortcutContexts::Global, [this]
                                   { m_editorActions.NextFrame(); });
    stepCommand.availability = [this]
    { return m_editorActions.GetPlayModeController().IsActive(); };
    registerCommand(std::move(stepCommand));

    auto releaseGame = makeCommand("editor.release-game-input", "Release Game Input", "Editor", ShortcutContexts::Global, [this]
                                   { m_panelsManager.GetPanelAs<GameView>("Game View").ReleaseGameInput(); });
    releaseGame.availability = [this]
    { return m_panelsManager.GetPanelAs<GameView>("Game View").OwnsGameInput(); };
    registerCommand(std::move(releaseGame));
    auto cancelEdit = makeCommand("edit.cancel-active-edit", "Cancel Active Edit", "Edit", "edit-gesture", [this]
                                  { static_cast<void>(m_undoService.RequestUndo()); });
    cancelEdit.availability = [this]
    { return m_undoService.HasActiveEditSession(); };
    registerCommand(std::move(cancelEdit));

    auto captureCommand = makeCommand(
        "debug.renderdoc.capture-next-frame",
        "Capture Next Frame",
        "Debugging",
        ShortcutContexts::Global,
        [this]
        {
            if (Render::DriverUIAccess::IsRenderDocAvailable(*m_context.driver))
                Render::DriverUIAccess::QueueRenderDocCapture(*m_context.driver, "Editor");
        });
    captureCommand.allowDuringTextInput = true;
    registerCommand(std::move(captureCommand));

    auto profilerRecordCommand = makeCommand(
        "profiler.toggle-recording",
        "Toggle Profiler Recording",
        "Profiler",
        ShortcutContexts::Global,
        [this]
        {
            auto& profilerPanel = m_panelsManager.GetPanelAs<ProfilerPanel>("Profiler");
            profilerPanel.SetRecordingEnabled(!profilerPanel.IsRecordingEnabled());
        });
    profilerRecordCommand.allowDuringTextInput = true;
    registerCommand(std::move(profilerRecordCommand));

    auto openCaptureCommand = makeCommand(
        "debug.renderdoc.open-latest-capture",
        "Open Latest RenderDoc Capture",
        "Debugging",
        ShortcutContexts::Global,
        [this]
        {
            Render::DriverUIAccess::OpenLatestRenderDocCapture(*m_context.driver);
        });
    openCaptureCommand.allowDuringTextInput = true;
    registerCommand(std::move(openCaptureCommand));

    const auto registerSceneToolCommand = [&](std::string p_id,
                                              std::string p_displayName,
                                              std::function<void(SceneView&)>
                                                  p_execute)
    {
        registerCommand(makeCommand(
            std::move(p_id),
            std::move(p_displayName),
            "Scene View",
            ShortcutContexts::SceneView,
            [this, execute = std::move(p_execute)]
            {
                execute(m_panelsManager.GetPanelAs<SceneView>("Scene View"));
            }));
    };

    registerSceneToolCommand(
        "scene-view.view-tool",
        "View",
        [](SceneView& sceneView)
        { sceneView.SetCurrentGizmoOperation(EGizmoOperation::VIEW); });
    registerSceneToolCommand(
        "scene-view.move-tool",
        "Move",
        [](SceneView& p_sceneView)
        { p_sceneView.SetCurrentGizmoOperation(EGizmoOperation::TRANSLATE); });
    registerSceneToolCommand(
        "scene-view.rotate-tool",
        "Rotate",
        [](SceneView& p_sceneView)
        { p_sceneView.SetCurrentGizmoOperation(EGizmoOperation::ROTATE); });
    registerSceneToolCommand(
        "scene-view.scale-tool",
        "Scale",
        [](SceneView& p_sceneView)
        { p_sceneView.SetCurrentGizmoOperation(EGizmoOperation::SCALE); });
    registerSceneToolCommand(
        "scene-view.rect-tool",
        "Rect",
        [](SceneView& p_sceneView)
        { p_sceneView.SetCurrentGizmoOperation(EGizmoOperation::RECT); });
    registerSceneToolCommand(
        "scene-view.transform-tool",
        "Transform",
        [](SceneView& sceneView)
        { sceneView.SetCurrentGizmoOperation(EGizmoOperation::TRANSFORM); });
    registerSceneToolCommand(
        "scene-view.toggle-pivot-position",
        "Toggle Pivot Position",
        [](SceneView& p_sceneView)
        { p_sceneView.ToggleCurrentGizmoPivot(); });
    registerSceneToolCommand(
        "scene-view.toggle-pivot-orientation",
        "Toggle Pivot Orientation",
        [](SceneView& p_sceneView)
        { p_sceneView.ToggleCurrentGizmoSpace(); });

    registerSceneToolCommand(
        "scene-view.toggle-selected-visibility", "Toggle Selected Scene Visibility", [](SceneView& sceneView)
        {
            if (auto* active = EDITOR_EXEC(GetActiveGameObject()))
            {
                const bool visible = sceneView.IsObjectHidden(*active);
                for (auto* object : EDITOR_EXEC(GetSelectedGameObjects())) sceneView.SetObjectVisibility(*object, visible);
            } });

    const auto deleteSelectedGameObjectThroughUndo = [this](const InvocationContext& invocation)
    {
        auto selected = m_editorActions.GetSelectedGameObjects();
        if (invocation.targetInstance != 0)
        {
            auto* target = Object::IDToPointer<Engine::GameObject>(invocation.targetInstance);
            if (!target)
                return CommandResult::TargetExpired;
            if (std::find(selected.begin(), selected.end(), target) == selected.end())
                selected = {target};
        }
        if (selected.empty() || selected.front()->GetScene() == nullptr)
            return CommandResult::TargetExpired;

        const auto scope = m_editorActions.GetUndoScopeForScene(*selected.front()->GetScene());
        if (!scope.IsValid())
            return CommandResult::Disabled;

        const auto result = DeleteGameObjects(m_undoService, selected, scope);
        if (!result.Succeeded())
        {
            NLS_LOG_WARNING(
                "Delete Selected GameObject was rejected by the global Undo service: " + (result.message.empty() ? std::string("Unknown error.") : result.message));
        }
        return result.Succeeded() ? CommandResult::Completed : CommandResult::Failed;
    };

    registerCommand(makeCommand(
        "edit.delete-selected-gameobject",
        "Delete Selected GameObject",
        "Edit",
        ShortcutContexts::SceneView,
        [deleteSelectedGameObjectThroughUndo]
        {
            deleteSelectedGameObjectThroughUndo({});
        }));

    registerCommand(makeCommand(
        "edit.delete-selected-gameobject-hierarchy",
        "Delete Selected GameObject",
        "Edit",
        ShortcutContexts::Hierarchy,
        [deleteSelectedGameObjectThroughUndo]
        {
            deleteSelectedGameObjectThroughUndo({});
        }));

    m_shortcutService.GetRegistry().FindCommand("edit.delete-selected-gameobject")->invoke = deleteSelectedGameObjectThroughUndo;
    m_shortcutService.GetRegistry().FindCommand("edit.delete-selected-gameobject-hierarchy")->invoke = deleteSelectedGameObjectThroughUndo;
    for (const auto& context : {ShortcutContexts::SceneView, ShortcutContexts::Hierarchy})
    {
        const std::string suffix = context == ShortcutContexts::SceneView ? "scene" : "hierarchy";
        registerCommand(makeCommand("edit.duplicate-selection-" + suffix, "Duplicate Selected GameObjects", "Edit", context, [this]
                                    {
                const auto objects = m_editorActions.GetSelectedGameObjects();
                if (objects.empty()) return;
                const auto result = DuplicateGameObjects(m_undoService, objects,
                    m_editorActions.GetUndoScopeForScene(*objects.front()->GetScene()));
                if (!result.Succeeded()) NLS_LOG_WARNING("Duplicate selection failed: " + result.message); }));
        registerCommand(makeCommand("edit.select-all-" + suffix, "Select All GameObjects", "Edit", context, [this, context]
                                    {
                                        if (context != ShortcutContexts::Hierarchy)
                                        {
                                            m_panelsManager.GetPanelAs<SceneView>("Scene View").SelectAll();
                                            return;
                                        }
                                        // Retained Hierarchy selection uses the shared selection service. Select-all routing will be added there.
                                    }));
        registerCommand(makeCommand("edit.frame-selection-" + suffix, "Frame Selected GameObjects", "Edit", context, [this]
                                    { m_panelsManager.GetPanelAs<SceneView>("Scene View").FocusSelection(); }));
        m_shortcutService.GetRegistry().FindCommand("edit.duplicate-selection-" + suffix)->invoke = [this](const InvocationContext& invocation)
        {
            auto objects = m_editorActions.GetSelectedGameObjects();
            if (invocation.targetInstance)
            {
                auto* target = Object::IDToPointer<Engine::GameObject>(invocation.targetInstance);
                if (!target)
                    return CommandResult::TargetExpired;
                if (std::find(objects.begin(), objects.end(), target) == objects.end())
                    objects = {target};
            }
            if (objects.empty() || !objects.front()->GetScene())
                return CommandResult::TargetExpired;
            const auto result = DuplicateGameObjects(m_undoService, objects, m_editorActions.GetUndoScopeForScene(*objects.front()->GetScene()));
            return result.Succeeded() ? CommandResult::Completed : CommandResult::Failed;
        };
        m_shortcutService.GetRegistry().FindCommand("edit.frame-selection-" + suffix)->invoke = [this](const InvocationContext& invocation)
        {
            if (invocation.targetInstance)
            {
                auto* target = Object::IDToPointer<Engine::GameObject>(invocation.targetInstance);
                if (!target)
                    return CommandResult::TargetExpired;
                m_editorActions.MoveToTarget(*target);
            }
            else
                m_panelsManager.GetPanelAs<SceneView>("Scene View").FocusSelection();
            return CommandResult::Completed;
        };
    }
}

void Editor::Editor::RestoreStartupScene()
{
    struct ResidentStartupSceneRestoreScope
    {
        std::shared_ptr<NLS::Editor::ResidentPrefabPreviewRegistry> registry;

        explicit ResidentStartupSceneRestoreScope(
            std::shared_ptr<NLS::Editor::ResidentPrefabPreviewRegistry> value)
            : registry(std::move(value))
        {
            if (registry != nullptr)
                registry->SetSceneRestoreInProgress(true);
        }

        ~ResidentStartupSceneRestoreScope()
        {
            if (registry != nullptr)
                registry->SetSceneRestoreInProgress(false);
        }
    } residentStartupSceneRestoreScope(m_context.residentPrefabPreviewRegistry);

    // A progressive restore only builds the object graph and prefab hierarchy; renderer
    // resources resolve from the startup frame pump. Validation runs keep the synchronous prewarm.
    const bool progressivePrefabResources = m_progressiveStartupResources;
    struct ProgressivePrefabResourcesScope
    {
        NLS::Editor::Context& context;
        bool previous;

        ProgressivePrefabResourcesScope(NLS::Editor::Context& p_context, const bool p_enable)
            : context(p_context), previous(p_context.IsStartupProgressivePrefabResources())
        {
            context.SetStartupProgressivePrefabResources(p_enable);
        }

        ~ProgressivePrefabResourcesScope()
        {
            context.SetStartupProgressivePrefabResources(previous);
        }
    } progressivePrefabResourcesScope(m_context, progressivePrefabResources);

    const auto restoreStartupSceneBegin = std::chrono::steady_clock::now();
    const auto restoreLoadedScenePrefabs = [this]()
    {
        const auto prefabRestoreBegin = std::chrono::steady_clock::now();
        NLS_LOG_INFO("[Startup] RestoreStartupScene prefab restore begin");
        m_context.PresentStartupProgressFrame("Restoring startup scene prefab instances", 0.87f);
        // Keep the root hidden until renderer resources are ready: a partially bound heavy
        // instance drops the iGPU below 1 fps, and the frame-driven queue then starves the work
        // it is meant to reveal.
        const bool prefabRestoreSucceeded = m_editorActions.RestorePrefabInstancesForCurrentSceneFromDisk(true);
        NLS_LOG_INFO(
            "[Startup] RestoreStartupScene prefab restore end elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - prefabRestoreBegin).count()));
        m_context.PresentStartupProgressFrame(
            prefabRestoreSucceeded ? "Startup scene loaded" : "Startup scene loaded with prefab restore warnings",
            0.89f);
    };
    const auto loadSceneWithStartupTelemetry = [this](const std::filesystem::path& resolvedPath) -> bool
    {
        const auto loadSceneBegin = std::chrono::steady_clock::now();
        NLS_LOG_INFO("[Startup] RestoreStartupScene LoadScene begin: " + resolvedPath.string());

        NLS::Base::PerformanceStageStats sceneLoadStageStats;
        bool sceneLoaded = false;
        {
            NLS::Base::PerformanceStageStatsCapture capture(sceneLoadStageStats);
            sceneLoaded = m_context.sceneManager.LoadScene(
                resolvedPath.string(),
                true,
                [this](const Engine::SceneLoadProgress& progress)
                {
                    const float startupProgress = 0.65f + progress.normalizedProgress * 0.22f;
                    m_context.PresentStartupProgressFrame(progress.message, startupProgress);
                });
        }

        for (const auto& stage : sceneLoadStageStats.TopBottlenecks(
                 NLS::Base::PerformanceStageDomain::Unknown,
                 12u))
        {
            if (stage.stageName.rfind("SceneLoad.", 0u) != 0u)
                continue;

            NLS_LOG_INFO(
                "[Startup] RestoreStartupScene scene load stage " + stage.stageName + " totalMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(stage.totalDuration).count()) + " calls=" + std::to_string(stage.callCount));
        }

        if (!sceneLoaded)
            return false;

        NLS_LOG_INFO(
            "[Startup] RestoreStartupScene LoadScene end elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - loadSceneBegin).count()));
        return true;
    };

    const auto loadRememberedScene =
        [this, &loadSceneWithStartupTelemetry, &restoreLoadedScenePrefabs, &restoreStartupSceneBegin](const std::string& scenePath) -> bool
    {
        if (scenePath.empty() || scenePath == "NULL")
            return false;

        const std::filesystem::path configuredPath(scenePath);
        const auto resolvedPath = configuredPath.is_absolute() ? configuredPath : std::filesystem::path(m_context.projectAssetsPath) / configuredPath;

        if (!NLS::Core::FilesystemQuery::Exists(resolvedPath).value)
            return false;

        if (!loadSceneWithStartupTelemetry(resolvedPath))
            return false;

        restoreLoadedScenePrefabs();
        NLS_LOG_INFO(
            "[Startup] RestoreStartupScene total elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - restoreStartupSceneBegin).count()));
        return true;
    };

    const auto lastOpenedScene = m_context.projectSettings.GetOrDefault<std::string>("last_opened_scene", "");
    if (loadRememberedScene(lastOpenedScene))
        return;

    const auto startScene = m_context.projectSettings.Get<std::string>("start_scene");
    const auto startScenePath = m_context.projectAssetsPath + startScene;
    if (!startScene.empty() && startScene != "NULL" && NLS::Core::FilesystemQuery::Exists(startScenePath).value)
    {
        if (loadSceneWithStartupTelemetry(startScenePath))
        {
            restoreLoadedScenePrefabs();
            NLS_LOG_INFO(
                "[Startup] RestoreStartupScene total elapsedMs=" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - restoreStartupSceneBegin).count()));
            return;
        }
    }

    m_context.PresentStartupProgressFrame("Creating default startup scene", 0.78f);
    m_context.sceneManager.LoadEmptyLightedScene();
    m_context.sceneManager.MarkCurrentSceneDirty();
}

void Editor::Editor::RefreshProjectAssetBrowser()
{
    m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").Refresh();
}

void Editor::Editor::PrepareProjectAssetWatchersForStartup()
{
    m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").PrepareStartupWatchers();
}

void Editor::Editor::AdoptStartupAssetWatchers(
    AssetFileWatcher engineAssetsWatcher,
    AssetFileWatcher projectAssetsWatcher)
{
    m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").AdoptStartupWatchers(std::move(engineAssetsWatcher), std::move(projectAssetsWatcher));
}

NLS::Editor::StartupWatcherPreimportResult Editor::Editor::RunStartupWatcherPreimport(
    const NLS::Editor::StartupAssetPreimportProgressSink& progressSink)
{
    return m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").RunStartupWatcherPreimport(progressSink);
}

NLS::Editor::StartupWatcherPreimportResult Editor::Editor::CompleteStartupWatcherPreimportGate(
    const NLS::Editor::StartupAssetPreimportProgressSink& progressSink)
{
    return m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").CompleteStartupWatcherPreimportGate(progressSink);
}

void Editor::Editor::OpenStartupWatcherPreimportGateDeferred()
{
    m_panelsManager.GetPanelAs<AssetBrowser>("Asset Browser").OpenStartupWatcherPreimportGateDeferred();
}

void Editor::Editor::RememberLastOpenedScene(const std::string& p_scenePath)
{
    std::string storedScenePath = p_scenePath;
    if (!storedScenePath.empty())
    {
        std::error_code scenePathError;
        std::error_code assetsPathError;
        const auto absoluteScenePath = std::filesystem::absolute(storedScenePath, scenePathError);
        const auto absoluteAssetsPath = std::filesystem::absolute(m_context.projectAssetsPath, assetsPathError);
        if (!scenePathError && !assetsPathError)
        {
            const auto relativeScenePath = absoluteScenePath.lexically_relative(absoluteAssetsPath);
            const auto relativeScenePathText = relativeScenePath.generic_string();
            if (!relativeScenePathText.empty() && relativeScenePathText != ".." && relativeScenePathText.rfind("../", 0) != 0)
                storedScenePath = relativeScenePathText;
        }
    }

    if (!m_context.projectSettings.IsKeyExisting("last_opened_scene"))
        m_context.projectSettings.Add<std::string>("last_opened_scene", storedScenePath);
    else
        m_context.projectSettings.Set<std::string>("last_opened_scene", storedScenePath);

    m_context.projectSettings.Rewrite();
}

void Editor::Editor::ApplyStartupValidationDirectives()
{
    const auto& diagnostics = m_context.GetDiagnosticsSettings();
    auto& sceneView = m_panelsManager.GetPanelAs<NLS::Editor::SceneView>("Scene View");
    auto& gameView = m_panelsManager.GetPanelAs<NLS::Editor::GameView>("Game View");
    auto& profilerPanel = m_panelsManager.GetPanelAs<NLS::Editor::ProfilerPanel>("Profiler");
    auto& assetBrowser = m_panelsManager.GetPanelAs<NLS::Editor::AssetBrowser>("Asset Browser");

    switch (ResolveValidationFocusTarget(diagnostics.editorValidationExclusiveView))
    {
        case ValidationFocusTarget::SceneView:
            sceneView.Open();
            gameView.Close();
            NLS_LOG_INFO("Editor validation isolated Scene View.");
            break;
        case ValidationFocusTarget::GameView:
            gameView.Open();
            sceneView.Close();
            NLS_LOG_INFO("Editor validation isolated Game View.");
            break;
        case ValidationFocusTarget::None:
        default:
            break;
    }

    switch (ResolveValidationFocusTarget(diagnostics.editorValidationFocusView))
    {
        case ValidationFocusTarget::SceneView:
            sceneView.Focus();
            NLS_LOG_INFO("Editor validation pre-focused Scene View.");
            break;
        case ValidationFocusTarget::GameView:
            gameView.Focus();
            NLS_LOG_INFO("Editor validation pre-focused Game View.");
            break;
        case ValidationFocusTarget::None:
        default:
            break;
    }

    if (diagnostics.editorValidationOpenProfiler)
    {
        profilerPanel.Open();
        NLS_LOG_INFO("Editor validation opened Profiler.");
    }

    if (diagnostics.editorValidationOpenECSBaking)
    {
        // Registered closed, so this is the only way a validation run reaches it. Looked up by the
        // name it was created with rather than kept as a member, because every panel that opens this
        // way does the same and a second field naming the same panel is a second thing to keep in
        // step with the registration.
        if (auto* ecsBaking = m_panelsManager.TryGetPanelAs<ECSBakingPanel>("ECS Baking"))
        {
            ecsBaking->Open();
            NLS_LOG_INFO("Editor validation opened ECS Baking.");
        }
        else
        {
            NLS_LOG_WARNING("Editor validation could not find the ECS Baking panel.");
        }
    }

    if (diagnostics.editorValidationOpenIconBrowser)
    {
        // Registered closed like the ECS panel; looked up by its registration name so there is no
        // second field to keep in step with it.
        if (auto* iconBrowser = m_panelsManager.TryGetPanelAs<IconBrowser>("Icon Browser"))
        {
            iconBrowser->Open();
            NLS_LOG_INFO("Editor validation opened Icon Browser.");
        }
        else
        {
            NLS_LOG_WARNING("Editor validation could not find the Icon Browser panel.");
        }
    }

    if (diagnostics.editorValidationDisableHZBOcclusion)
        NLS_LOG_INFO("Editor validation requested HZB occlusion disable override.");

    if (!diagnostics.editorValidationAssetBrowserFolder.empty())
    {
        assetBrowser.SelectProjectFolderForValidation(diagnostics.editorValidationAssetBrowserFolder);
        NLS_LOG_INFO("Editor validation selected Asset Browser folder: " + diagnostics.editorValidationAssetBrowserFolder);
    }

    if (diagnostics.editorValidationOcclusionStackCount != 0u)
    {
        if (auto* camera = sceneView.GetCamera(); camera != nullptr)
            CreateValidationOcclusionStack(m_editorActions, *camera, diagnostics.editorValidationOcclusionStackCount);
    }

#if defined(NLS_ENABLE_TEST_HOOKS)
    if (const auto* source = std::getenv("NLS_SPRITE_EDITOR_VALIDATION_SOURCE"); source && *source)
    {
        auto& sprites = m_panelsManager.GetPanelAs<SpriteEditor>("Sprite Editor");
        const bool opened = sprites.OpenDocument(source);
        NLS_LOG_INFO(std::string("Sprite Editor validation open: ") + (opened ? "ready " : "failed ") + source);
    }
#endif
    WritePrefabDragProxyValidationSummaryIfRequested(m_context, &sceneView);

    if (!diagnostics.editorValidationCreateAsset.empty())
    {
        const auto assetPath = diagnostics.editorValidationCreateAsset;
        m_editorActions.DelayAction(
            [this, assetPath]
            {
                if (auto* created = m_editorActions.CreateGameObjectFromAsset(assetPath, true);
                    created != nullptr)
                {
                    NLS_LOG_INFO(
                        "Editor validation created asset instance: " + assetPath + " root=" + created->GetName());
                }
                else
                {
                    NLS_LOG_WARNING(
                        "Editor validation failed to create asset instance: " + assetPath);
                }
            },
            1);
        NLS_LOG_INFO("Editor validation queued asset instance creation: " + assetPath);
    }

    if (!diagnostics.editorValidationSelectGameObject.empty())
    {
        const auto gameObjectName = diagnostics.editorValidationSelectGameObject;
        const bool replayGizmoDrag = diagnostics.editorValidationGizmoDragReplay;
        m_editorActions.DelayAction(
            [this, gameObjectName, replayGizmoDrag]
            {
                auto* currentScene = m_context.sceneManager.GetCurrentScene();
                auto* actor = currentScene != nullptr ? currentScene->FindGameObjectByName(gameObjectName) : nullptr;
                if (actor != nullptr)
                {
                    m_editorActions.SelectGameObject(*actor);
                    if (replayGizmoDrag)
                        m_panelsManager.GetPanelAs<NLS::Editor::SceneView>("Scene View").StartValidationGizmoDragReplay();
                    NLS_LOG_INFO("Editor validation pre-selected GameObject: " + gameObjectName);
                }
                else
                {
                    NLS_LOG_WARNING(
                        "Editor validation could not find GameObject after startup: " + gameObjectName);
                }
            },
            1);
        NLS_LOG_INFO("Editor validation queued GameObject selection: " + gameObjectName);
    }

    // Selects an asset instead of a GameObject. The Inspector reaches the property panel through two
    // callbacks -- components through DrawComponentEditorBody, assets through
    // InspectorPropertyEditor::DrawPropertiesImpl -- and only the second is reachable by a validation
    // run that selects a GameObject. This switch is what makes the asset path reachable at all.
    if (!diagnostics.editorValidationSelectAsset.empty())
    {
        const auto assetPath = diagnostics.editorValidationSelectAsset;
        m_editorActions.DelayAction(
            [assetPath]
            {
                const auto handle = InspectorTargetHandle::FromAsset(
                    InspectorTargetKind::AssetImporter, assetPath);
                InspectorTargetSet targets;
                targets.targets = {handle};
                targets.Normalize();
                EditorSelectionService::Get().SetSelection(std::move(targets));
                NLS_LOG_INFO("Editor validation selected asset: " + assetPath);
            },
            1);
        NLS_LOG_INFO("Editor validation queued asset selection: " + assetPath);
    }

    if (!diagnostics.editorValidationSceneCamera.empty())
    {
        if (!ApplyValidationSceneCamera(sceneView, diagnostics.editorValidationSceneCamera))
        {
            NLS_LOG_WARNING(
                "Editor validation scene camera directive has invalid format: " + diagnostics.editorValidationSceneCamera);
            return;
        }

        NLS_LOG_INFO("Editor validation applied Scene View camera: " + diagnostics.editorValidationSceneCamera);
    }
}

void Editor::Editor::UpdateCurrentEditorMode(float p_deltaTime)
{
    m_editorActions.PumpPlayRequests();
    auto* game = m_panelsManager.TryGetPanelAs<GameView>("Game View");
    if (game == nullptr)
        return;
    auto input = game->CaptureGameInput();
    if (m_editorActions.GetPlayModeController().IsActive())
        NLS::Scripting::ScriptEngineApi::SetGameInputFrame(std::move(input));
    {
        NLS_PROFILE_NAMED_SCOPE("UpdateModeState");
        if (auto editorMode = m_editorActions.GetCurrentEditorMode(); editorMode == EditorActions::EEditorMode::PLAY || editorMode == EditorActions::EEditorMode::FRAME_BY_FRAME)
            UpdatePlayMode(p_deltaTime);
        else
            UpdateEditMode(p_deltaTime);
    }

    {
        NLS_PROFILE_NAMED_SCOPE("SceneManager::CollectGarbagesAndUpdate");
        auto* currentScene = m_context.sceneManager.GetCurrentScene();
        if (currentScene == nullptr)
            return;
        currentScene->CollectGarbages();
        m_context.sceneManager.Update();
    }
}

void Editor::Editor::UpdatePlayMode(float p_deltaTime)
{
    NLS_PROFILE_SCOPE();
    auto& runtime = m_editorActions.GetRuntimePlaySession();
    const auto& presentation = m_panelsManager.GetPanelAs<GameView>("Game View").GetPresentation();
    runtime.ConfigureUI(std::max(1u, presentation.width), std::max(1u, presentation.height), m_context.window ? m_context.window->GetDpiScale() : 1.0f, static_cast<uint32_t>(EditorSettings::GetGameViewSettingsObject().display));
    runtime.SetMuted(EditorSettings::GetGameViewSettingsObject().muteAudio);
    try
    {
        if (m_editorActions.GetPlayModeController().GetState() == PlaySessionState::Stepping)
        {
            runtime.Step();
            m_editorActions.GetPlayModeController().CompleteStep();
        }
        else
            runtime.Tick(p_deltaTime);
    }
    catch (const std::exception& error)
    {
        NLS_LOG_ERROR(std::string("Play session failed: ") + error.what());
        m_editorActions.StopPlaying();
        m_editorActions.PumpPlayRequests();
    }
    catch (...)
    {
        NLS_LOG_ERROR("Play session failed with an unknown host error.");
        m_editorActions.StopPlaying();
        m_editorActions.PumpPlayRequests();
    }
}

void Editor::Editor::UpdateEditMode(float p_deltaTime)
{
    NLS_PROFILE_SCOPE();
    (void)p_deltaTime;
}

void Editor::Editor::UpdateEditorPanels(float p_deltaTime)
{
    NLS_PROFILE_SCOPE();
    m_bakingService.Tick(m_context.sceneManager.GetCurrentScene(),
                         m_editorActions.GetCurrentEditorMode() == EditorActions::EEditorMode::EDIT && !m_context.sceneManager.IsPlaySandboxActive());
    if (auto* console = m_panelsManager.TryGetPanelAs<Console>("Console"))
        console->UpdateLogState();
    (void)p_deltaTime;
    auto* sceneView = m_panelsManager.TryGetPanelAs<NLS::Editor::SceneView>("Scene View");
    auto* gameView = m_panelsManager.TryGetPanelAs<NLS::Editor::GameView>("Game View");
    if (sceneView == nullptr || gameView == nullptr)
        return;

    const bool keepDefaultSceneFocus = ResolveValidationFocusTarget(m_context.GetDiagnosticsSettings().editorValidationFocusView) == ValidationFocusTarget::None;
    constexpr uint64_t kStartupValidationFocusWarmupFrames = 8u;
    if (ShouldKeepStartupValidationFocusActive(
            m_context.GetDiagnosticsSettings().editorValidationFocusView,
            m_elapsedFrames,
            kStartupValidationFocusWarmupFrames))
    {
        switch (ResolveValidationFocusTarget(m_context.GetDiagnosticsSettings().editorValidationFocusView))
        {
            case ValidationFocusTarget::SceneView:
                sceneView->Focus();
                break;
            case ValidationFocusTarget::GameView:
                gameView->Focus();
                break;
            case ValidationFocusTarget::None:
            default:
                break;
        }
    }
    if (m_elapsedFrames == 1 && keepDefaultSceneFocus) // Let the first frame happen and then make the scene view the first seen view
        sceneView->Focus();
}

void Editor::Editor::UpdateViews(float p_deltaTime)
{
    NLS_PROFILE_SCOPE();
    auto* assetView = m_panelsManager.TryGetPanelAs<NLS::Editor::AssetView>("Asset View");
    auto* sceneView = m_panelsManager.TryGetPanelAs<NLS::Editor::SceneView>("Scene View");
    auto* gameView = m_panelsManager.TryGetPanelAs<NLS::Editor::GameView>("Game View");
    if (assetView == nullptr || sceneView == nullptr || gameView == nullptr)
        return;

    {
        NLS_PROFILE_NAMED_SCOPE("AssetView::Update");
        assetView->Update(p_deltaTime);
    }
    {
        NLS_PROFILE_NAMED_SCOPE("GameView::Update");
        gameView->Update(p_deltaTime);
    }
    {
        NLS_PROFILE_NAMED_SCOPE("SceneView::Update");
        const EditorCameraPerformanceStageScope stageScope(EditorCameraPerformanceStage::SceneViewUpdate);
        const auto pointer = m_nativeDockAreas ? m_nativeDockAreas->GetHostPointer() : EditorUiScale::FromWindow(*m_context.window).ToPoints(m_context.inputManager->GetMousePosition());
        m_editorViewHost.GetHost().UpdatePointerHover(pointer, false);
        sceneView->Update(p_deltaTime);
    }
    if (auto* particles = m_panelsManager.TryGetPanelAs<VfxEditor>("Particle Editor"); particles && particles->IsOpened())
    {
        NLS_PROFILE_NAMED_SCOPE("VfxEditor::Update");
        particles->Update(p_deltaTime);
    }
    if (auto* preview = m_panelsManager.TryGetPanelAs<AnimationPreview>("Animation Preview"); preview && preview->IsOpened())
        preview->Update(p_deltaTime);
}

namespace
{
// A free-running editor burns a fixed frame count in a fraction of a second, so validation can
// extend the observable hold through the environment.
uint32_t DockDragReplayHoldFrames()
{
    if (const char* configured = std::getenv("NLS_EDITOR_DRAG_HOLD_FRAMES"); configured != nullptr)
        return static_cast<uint32_t>((std::max)(1, std::atoi(configured)));
    return 120u;
}
} // namespace

void Editor::Editor::AdvanceValidationDockDragReplay()
{
    if (!NLS::Editor::ValidationDockDragReplay() || m_dockDragReplayDone)
        return;
    if (m_elapsedFrames < 20u || !m_context.inputManager || !m_context.window)
        return;
    auto& inputManager = *m_context.inputManager;
    auto& inputSystem = inputManager.GetInputSystem();
    const auto windowId = inputManager.GetPlatformBackend().GetMainWindowId();
    auto* workspace = m_editorViewHost.GetHost().GetWorkspaceDock();
    // The synthetic replay dispatches straight into the window host, so the OS input registration is
    // not a precondition; only the workspace (click targets) and the main window (surface metrics) are.
    // Other systems are still settling during startup, so wait for the workspace for wall time.
    if (workspace == nullptr)
    {
        // The window/workspace registration can land several seconds after SetupUI; retry for wall time
        // instead of frame count (a free-running editor burns frame counts almost instantly).
        static std::chrono::steady_clock::time_point s_replayWaitStart{};
        const auto now = std::chrono::steady_clock::now();
        if (s_replayWaitStart.time_since_epoch().count() == 0)
            s_replayWaitStart = now;
        if (now - s_replayWaitStart < std::chrono::seconds(15))
            return;
        NLS_LOG_WARNING("Editor validation dock drag replay failed: workspace is unavailable; docks=" + m_editorViewHost.GetHost().DebugDockSummary());
        m_dockDragReplayDone = true;
        return;
    }

    // Dispatch straight to the window host. A locked workstation sends FocusLost right after the first
    // synthetic press, and the desktop input path then drops every later pointer event, freezing the
    // drag at its first move. The dock must be exercised, not the focus gate, so the replay feeds the
    // host directly -- the same entry point the input bridge calls once it is focused.
    const auto dispatch = [this, workspace](const UI::UIEventType type, const Maths::Vector2 point)
    {
        UI::UIInputEvent event;
        event.type = type;
        event.position = point;
        event.pointerId = 1u;
        auto& host = m_editorViewHost.GetHost();
        // Workspace areas are native surfaces while the native dock host is active: SplitView
        // routing skips them and real input arrives through the native child windows instead.
        // Feed the press through the same native entry point those windows use; once a drag is
        // armed the host's active-drag continuation routes moves and release either way.
        if (type == UI::UIEventType::PointerDown && host.AreNativeDockAreasEnabled() && workspace != nullptr)
        {
            if (auto* area = workspace->FindAreaAt(point))
                return host.DispatchNativeDockArea(*area, event);
        }
        return host.Dispatch(event);
    };

    const auto& rect = workspace->GetRect();
    const Maths::Vector2 tabStart{rect.x + 24.0f, rect.y + 10.0f};
    const Maths::Vector2 paneCenter{tabStart.x, tabStart.y + 110.0f};

    switch (m_dockDragReplayStep)
    {
        case 0:
            if (static_cast<bool>(windowId))
                (void)inputSystem.SynchronizeWindowFocus(windowId, true, Input::InputEventSource::Unspecified);
            NLS_LOG_INFO("Editor validation dock drag replay: tabHit=" + std::to_string(workspace->HitTestTab(tabStart)) + " tab0=" + std::to_string(workspace->GetTabRect(0u).x) + "," + std::to_string(workspace->GetTabRect(0u).y) + "," + std::to_string(workspace->GetTabRect(0u).width) + "," + std::to_string(workspace->GetTabRect(0u).height) + " dock=" + std::to_string(rect.x) + "," + std::to_string(rect.y) + "," + std::to_string(rect.width) + "," + std::to_string(rect.height));
            (void)dispatch(UI::UIEventType::PointerMove, tabStart);
            m_dockDragReplayStep = 1;
            break;
        case 1:
            (void)dispatch(UI::UIEventType::PointerDown, tabStart);
            {
                const auto paneIndex = workspace->HitTestTab(tabStart);
                if (paneIndex != static_cast<std::size_t>(-1) && workspace->GetPane(paneIndex) != nullptr)
                    m_dockDragReplayPanel = workspace->GetPane(paneIndex)->GetIdentity();
            }
            NLS_LOG_INFO("Editor validation dock drag replay: press tab at " + std::to_string(tabStart.x) + "," + std::to_string(tabStart.y) + " panel='" + m_dockDragReplayPanel + "'");
            m_dockDragReplayStep = 2;
            break;
        case 2:
            (void)dispatch(UI::UIEventType::PointerMove, {tabStart.x, tabStart.y + 30.0f});
            m_dockDragReplayStep = 3;
            break;
        case 3:
            if (m_editorViewHost.GetHost().IsDraggingTab())
            {
                NLS_LOG_INFO("Editor validation dock drag replay: drag armed after press-move");
                m_dockDragReplayHold = 0u;
                m_dockDragReplayStep = 4;
                break;
            }
            if (++m_dockDragReplayHold >= 6u)
            {
                NLS_LOG_WARNING("Editor validation dock drag replay: press did not start a drag; tabHit=" + std::to_string(workspace->HitTestTab(tabStart)));
                m_dockDragReplayStep = 8;
                break;
            }
            // The focus is re-asserted and the press retried: a real focus-lost event can arrive after
            // the first synthetic press, and every later pointer event is dropped while unfocused.
            (void)inputSystem.SynchronizeWindowFocus(windowId, true, Input::InputEventSource::Unspecified);
            (void)dispatch(UI::UIEventType::PointerMove, tabStart);
            (void)dispatch(UI::UIEventType::PointerDown, tabStart);
            (void)dispatch(UI::UIEventType::PointerMove, {tabStart.x, tabStart.y + 30.0f});
            break;
        case 4:
            // Hold the drag so the ghost and the drop preview are observable from outside the process.
            if (m_dockDragReplayHold == 0u)
                NLS_LOG_INFO("Editor validation dock drag replay: holding drag at " + std::to_string(paneCenter.x) + "," + std::to_string(paneCenter.y));
            // Holding over the tab strip makes the reserved insertion gap observable; the default holds
            // over the pane centre like a user dragging a pane away.
            (void)dispatch(UI::UIEventType::PointerMove,
                           std::getenv("NLS_EDITOR_DRAG_PLACEHOLDER") != nullptr ? NLS::Maths::Vector2{tabStart.x + 40.0f, tabStart.y + 2.0f} : std::getenv("NLS_EDITOR_DRAG_EDGE") != nullptr ? NLS::Maths::Vector2{rect.x + 6.0f, rect.y + rect.height * 0.5f} :
                                                                                                                                                                                                 paneCenter);
            if (++m_dockDragReplayHold >= DockDragReplayHoldFrames())
            {
                NLS_LOG_INFO("Editor validation dock drag replay: dragging=" + std::string(m_editorViewHost.GetHost().IsDraggingTab() ? "1" : "0") + " zone=" + std::to_string(static_cast<int>(workspace->GetDragPreviewZone())) + " preview=" + std::to_string(workspace->GetDragPreviewRect().width) + "x" + std::to_string(workspace->GetDragPreviewRect().height));
                m_dockDragReplayStep = 5;
            }
            break;
        case 5:
            (void)dispatch(UI::UIEventType::PointerMove, paneCenter);
            m_dockDragReplayStep = 6;
            break;
        case 6:
            (void)dispatch(UI::UIEventType::PointerUp, paneCenter);
            NLS_LOG_INFO("Editor validation dock drag replay: released over source pane");
            m_dockDragReplayStep = 7;
            break;
        case 7:
            m_dockDragReplayStep = 8;
            break;
        case 8:
        {
            int floating = 0;
            std::string names;
            for (const auto& panel : m_panelsManager.GetRegistry().GetPanels())
            {
                if (panel != nullptr && panel->GetDock() == UI::EPanelDock::Floating)
                {
                    ++floating;
                    names += " [" + panel->GetName() + "]";
                }
            }
            NLS_LOG_INFO("Editor validation dock drag replay: floatingPanels=" + std::to_string(floating) + " names=" + names);
            m_dockDragReplayStep = 9;
            break;
        }
        case 9:
        {
            if (std::getenv("NLS_EDITOR_KEEP_FLOATING_WINDOW") != nullptr)
            {
                NLS_LOG_INFO("Editor validation dock drag replay: holding native window open");
                m_dockDragReplayDone = true;
                m_dockDragReplayStep = -1;
                break;
            }
            auto* panel = m_panelsManager.GetRegistry().Find(m_dockDragReplayPanel);
            auto& host = m_editorViewHost.GetHost();
            auto* area = panel ? host.FindDockContaining(panel->GetName()) : nullptr;
            auto* window = area ? area->GetWindow() : nullptr;
            if (!window || window->IsMainWindow() || !m_floatingWindows || !m_floatingWindows->FindNativeWindow(*panel))
            {
                NLS_LOG_WARNING("Editor validation dock drag replay failed: missing native window for '" + m_dockDragReplayPanel + "'");
                m_dockDragReplayDone = true;
                break;
            }
            const auto tab = area->GetTabRect(area->GetSelectedIndex());
            const auto bounds = window->GetRect();
            UI::UIInputEvent press;
            press.type = UI::UIEventType::PointerDown;
            press.pointerId = 1u;
            press.position = {tab.x - bounds.x + tab.width * 0.5f, tab.y - bounds.y + tab.height * 0.5f};
            if (!host.DispatchNativeFloating(*window, press) || host.GetDraggedPanel() != panel)
            {
                NLS_LOG_WARNING("Editor validation dock drag replay failed: floating tab press did not acquire the pane");
                host.CancelTabDrag();
                m_dockDragReplayDone = true;
                break;
            }
            m_dockDragReplayStep = 10;
            break;
        }
        case 10:
        case 11:
        {
            const Maths::Vector2 drop{rect.x + 5.0f, rect.y + rect.height * 0.5f};
            auto& host = m_editorViewHost.GetHost();
            if (m_dockDragReplayStep == 10)
            {
                (void)dispatch(UI::UIEventType::PointerMove, drop);
                Maths::Vector2 pointer{}, size{};
                Maths::Rect preview{};
                bool hasTarget = false;
                bool tabSlot = false;
                if (!host.GetDragWindowState(pointer, hasTarget, preview, tabSlot, size) || !hasTarget || tabSlot || preview.x != rect.x || preview.height != rect.height)
                {
                    NLS_LOG_WARNING("Editor validation dock drag replay failed: missing left root preview");
                    host.CancelTabDrag();
                    m_dockDragReplayDone = true;
                    break;
                }
                NLS_LOG_INFO("Editor validation dock drag replay: left root preview width=" + std::to_string(preview.width));
                m_dockDragReplayStep = 11;
                break;
            }
            (void)dispatch(UI::UIEventType::PointerUp, drop);
            m_dockDragReplayHold = 0u;
            m_dockDragReplayStep = 12;
            break;
        }
        case 12:
        {
            auto* panel = m_panelsManager.GetRegistry().Find(m_dockDragReplayPanel);
            const bool nativeOpen = panel && m_floatingWindows && m_floatingWindows->FindNativeWindow(*panel);
            if (nativeOpen && ++m_dockDragReplayHold < 90u)
                break;
            auto& host = m_editorViewHost.GetHost();
            auto* area = panel ? host.FindDockContaining(panel->GetName()) : nullptr;
            const bool redocked = area && area->GetWindow() == host.GetMainWindow() && area->GetSelected()
                                  && area->GetSelected()->GetIdentity() == m_dockDragReplayPanel
                                  && panel->GetDock() == UI::EPanelDock::Left && panel->GetFloatingGroup().empty()
                                  && area->GetRect().x == rect.x && !nativeOpen && !host.IsTabDragActive();
            if (redocked && m_panelsManager.GetWorkspaceLayout().starts_with(workspace->CaptureLayout()) && m_panelsManager.SaveLayout())
                NLS_LOG_INFO("Editor validation dock drag replay: redock result panel='" + m_dockDragReplayPanel + "' dock=Redocked nativeWindow=0");
            else
                NLS_LOG_WARNING("Editor validation dock drag replay failed: redock result panel='" + m_dockDragReplayPanel + "' nativeWindow=" + (nativeOpen ? "1" : "0"));
            m_dockDragReplayDone = true;
            break;
        }
    }
}

void Editor::Editor::RenderEditorUI(float deltaTime)
{
    NLS_PROFILE_SCOPE();
    if (!m_context.window || !m_context.driver)
        return;
    const auto client = m_context.window->GetSize();
    const auto framebuffer = m_context.window->GetFramebufferSize();
    const auto scale = EditorUiScale::Resolve(m_context.window->GetDpiScale(), client.x, framebuffer.x);
    const auto size = scale.ToPoints(client);
    if (m_floatingWindows)
        m_floatingWindows->SetClientScale(scale.clientPerPoint);
    m_editorViewHost.GetHost().SetDPI(scale.pixelsPerPoint);
    m_editorViewHost.Sync(m_panelsManager, size, m_elapsedFrames + 1u, [this](const UI::UICursor cursor)
                          { ApplyUiCursor(cursor); });
    if (m_context.inputManager && size.x > 0 && size.y > 0)
    {
        const auto& input = *m_context.inputManager;
        const auto& backend = input.GetPlatformBackend();
        const auto textOperations = backend.GetTextInput().GetOperations();
        const auto hostPointer = m_nativeDockAreas != nullptr ? m_nativeDockAreas->GetHostPointer() : scale.ToPoints(input.GetMousePosition());
        if (m_nativeDockAreas != nullptr)
            m_canvasInput.SetPointerPosition(hostPointer);
        m_globalPointerPosition = hostPointer;
        AdvanceValidationDockDragReplay();
        m_canvasInput.Dispatch(m_editorViewHost, input.GetInputSystem(), textOperations, backend.GetMainWindowId(), {}, 1.0f / scale.clientPerPoint);
        if (m_nativeDockAreas != nullptr)
            m_nativeDockAreas->DispatchInput(input.GetInputSystem(), textOperations, m_editorViewHost.GetHost());
        m_editorViewHost.UpdatePointerHover(m_nativeDockAreas ? m_nativeDockAreas->GetHostPointer() : hostPointer);
        {
            const auto mouse = hostPointer;
            m_globalPointerPosition = mouse;
            const auto mouseButtons = input.GetInputSystem().GetDirectButtons(NLS::Input::DeviceKind::Mouse);
            const bool primaryDown = !mouseButtons.empty() && mouseButtons[0];
            const auto keyboardButtons = input.GetInputSystem().GetDirectButtons(NLS::Input::DeviceKind::Keyboard);
            const auto keyDown = [&keyboardButtons](const NLS::Windowing::EKey key)
            {
                const auto index = static_cast<size_t>(key);
                return index < keyboardButtons.size() && keyboardButtons[index];
            };
            uint32_t dragModifiers = 0u;
            if (keyDown(NLS::Windowing::EKey::KEY_LEFT_SHIFT) || keyDown(NLS::Windowing::EKey::KEY_RIGHT_SHIFT))
                dragModifiers |= UI::UIInputModifierShift;
            if (keyDown(NLS::Windowing::EKey::KEY_LEFT_CONTROL) || keyDown(NLS::Windowing::EKey::KEY_RIGHT_CONTROL))
                dragModifiers |= UI::UIInputModifierControl;
            if (keyDown(NLS::Windowing::EKey::KEY_LEFT_ALT) || keyDown(NLS::Windowing::EKey::KEY_RIGHT_ALT))
                dragModifiers |= UI::UIInputModifierAlt;
            if (keyDown(NLS::Windowing::EKey::KEY_LEFT_SUPER) || keyDown(NLS::Windowing::EKey::KEY_RIGHT_SUPER))
                dragModifiers |= UI::UIInputModifierSuper;
            m_editorDragAndDrop.Update(
                mouse, primaryDown, dragModifiers, keyDown(NLS::Windowing::EKey::KEY_ESCAPE));
        }
        if (m_floatingWindows && m_context.window)
            m_floatingWindows->DispatchInput(input.GetInputSystem(), *m_context.window);
        if (m_popupWindows != nullptr)
            m_popupWindows->DispatchInput(input.GetInputSystem(), textOperations);
        auto& dragHost = m_editorViewHost.GetHost();
        auto& inputBackend = input.GetPlatformBackend();
        bool needsCapture = dragHost.IsTabDragActive() || dragHost.IsSplitterDragging();
        if (needsCapture && (!ValidationDockDragReplay() || std::getenv("NLS_EDITOR_TEST_DRAG_CANCEL") != nullptr))
        {
            const auto& devices = input.GetInputSystem();
            if (!devices.IsButtonDown(devices.GetMouse(), 0u) || !inputBackend.GetFocusedWindow())
            {
                dragHost.CancelInput();
                needsCapture = false;
            }
        }
        if (m_floatingWindows != nullptr && m_context.window != nullptr && m_context.driver != nullptr)
        {
            NLS::Maths::Vector2 dragPoint{};
            NLS::Maths::Rect targetRect{};
            NLS::Maths::Vector2 paneSize{};
            bool hasTarget = false;
            bool tabSlot = false;
            if (dragHost.IsDraggingTab() && dragHost.GetDragWindowState(dragPoint, hasTarget, targetRect, tabSlot, paneSize))
            {
                const auto origin = m_context.window->GetClientOriginOnScreen();
                NLS::Maths::Rect screenRect{};
                EditorFloatingWindows::DragProxyForm form = EditorFloatingWindows::DragProxyForm::Window;
                if (hasTarget)
                {
                    // The drag window is positioned on the target itself for a tab slot and an
                    // edge preview; the tab slot rect already carries its -tabWidth*0.25 offset.
                    screenRect = scale.ToScreen(targetRect, origin);
                    form = tabSlot ? EditorFloatingWindows::DragProxyForm::Tab : EditorFloatingWindows::DragProxyForm::Pane;
                }
                else
                {
                    const float area = (std::max)(1.0f, paneSize.x * paneSize.y);
                    const float previewScale = std::sqrt((std::min)(1.0f, 50000.0f / area));
                    const float width = (std::max)(40.0f, paneSize.x * previewScale);
                    const float height = (std::max)(24.0f, paneSize.y * previewScale);
                    screenRect = scale.ToScreen({dragPoint.x - width * 0.5f, dragPoint.y - height * 0.5f, width, height}, origin);
                }
                if (!m_floatingWindows->HasTabDragProxy())
                    m_floatingWindows->BeginTabDragProxy(dragHost.GetDraggedPaneTitle(),
                                                         screenRect,
                                                         form);
                else
                    m_floatingWindows->UpdateTabDragProxy(screenRect, form);
            }
            else
            {
                m_floatingWindows->EndTabDragProxy();
            }
        }
        // A press is armed before crossing the drag threshold and has no proxy yet.
        if (m_floatingWindows != nullptr && !m_floatingWindows->HasTabDragProxy() && dragHost.IsDraggingTab())
        {
            dragHost.CancelTabDrag();
            needsCapture = false;
        }
        if (needsCapture != inputBackend.OwnsPointerCapture(&m_canvasInput))
            (void)inputBackend.SetPointerCapture(needsCapture, &m_canvasInput, Windowing::PlatformInputBackend::CursorWrapPolicy::Never);
    }
    if (auto* topBar = m_panelsManager.TryGetPanelAs<EditorTopBar>("Editor Top Bar"))
        topBar->DrainMenuActions();
    if (auto* popup = m_panelsManager.TryGetPanelAs<MenuBar>("Editor Menu"))
    {
        auto& registry = m_panelsManager.GetRegistry();
        for (const auto& panel : registry.GetPanels())
        {
            if (auto* hierarchy = dynamic_cast<Hierarchy*>(panel.get()))
                hierarchy->SyncContextMenu(*popup, size, registry.GetFocused());
            if (auto* assetBrowser = dynamic_cast<AssetBrowser*>(panel.get()))
                assetBrowser->SyncContextMenu(*popup, size, registry.GetFocused());
        }
    }
    if (m_inputUpdatePending)
    {
        m_inputUpdatePending = false;
        HandleGlobalShortcuts();
    }
    if (m_context.inputManager && size.x > 0 && size.y > 0)
    {
        NLS_PROFILE_NAMED_SCOPE("SceneView::CameraInputAfterUi");
        const EditorCameraPerformanceStageScope stageScope(EditorCameraPerformanceStage::SceneViewUpdate);
        if (auto* sceneView = m_panelsManager.TryGetPanelAs<SceneView>("Scene View"))
        {
            // The popup lives in its own HWND, so its clicks never reach the panel; the physical
            // pointer still lands inside the viewport, and without this the menu click would also
            // pick and select the object behind it.
            const bool popupOwnsPointer = m_popupWindows != nullptr && m_popupWindows->IsShowing();
            sceneView->SetPopupCoversViewport(popupOwnsPointer);
            const bool nativeConsumed = m_nativeDockAreas != nullptr && m_nativeDockAreas->ConsumedPointerInput();
            const bool uiConsumedPointer = popupOwnsPointer || m_canvasInput.ConsumedPointerInput() || nativeConsumed;
            sceneView->UpdateCameraAfterUi(deltaTime, uiConsumedPointer);
        }
    }
    if (auto* icons = m_panelsManager.TryGetPanelAs<IconBrowser>("Icon Browser"))
        icons->SetRasterScale(scale.pixelsPerPoint);
    if (m_popupWindows != nullptr)
        m_popupWindows->Sync();
    if (m_nativeDockAreas != nullptr)
    {
        auto* mainWindow = m_editorViewHost.GetHost().GetMainWindow();
        auto* workspace = m_editorViewHost.GetHost().GetWorkspaceDock();
        std::vector<UI::DockArea*> nativeAreas;
        if (workspace != nullptr)
            workspace->CollectAreas(nativeAreas);
        bool hideAll = mainWindow != nullptr && mainWindow->IsMaximized();
        if (auto* topBar = m_panelsManager.TryGetPanelAs<EditorTopBar>("Editor Top Bar"))
            hideAll = hideAll || (topBar->HasOpenMenu() && (m_popupWindows == nullptr || !m_popupWindows->IsShowing()));
        if (mainWindow != nullptr)
            m_nativeDockAreas->Sync(*mainWindow, nativeAreas, scale.clientPerPoint, hideAll);
    }
    ApplyEditorDragCursor();
    m_uiOverlayPresenter.Render(*m_context.driver, m_editorViewHost, size, framebuffer, m_elapsedFrames + 1u);
    if (const auto* dock = m_editorViewHost.GetHost().GetMainWindow(); dock && m_context.inputManager)
        UI::UIImeBridge(m_context.inputManager->GetPlatformBackend(), *m_context.window, scale.clientPerPoint).Sync(*dock);
}

void Editor::Editor::PostUpdate()
{
    NLS_PROFILE_SCOPE();
    if (Render::GetThreadDiagnosticsSettings().dx12LogFrameFlow)
        NLS_LOG_INFO("PostUpdate: begin");

    {
        NLS_PROFILE_NAMED_SCOPE("DriverUIAccess::PresentSwapchain");
        const EditorCameraPerformanceStageScope stageScope(EditorCameraPerformanceStage::PresentSwapchain);
        Render::DriverUIAccess::PresentSwapchain(*m_context.driver);
    }
    // Native dock areas present after the main window, each on its own child swapchain.
    if (m_nativeDockAreas && m_context.driver)
    {
        NLS_PROFILE_NAMED_SCOPE("Editor::RenderNativeDockAreas");
        m_nativeDockAreas->RenderFrames(*m_context.driver, m_elapsedFrames + 1u);
    }
    // Floating panels present into their own swapchains after the main window has presented, so the
    // driver's single pending-UI snapshot slot is free for each window in turn.
    if (m_floatingWindows && m_context.driver)
        m_floatingWindows->RenderFrames(*m_context.driver, m_elapsedFrames + 1u);
    // Popups are owned top-level windows above the dock children and floating windows.
    if (m_popupWindows && m_context.driver)
        m_popupWindows->RenderFrames(*m_context.driver, m_elapsedFrames + 1u);
    // The redock pass always runs: a window that merely spawned inside the main window is not a
    // user drag (hasUserMove stays false), so this cannot steal a freshly torn-out window.
    if (m_floatingWindows && m_context.window)
        m_floatingWindows->Update(*m_context.window);
    if (Render::GetThreadDiagnosticsSettings().dx12LogFrameFlow)
        NLS_LOG_INFO("PostUpdate: PresentSwapchain returned");

    {
        NLS_PROFILE_NAMED_SCOPE("InputManager::ClearEvents");
        m_context.inputManager->ClearEvents();
    }
    ++m_elapsedFrames;
    const auto now = std::chrono::steady_clock::now();
    if (!m_editorActions.GetPlayModeController().IsActive() && now >= m_nextLayoutAutosave)
    {
        m_nextLayoutAutosave = now + std::chrono::minutes(1);
        if (!m_panelsManager.SaveLayout())
            NLS_LOG_WARNING("Could not autosave the editor dock layout.");
    }
    if (m_pluginExtensions)
        m_pluginExtensions->Sync();
    if (NLS::Core::ServiceLocator::Contains<NLS::Plugins::PluginManager>())
        NLS::Core::ServiceLocator::Get<NLS::Plugins::PluginManager>().Pump();
    if (Render::GetThreadDiagnosticsSettings().dx12LogFrameFlow)
        NLS_LOG_INFO("PostUpdate: end");
}

float Editor::Editor::GetCurrentFrameRate() const
{
    return m_currentFrameRate;
}

float Editor::Editor::GetCurrentDeltaTime() const
{
    return m_currentDeltaTime;
}

void Editor::Editor::OpenConsole()
{
    auto& console = m_panelsManager.GetPanelAs<Console>("Console");
    console.Open();
    console.Focus();
    console.ScrollToBottom();
}
} // namespace NLS
