#include "Rendering/Context/RenderScenePackageBuilder.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "Rendering/UI/RHIUiOverlayRenderer.h"
#include "UI/Rendering/UIRenderCommandList.h"

namespace NLS::Render
{
    namespace
    {
        const char* ToPassDebugName(const RenderPassCommandKind kind)
        {
            switch (kind)
            {
            case RenderPassCommandKind::Opaque: return "ThreadedOpaquePass";
            case RenderPassCommandKind::Decal: return "ThreadedDecalPass";
            case RenderPassCommandKind::Transparent: return "ThreadedTransparentPass";
            case RenderPassCommandKind::Skybox: return "ThreadedSkyboxPass";
            case RenderPassCommandKind::Helper: return "ThreadedHelperPass";
            case RenderPassCommandKind::GBuffer: return "ThreadedGBufferPass";
            case RenderPassCommandKind::Lighting: return "ThreadedLightingPass";
            case RenderPassCommandKind::Compute: return "ThreadedComputePass";
            case RenderPassCommandKind::UIOverlay: return kUIOverlayRenderPassDebugName;
            case RenderPassCommandKind::UIEffect: return kUIEffectRenderPassDebugName;
            default: return "ThreadedUnknownPass";
            }
        }

        void AppendPassCommandInput(
            RenderScenePackage& package,
            const RenderPassCommandKind kind,
            const uint64_t drawCount,
            size_t& nextRecordedDrawCommandIndex)
        {
            if (drawCount == 0u)
                return;

            RenderPassCommandInput input;
            input.kind = kind;
            input.drawCount = drawCount;
            input.requiresFrameData = true;
            input.requiresObjectData = drawCount > 0u;
            input.requiresLightingData = kind == RenderPassCommandKind::Lighting;
            input.targetsSwapchain = package.targetsSwapchain;
            input.renderWidth = package.renderWidth;
            input.renderHeight = package.renderHeight;
            input.debugName = ToPassDebugName(kind);
            input.clearColor = kind == RenderPassCommandKind::Opaque && package.clearColorBuffer;
            input.clearColorValue = package.clearColorValue;
            input.clearDepth = kind == RenderPassCommandKind::Opaque && package.clearDepthBuffer;
            input.clearStencil = kind == RenderPassCommandKind::Opaque && package.clearStencilBuffer;
            input.usesColorAttachment = true;
            input.usesDepthStencilAttachment = kind != RenderPassCommandKind::Compute;
            input.writesDepthStencilAttachment =
                kind == RenderPassCommandKind::Opaque ||
                kind == RenderPassCommandKind::Skybox ||
                input.clearDepth ||
                input.clearStencil;

            if (!package.recordedDrawCommands.empty() &&
                nextRecordedDrawCommandIndex < package.recordedDrawCommands.size())
            {
                const auto availableDrawCount = package.recordedDrawCommands.size() - nextRecordedDrawCommandIndex;
                const auto copiedDrawCount = std::min<size_t>(static_cast<size_t>(drawCount), availableDrawCount);
                input.recordedDrawCommands.insert(
                    input.recordedDrawCommands.end(),
                    package.recordedDrawCommands.begin() + static_cast<std::ptrdiff_t>(nextRecordedDrawCommandIndex),
                    package.recordedDrawCommands.begin() + static_cast<std::ptrdiff_t>(nextRecordedDrawCommandIndex + copiedDrawCount));
                nextRecordedDrawCommandIndex += copiedDrawCount;
            }

            package.passCommandInputs.push_back(std::move(input));
        }

        void RefreshParallelCommandWorkUnits(RenderScenePackage& package)
        {
            package.parallelCommandWorkUnits.clear();
            package.workUnitDependencyEdges.clear();
            package.parallelDrawCommandBatches.clear();
            package.parallelCommandWorkUnits.reserve(package.passCommandInputs.size());
            for (size_t index = 0; index < package.passCommandInputs.size(); ++index)
            {
                auto workUnits = BuildRecordedDrawCommandWorkUnitsForPass(
                    package.passCommandInputs[index],
                    static_cast<uint64_t>(index),
                    static_cast<uint64_t>(package.parallelCommandWorkUnits.size()));
            package.parallelCommandWorkUnits.insert(
                package.parallelCommandWorkUnits.end(),
                std::make_move_iterator(workUnits.begin()),
                std::make_move_iterator(workUnits.end()));
            }
            package.parallelCommandWorkUnitCount = static_cast<uint64_t>(package.parallelCommandWorkUnits.size());
            package.containsParallelCommandWorkUnits = !package.parallelCommandWorkUnits.empty();
            package.parallelDrawCommandBatches = BuildParallelDrawCommandBatchMetadata(package.parallelCommandWorkUnits);
        }

