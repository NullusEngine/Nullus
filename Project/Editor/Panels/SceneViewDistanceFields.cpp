#include "Panels/SceneView.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include "Assets/AssetMeta.h"
#include "Assets/AssetImporterFacade.h"
#include "Assets/DistanceFieldSceneBuild.h"
#include "Project/Editor/Assets/DistanceFieldBuildService.h"
#include "Debug/Logger.h"
#include <UI/Controls/Label.h>
#include <UI/Controls/Shape.h>
#include <Rendering/RHI/Core/RHIDevice.h>
#include "Assets/AssetDatabase.h"
#include "Rendering/Assets/DistanceFieldBuilder.h"
#include "Rendering/Context/DriverAccess.h"

namespace NLS::Editor
{
bool SceneView::BuildSceneDistanceFields(bool forceRebuild, uint32_t mipMask)
{
    if (!GetScene()) return false;
    const auto databaseRoots = NLS::Editor::MakeEditorAssetRoots(std::vector<std::filesystem::path>{EDITOR_CONTEXT(projectPath), EDITOR_CONTEXT(engineAssetsPath)});
    const auto paths = CollectSceneDistanceFieldModelAssets(*GetScene(), databaseRoots);
    m_distanceFieldBuildAssets.clear();
    for (const auto& path : paths)
    {
        const auto source = std::filesystem::path(EDITOR_CONTEXT(projectPath)) / path;
        const auto meta = NLS::Core::AssetMeta::Load(source.string() + ".meta");
        if (!meta || !Render::ReadDistanceFieldBuildSettings(
                meta->settings, EDITOR_CONTEXT(projectPath)).Enabled()) continue;
        DistanceFieldBuildRequest request;
        request.projectRoot=EDITOR_CONTEXT(projectPath);request.assetPath=path;
        request.forceRebuild=forceRebuild;request.mipMask=mipMask;
        if (const auto manifest = NLS::Editor::AssetDatabase::GetArtifactManifestForAssetPath(path, databaseRoots))
            request.sourceIdentityHint=Render::DistanceFieldSourceManifestIdentity(*manifest);
        if (DistanceFieldBuildService::Queue(std::move(request)))
            m_distanceFieldBuildAssets.push_back(path);
    }
    m_distanceFieldBuildMessage = m_distanceFieldBuildAssets.empty()
        ? "No enabled source models found. Enable generation in project or model import settings."
        : "Queued " + std::to_string(m_distanceFieldBuildAssets.size()) + " distance field build(s). See Background Tasks for progress and errors.";
    ++m_distanceFieldDebugRevision;
    InvalidateStaticFrameCache();
    return !m_distanceFieldBuildAssets.empty();
}

void SceneView::AppendDistanceFieldStatus(UI::UIElement& root, Maths::Rect viewport)
{
    if (m_distanceFieldDebug.visualization == Render::DistanceFieldVisualization::Off || !HasViewportImageBounds() || !m_renderer)
        return;
    const auto stats = m_renderer->GetDistanceFieldStats();
    const auto device = Render::DriverRendererAccess::GetExplicitDevice(*EDITOR_CONTEXT(driver));
    std::string message;
    if (!device || !device->GetCapabilities().SupportsFeature(Render::RHIDeviceFeature::DistanceFields))
        message = "Distance fields require the Windows DX12 renderer.";
    else if (std::any_of(m_distanceFieldBuildAssets.begin(), m_distanceFieldBuildAssets.end(), [&](const auto& path) {
        return DistanceFieldBuildService::IsBuilding(EDITOR_CONTEXT(projectPath), path);
    }))
        message = "Building mesh distance fields. See Background Tasks for progress.";
    else if (!stats.diagnostic.empty()) message = stats.diagnostic;
    else if (stats.pendingLoads || Render::DistanceFieldSystem::HasPendingWork()) message = "Loading mesh distance fields...";
    else if (!stats.objects)
        message = "No mesh distance fields. Enable generation, then use Options > Build Fields.";
    else message = "Distance fields: " + std::to_string(stats.objects) + " objects, " +
        std::to_string(stats.residentPages) + " resident pages";

    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.positionType = UI::UIPositionType::Absolute;
    const auto imageMin = GetCurrentViewportImageMin() - Maths::Vector2{m_viewportWindowRect.x, m_viewportWindowRect.y};
    const auto imageSize = GetCurrentViewportImageMax() - GetCurrentViewportImageMin();
    const bool showSteps = m_distanceFieldDebug.channel == Render::DistanceFieldDebugChannel::Steps && imageSize.x > 150;
    const float statusHeight = showSteps ? 86.0f : 42.0f;
    layout.offsetMin = {viewport.x + imageMin.x + 12, viewport.y + imageMin.y + (std::max)(0.0f, imageSize.y - statusHeight - 12)};
    layout.size = {(std::max)(0.0f, imageSize.x - 24), 42};
    layout.clipChildren = true;
    auto status = std::make_unique<UI::Label>("distance-field-status");
    status->SetText(std::move(message));
    status->SetLayout(layout);
    status->SetInteractive(false);
    root.AddChild(std::move(status));
    if (showSteps)
    {
        auto legend = std::make_unique<UI::Label>("distance-field-steps");
        legend->SetText("Trace steps: 1 to " + std::to_string(m_distanceFieldDebug.traceStepsMax));
        layout.offsetMin.y += 44;
        legend->SetLayout(layout);
        legend->SetInteractive(false);
        root.AddChild(std::move(legend));
    }
}
}
