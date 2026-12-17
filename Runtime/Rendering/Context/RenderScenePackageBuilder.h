#pragma once
#include "UI/Rendering/UiDrawDataSnapshot.h"

#include "Rendering/Context/RenderScenePackage.h"

namespace NLS::Render
{
    enum class RenderScenePackageBuildMode : uint8_t
    {
        BuildDefaultPassInputs = 0,
        SkipDefaultPassInputs
    };

    NLS_RENDER_API RenderScenePackage BuildRenderFramePackage(const RenderFramePacket& packet);

    NLS_RENDER_API uint64_t CountVisibleUiDrawCommands(const NLS::UI::UiDrawDataSnapshot& snapshot);

    NLS_RENDER_API RenderScenePackage BuildRenderScenePackage(
        const RenderFramePacket& packet,
        const RenderSceneBuildData& scene,
        RenderScenePackageBuildMode buildMode = RenderScenePackageBuildMode::BuildDefaultPassInputs);

    NLS_RENDER_API RenderScenePackage BuildRenderScenePackage(
        const RenderFramePacket& packet,
        RenderSceneBuildData&& scene,
        RenderScenePackageBuildMode buildMode = RenderScenePackageBuildMode::BuildDefaultPassInputs);

    NLS_RENDER_API bool AttachUiOverlaySnapshotToRenderScenePackage(
        RenderScenePackage& package,
        std::shared_ptr<const NLS::UI::UiDrawDataSnapshot> snapshot);
}