        TextureResourceAccess MakeSwapchainOverlayRenderTargetAccess()
        {
            TextureResourceAccess access;
            access.mode = ResourceAccessMode::Write;
            access.state = ResourceState::RenderTarget;
            access.stages = PipelineStageMask::RenderTarget;
            access.access = AccessMask::ColorAttachmentWrite;
            access.subresourceRange = {};
            access.subresourceRange.mipLevelCount = 1u;
            access.subresourceRange.arrayLayerCount = 1u;
            return access;
        }

        TextureVisibilityTransition MakeSwapchainOverlayPresentTransition()
        {
            TextureVisibilityTransition transition;
            transition.subresourceRange = {};
            transition.subresourceRange.mipLevelCount = 1u;
            transition.subresourceRange.arrayLayerCount = 1u;
            transition.before = ResourceState::RenderTarget;
            transition.after = ResourceState::Present;
            transition.sourceStages = PipelineStageMask::RenderTarget;
            transition.destinationStages = PipelineStageMask::Present;
            transition.sourceAccess = AccessMask::ColorAttachmentWrite;
            transition.destinationAccess = AccessMask::Present;
            return transition;
        }

        TextureResourceAccess MakeSceneToUiOverlaySourceAccess(const RenderPassCommandInput& sourcePass)
        {
            const auto accessIt = std::find_if(
                sourcePass.textureResourceAccesses.begin(),
                sourcePass.textureResourceAccesses.end(),
                [](const TextureResourceAccess& access)
                {
                    return access.mode == ResourceAccessMode::Write &&
                        access.state == ResourceState::RenderTarget &&
                        access.stages == PipelineStageMask::RenderTarget &&
                        access.access == AccessMask::ColorAttachmentWrite;
                });

            return accessIt != sourcePass.textureResourceAccesses.end()
                ? *accessIt
                : MakeSwapchainOverlayRenderTargetAccess();
        }
    }

    uint64_t CountVisibleUiDrawCommands(const NLS::UI::UiDrawDataSnapshot& snapshot)
    {
        uint64_t drawCount = 0u;
        for (const auto& drawList : snapshot.drawLists)
        {
            for (const auto& command : drawList.commands)
            {
                if (command.elementCount != 0u &&
                    command.callbackKind != NLS::UI::UiDrawCallbackKind::Unsupported &&
                    !command.hasUnsupportedTextureId)
                {
                    ++drawCount;
                }
            }
        }
        return drawCount;
    }

    RenderScenePackage BuildRenderFramePackage(const RenderFramePacket& snapshot)
    {
        RenderScenePackage package;
        package.frameId = snapshot.frameId;
        package.targetsSwapchain = snapshot.targetsSwapchain;
        package.targetSwapchain = snapshot.targetSwapchain;
        package.clearColorValue = snapshot.clearColor;
        package.clearColorBuffer = snapshot.clearColorBuffer;
        package.clearDepthBuffer = snapshot.clearDepthBuffer;
        package.clearStencilBuffer = snapshot.clearStencilBuffer;
        package.renderWidth = snapshot.renderWidth;
        package.renderHeight = snapshot.renderHeight;
        package.postSubmitTextureReadbacks = snapshot.postSubmitTextureReadbacks;
        for (const auto& request : package.postSubmitTextureReadbacks)
        {
            if (request.state == nullptr)
                continue;

            std::lock_guard lock(request.state->mutex);
            request.state->carriedIntoRenderScenePackage = true;
            request.state->renderScenePackageFrameId = package.frameId;
        }
        package.externalSceneOutputIdentity = snapshot.externalOutputIdentity;
        package.externalSceneOutputIdentities = snapshot.externalOutputIdentities;
        package.externalSceneOutputTextureCount = snapshot.externalOutputTextureCount;
        package.externalSceneOutputColorView = snapshot.externalOutputColorView;
        package.externalSceneOutputDepthView = snapshot.externalOutputDepthView;
        package.renderTargetUseCount = package.targetsSwapchain ? 1u : 2u;
        return package;
    }

    namespace
    {
    RenderScenePackage BuildRenderScenePackageImpl(
        const RenderFramePacket& packet,
        const RenderSceneBuildData& scene,
        const RenderScenePackageBuildMode buildMode,
        std::vector<RecordedDrawCommandInput> recordedDrawCommands)
    {
        auto package = BuildRenderFramePackage(packet);
        package.sceneGameObjectCount = scene.sceneGameObjectCount;
        package.recordedDrawCommands = std::move(recordedDrawCommands);
        package.streamingDependencyPins = scene.streamingDependencyPins;
        package.opaqueDrawCount = scene.visibleOpaqueDrawCount;
        package.decalDrawCount = scene.visibleDecalDrawCount;
        package.transparentDrawCount = scene.visibleTransparentDrawCount;
        package.skyboxDrawCount = scene.visibleSkyboxDrawCount;
        package.helperDrawCount = scene.visibleHelperDrawCount;
        package.visibleDrawCount =
            package.opaqueDrawCount +
            package.decalDrawCount +
            package.transparentDrawCount +
            package.skyboxDrawCount +
            package.helperDrawCount;
        package.hasVisibleDraws = package.visibleDrawCount > 0u;
        package.hasLightingData = scene.sceneLightCount > 0u;
        package.frameDataReady = true;
        package.objectDataReady = true;
        package.lightingDataReady = true;
        package.hasOpaquePass = package.opaqueDrawCount > 0u;
        package.hasDecalPass = package.decalDrawCount > 0u;
        package.hasTransparentPass = package.transparentDrawCount > 0u;
        package.hasSkyboxPass = package.skyboxDrawCount > 0u;
        package.hasHelperPass = package.helperDrawCount > 0u;
        package.drawCommandCount = !package.recordedDrawCommands.empty()
            ? static_cast<uint64_t>(package.recordedDrawCommands.size())
            : package.visibleDrawCount;
        package.materialBatchCount = package.drawCommandCount;

        if (buildMode == RenderScenePackageBuildMode::BuildDefaultPassInputs)
        {
            package.passPlanCount =
                static_cast<uint64_t>(package.hasOpaquePass) +
                static_cast<uint64_t>(package.hasDecalPass) +
                static_cast<uint64_t>(package.hasTransparentPass) +
                static_cast<uint64_t>(package.hasSkyboxPass) +
                static_cast<uint64_t>(package.hasHelperPass);
            package.containsCommandInputs =
                package.drawCommandCount > 0u ||
                package.hasSkyboxPass ||
                package.hasHelperPass;

            size_t nextRecordedDrawCommandIndex = 0u;
            AppendPassCommandInput(package, RenderPassCommandKind::Opaque, package.opaqueDrawCount, nextRecordedDrawCommandIndex);
            AppendPassCommandInput(package, RenderPassCommandKind::Decal, package.decalDrawCount, nextRecordedDrawCommandIndex);
            AppendPassCommandInput(package, RenderPassCommandKind::Skybox, package.skyboxDrawCount, nextRecordedDrawCommandIndex);
            AppendPassCommandInput(package, RenderPassCommandKind::Transparent, package.transparentDrawCount, nextRecordedDrawCommandIndex);
            AppendPassCommandInput(package, RenderPassCommandKind::Helper, package.helperDrawCount, nextRecordedDrawCommandIndex);
            RefreshParallelCommandWorkUnits(package);
        }
        else
        {
            package.passPlanCount = 0u;
            package.containsCommandInputs = false;
            package.parallelCommandWorkUnits.clear();
            package.workUnitDependencyEdges.clear();
            package.parallelDrawCommandBatches.clear();
            package.parallelCommandWorkUnitCount = 0u;
            package.containsParallelCommandWorkUnits = false;
        }

        return package;
    }
    }

    RenderScenePackage BuildRenderScenePackage(
        const RenderFramePacket& packet,
        const RenderSceneBuildData& scene,
        const RenderScenePackageBuildMode buildMode)
    {
        return BuildRenderScenePackageImpl(packet, scene, buildMode, scene.recordedDrawCommands);
    }

    RenderScenePackage BuildRenderScenePackage(
        const RenderFramePacket& packet,
        RenderSceneBuildData&& scene,
        const RenderScenePackageBuildMode buildMode)
    {
        return BuildRenderScenePackageImpl(packet, scene, buildMode, std::move(scene.recordedDrawCommands));
    }

    bool UiSnapshotRequiresOffscreenEffects(const NLS::UI::UiDrawDataSnapshot& snapshot)
    {
        const auto* stream = static_cast<const RHIUiCommandStreamSnapshot*>(snapshot.commandStream.get());
        if (stream == nullptr)
            return false;
        for (const auto& command : stream->commands.GetCommands())
        {
            if (command.effect.type != NLS::UI::UIRenderEffectType::None)
                return true;
        }
        return false;
    }

    bool AttachUiOverlaySnapshotToRenderScenePackage(
        RenderScenePackage& package,
        std::shared_ptr<const NLS::UI::UiDrawDataSnapshot> snapshot)
    {
        if (snapshot == nullptr || !snapshot->hasVisibleDraws)
            return false;

        if (!package.targetsSwapchain && !package.externalSceneOutputColorView)
            return false;

        if (package.hasUIOverlayPass)
            return false;

        const bool requiresEffects = UiSnapshotRequiresOffscreenEffects(*snapshot);
        const auto uiDrawCount = CountVisibleUiDrawCommands(*snapshot);
        if (uiDrawCount == 0u)
            return false;

        RenderPassCommandInput input;
        input.kind = RenderPassCommandKind::UIOverlay;
        input.queueType = QueueType::Graphics;
        input.queueDependencyPolicy = QueueDependencyPolicy::Previous;
        input.requiresDependencyVisibility = !package.passCommandInputs.empty();
        input.debugName = kUIOverlayRenderPassDebugName;
        input.drawCount = uiDrawCount;
        input.uiDrawDataSnapshot = snapshot;
        input.requiresFrameData = false;
        input.requiresObjectData = false;
        input.requiresLightingData = false;
        input.targetsSwapchain = package.targetsSwapchain;
        input.renderWidth = package.renderWidth;
        input.renderHeight = package.renderHeight;
        input.clearColor = false;
        input.clearDepth = false;
        // UI stencil masks need the depth-stencil attachment, but only the stencil plane is cleared or written.
        input.clearStencil = true;
        input.usesColorAttachment = true;
        input.usesDepthStencilAttachment = true;
        input.writesDepthStencilAttachment = true;
        auto targetAccess=MakeSwapchainOverlayRenderTargetAccess();
        if (package.targetsSwapchain)
            input.exportedTextureVisibilityTransitions.push_back(MakeSwapchainOverlayPresentTransition());
        else
        {
            input.colorAttachmentViews={package.externalSceneOutputColorView};
            targetAccess.texture=package.externalSceneOutputColorView->GetTexture();
            targetAccess.subresourceRange=package.externalSceneOutputColorView->GetDesc().subresourceRange;
        }
        input.textureResourceAccesses.push_back(std::move(targetAccess));

        const auto sourcePassIndex = package.passCommandInputs.empty()
            ? kInvalidParallelCommandSourcePassIndex
            : static_cast<uint64_t>(package.passCommandInputs.size() - 1u);
        const auto targetPassIndex = static_cast<uint64_t>(package.passCommandInputs.size());
        package.passCommandInputs.push_back(input);

        auto workUnits = BuildRecordedDrawCommandWorkUnitsForPass(
            package.passCommandInputs.back(),
            targetPassIndex,
            static_cast<uint64_t>(package.parallelCommandWorkUnits.size()));
        package.parallelCommandWorkUnits.insert(
            package.parallelCommandWorkUnits.end(),
            std::make_move_iterator(workUnits.begin()),
            std::make_move_iterator(workUnits.end()));

        if (sourcePassIndex != kInvalidParallelCommandSourcePassIndex &&
            package.parallelCommandWorkUnits.size() >= 2u)
        {
            uint64_t sourceWorkUnitIndex = 0u;
            bool foundSourceWorkUnit = false;
            for (size_t index = package.parallelCommandWorkUnits.size(); index > 0u; --index)
            {
                const auto& workUnit = package.parallelCommandWorkUnits[index - 1u];
                if (workUnit.sourcePassIndex == sourcePassIndex)
                {
                    sourceWorkUnitIndex = workUnit.workUnitIndex;
                    foundSourceWorkUnit = true;
                    break;
                }
            }
            if (foundSourceWorkUnit)
            {
                const uint64_t targetWorkUnitIndex = static_cast<uint64_t>(package.parallelCommandWorkUnits.size() - 1u);
                WorkUnitDependencyEdge edge;
                edge.sourceWorkUnitIndex = sourceWorkUnitIndex;
                edge.targetWorkUnitIndex = targetWorkUnitIndex;
                edge.kind = ThreadedDependencyKind::ResourceVisibility;
                edge.resourceKind = ThreadedDependencyResourceKind::Texture;
                edge.sourceTextureAccess =
                    MakeSceneToUiOverlaySourceAccess(package.passCommandInputs[static_cast<size_t>(sourcePassIndex)]);
                edge.targetTextureAccess = input.textureResourceAccesses.front();
                package.workUnitDependencyEdges.push_back(edge);
                package.parallelCommandWorkUnits[static_cast<size_t>(targetWorkUnitIndex)]
                    .incomingDependencyEdges.push_back(edge);
            }
        }

        package.uiDrawDataSnapshot = std::move(snapshot);
        package.hasUIOverlayPass = true;
        package.uiOverlayDrawCount = uiDrawCount;
        package.visibleDrawCount += uiDrawCount;
        package.hasVisibleDraws = package.visibleDrawCount > 0u;
        package.passPlanCount = static_cast<uint64_t>(package.passCommandInputs.size());
        package.drawCommandCount = !package.recordedDrawCommands.empty()
            ? static_cast<uint64_t>(package.recordedDrawCommands.size()) + package.uiOverlayDrawCount + package.swapchainOutputDrawCount
            : package.visibleDrawCount + package.swapchainOutputDrawCount;
        package.materialBatchCount = package.drawCommandCount;
        package.containsCommandInputs = !package.passCommandInputs.empty();
        package.parallelCommandWorkUnitCount = static_cast<uint64_t>(package.parallelCommandWorkUnits.size());
        package.containsParallelCommandWorkUnits = !package.parallelCommandWorkUnits.empty();
        package.parallelDrawCommandBatches = BuildParallelDrawCommandBatchMetadata(package.parallelCommandWorkUnits);

        if (requiresEffects)
        {
            RenderPassCommandInput effectInput;
            effectInput.kind = RenderPassCommandKind::UIEffect;
            effectInput.queueType = QueueType::Graphics;
            effectInput.queueDependencyPolicy = QueueDependencyPolicy::Previous;
            effectInput.requiresDependencyVisibility = true;
            effectInput.debugName = kUIEffectRenderPassDebugName;
            effectInput.drawCount = 0u;
            effectInput.requiresFrameData = false;
            effectInput.requiresObjectData = false;
            effectInput.requiresLightingData = false;
            effectInput.targetsSwapchain = package.targetsSwapchain;
            effectInput.renderWidth = package.renderWidth;
            effectInput.renderHeight = package.renderHeight;
            effectInput.clearColor = false;
            effectInput.clearDepth = false;
            effectInput.clearStencil = false;
            effectInput.usesColorAttachment = true;
            effectInput.usesDepthStencilAttachment = false;
            effectInput.writesDepthStencilAttachment = false;
            const auto effectTargetPassIndex = static_cast<uint64_t>(package.passCommandInputs.size());
            auto effectWorkUnits = BuildRecordedDrawCommandWorkUnitsForPass(
                effectInput,
                effectTargetPassIndex,
                static_cast<uint64_t>(package.parallelCommandWorkUnits.size()));
            package.passCommandInputs.push_back(effectInput);
            package.parallelCommandWorkUnits.insert(
                package.parallelCommandWorkUnits.end(),
                std::make_move_iterator(effectWorkUnits.begin()),
                std::make_move_iterator(effectWorkUnits.end()));
            package.parallelCommandWorkUnitCount =
                static_cast<uint64_t>(package.parallelCommandWorkUnits.size());
            package.containsParallelCommandWorkUnits = true;
            package.passPlanCount = static_cast<uint64_t>(package.passCommandInputs.size());
            package.containsCommandInputs = true;
        }
        return true;
    }
}
