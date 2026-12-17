#include "Rendering/FrameGraph/SceneRenderGraphBuilderForward.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "Profiling/Profiler.h"
#include "Rendering/FrameGraph/FrameGraphExecutionPlan.h"
#include "Rendering/FrameGraph/SceneRenderGraphBuilderInternal.h"

namespace NLS::Render
{
    namespace
    {
        struct ForwardGraphPassData
        {
            FrameGraphResource color = -1;
            FrameGraphResource depth = -1;
        };

        /**
         * Resolves whether a forward scene descriptor will actually produce a
         * pass for this package.
         *
         * `BuildForwardScenePassInputs` skips a descriptor whose kind has no
         * draws (unless the opaque pass carries a clear). The descriptor list
         * must use the same predicate: `CompileAndApplyThreadedRenderSceneExecution`
         * maps metadata to pass inputs positionally only when the two counts
         * match, so a descriptor without a matching input is otherwise turned
         * into a synthetic empty pass that still opens a render pass with a
         * loaded colour attachment.
         */
        bool ForwardDescriptorProducesPass(
            const NLS::Render::RenderScenePackage& package,
            const NLS::Render::RenderPassCommandKind kind)
        {
            uint64_t drawCount = 0u;
            switch (kind)
            {
            case NLS::Render::RenderPassCommandKind::Opaque: drawCount = package.opaqueDrawCount; break;
            case NLS::Render::RenderPassCommandKind::Decal: drawCount = package.decalDrawCount; break;
            case NLS::Render::RenderPassCommandKind::Skybox: drawCount = package.skyboxDrawCount; break;
            case NLS::Render::RenderPassCommandKind::Transparent: drawCount = package.transparentDrawCount; break;
            case NLS::Render::RenderPassCommandKind::Helper: drawCount = package.helperDrawCount; break;
            default: break;
            }

            if (drawCount > 0u)
                return true;
            // An empty opaque pass is still real when it clears the target.
            return kind == NLS::Render::RenderPassCommandKind::Opaque &&
                (package.clearColorBuffer || package.clearDepthBuffer || package.clearStencilBuffer);
        }

        std::vector<ForwardScenePassDescriptor> GetPreparedForwardScenePassDescriptors(
            const NLS::Render::RenderScenePackage& package)
        {
            const auto sceneDescriptors = GetForwardScenePassDescriptors();
            std::vector<ForwardScenePassDescriptor> descriptors;
            descriptors.reserve(sceneDescriptors.size() + 1u);
            for (const auto& descriptor : sceneDescriptors)
            {
                if (ForwardDescriptorProducesPass(package, descriptor.metadata.commandKind))
                    descriptors.push_back(descriptor);
            }
            if (package.helperDrawCount > 0u)
            {
                ForwardScenePassDescriptor helper;
                helper.metadata.commandKind = NLS::Render::RenderPassCommandKind::Helper;
                helper.metadata.role = ThreadedRenderScenePassRole::Helper;
                helper.metadata.executionMode = ThreadedRenderScenePassExecutionMode::Output;
                helper.metadata.queueType = NLS::Render::QueueType::Graphics;
                helper.metadata.queueDependencyPolicy = NLS::Render::QueueDependencyPolicy::Previous;
                SetThreadedRenderScenePassGraphPassName(helper.metadata, "ForwardHelper");
                descriptors.push_back(std::move(helper));
            }
            return descriptors;
        }

        std::vector<NLS::Render::RenderPassCommandInput> BuildForwardScenePassInputs(
            const NLS::Render::RenderScenePackage& package)
        {
            std::vector<NLS::Render::RenderPassCommandInput> passInputs;
            const auto descriptors = GetPreparedForwardScenePassDescriptors(package);
            passInputs.reserve(descriptors.size());

            size_t nextRecordedDrawCommandIndex = 0u;
            for (const auto& descriptor : descriptors)
            {
                const auto& metadata = descriptor.metadata;
                uint64_t drawCount = 0u;
                switch (metadata.commandKind)
                {
                case NLS::Render::RenderPassCommandKind::Opaque:
                    drawCount = package.opaqueDrawCount;
                    break;
                case NLS::Render::RenderPassCommandKind::Decal:
                    drawCount = package.decalDrawCount;
                    break;
                case NLS::Render::RenderPassCommandKind::Skybox:
                    drawCount = package.skyboxDrawCount;
                    break;
                case NLS::Render::RenderPassCommandKind::Transparent:
                    drawCount = package.transparentDrawCount;
                    break;
                case NLS::Render::RenderPassCommandKind::Helper:
                    drawCount = package.helperDrawCount;
                    break;
                default:
                    break;
                }

                // Same predicate the descriptor list uses: the two must agree
                // pass-for-pass, because the executor maps metadata to inputs
                // positionally only when their counts match.
                if (!ForwardDescriptorProducesPass(package, metadata.commandKind))
                    continue;

                NLS::Render::RenderPassCommandInput input;
                input.kind = metadata.commandKind;
                input.drawCount = drawCount;
                input.requiresFrameData = true;
                input.requiresObjectData = drawCount > 0u;
                input.targetsSwapchain = package.targetsSwapchain;
                input.renderWidth = package.renderWidth;
                input.renderHeight = package.renderHeight;
                input.clearColorValue = package.clearColorValue;
                input.clearColor = metadata.commandKind == NLS::Render::RenderPassCommandKind::Opaque && package.clearColorBuffer;
                input.clearDepth = metadata.commandKind == NLS::Render::RenderPassCommandKind::Opaque && package.clearDepthBuffer;
                input.clearStencil = metadata.commandKind == NLS::Render::RenderPassCommandKind::Opaque && package.clearStencilBuffer;
                input.usesColorAttachment = true;
                input.usesDepthStencilAttachment = true;
                input.writesDepthStencilAttachment =
                    metadata.commandKind == NLS::Render::RenderPassCommandKind::Opaque ||
                    metadata.commandKind == NLS::Render::RenderPassCommandKind::Skybox ||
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

                passInputs.push_back(std::move(input));
            }

            if (std::none_of(
                passInputs.begin(),
                passInputs.end(),
                [](const NLS::Render::RenderPassCommandInput& input)
                {
                    return input.clearColor || input.clearDepth || input.clearStencil;
                }))
            {
                const auto firstOutputPass = std::find_if(
                    passInputs.begin(),
                    passInputs.end(),
                    [](const NLS::Render::RenderPassCommandInput& input)
                    {
                        return input.usesColorAttachment || input.usesDepthStencilAttachment;
                    });
                if (firstOutputPass != passInputs.end())
                {
                    firstOutputPass->clearColor = firstOutputPass->usesColorAttachment && package.clearColorBuffer;
                    firstOutputPass->clearDepth = firstOutputPass->usesDepthStencilAttachment && package.clearDepthBuffer;
                    firstOutputPass->clearStencil = firstOutputPass->usesDepthStencilAttachment && package.clearStencilBuffer;
                    firstOutputPass->writesDepthStencilAttachment =
                        firstOutputPass->writesDepthStencilAttachment ||
                        firstOutputPass->clearDepth ||
                        firstOutputPass->clearStencil;
                    firstOutputPass->clearColorValue = package.clearColorValue;
                }
            }

            return passInputs;
        }

        template<typename TExecuteFn>
        void AddForwardCompiledScenePass(
            ::FrameGraph& frameGraph,
            const CompiledThreadedRenderSceneGraphPass& compiledPass,
            ScenePassOutputResourceState& outputState,
            TExecuteFn&& execute)
        {
            AddExecutingSceneOutputPass<
                ForwardGraphPassData,
                &ForwardGraphPassData::color,
                &ForwardGraphPassData::depth>(
                frameGraph,
                compiledPass,
                outputState,
                [execute = std::forward<TExecuteFn>(execute), compiledPass](
                    const ForwardGraphPassData& data,
                    FrameGraphPassResources& resources,
                    void* context,
                    const auto& desc)
                {
                    execute(compiledPass, data, resources, context, desc);
                });
        }

        template<typename TExecuteFn>
        void DispatchForwardCompiledGraphPasses(
            ::FrameGraph& frameGraph,
            const PreparedComputeDispatchSource& preparedComputeSource,
            const std::vector<CompiledThreadedRenderSceneGraphPass>& compiledPasses,
            TExecuteFn&& execute)
        {
            ScenePassOutputResourceState outputState;
            for (const auto& compiledPass : compiledPasses)
            {
                if (TryAddPreparedComputeDispatchCompiledGraphPass(
                    frameGraph,
                    preparedComputeSource,
                    compiledPass))
                {
                    continue;
                }

                SeedScenePassOutputResourceState(outputState, compiledPass.outputChain);

                AddForwardCompiledScenePass(
                    frameGraph,
                    compiledPass,
                    outputState,
                    execute);
            }
        }
    }

    std::array<ForwardScenePassDescriptor, 4> GetForwardScenePassDescriptors()
    {
        return { {
            {
                {
                    NLS::Render::RenderPassCommandKind::Opaque,
                    NLS::Render::ThreadedRenderScenePassRole::Opaque,
                    NLS::Render::ThreadedRenderScenePassExecutionMode::Output,
                    NLS::Render::QueueType::Graphics,
                    NLS::Render::QueueDependencyPolicy::Previous,
                    "ForwardOpaque",
                    NLS::Render::kThreadedPlanUsePassDrawCount,
                    true,
                    true,
                    {
                        true
                    }
                }
            },
            {
                {
                    NLS::Render::RenderPassCommandKind::Decal,
                    NLS::Render::ThreadedRenderScenePassRole::Decal,
                    NLS::Render::ThreadedRenderScenePassExecutionMode::Output,
                    NLS::Render::QueueType::Graphics,
                    NLS::Render::QueueDependencyPolicy::Previous,
                    "ForwardDecal"
                }
            },
            {
                {
                    NLS::Render::RenderPassCommandKind::Skybox,
                    NLS::Render::ThreadedRenderScenePassRole::Skybox,
                    NLS::Render::ThreadedRenderScenePassExecutionMode::Output,
                    NLS::Render::QueueType::Graphics,
                    NLS::Render::QueueDependencyPolicy::Previous,
                    "ForwardSkybox"
                }
            },
            {
                {
                    NLS::Render::RenderPassCommandKind::Transparent,
                    NLS::Render::ThreadedRenderScenePassRole::Transparent,
                    NLS::Render::ThreadedRenderScenePassExecutionMode::Output,
                    NLS::Render::QueueType::Graphics,
                    NLS::Render::QueueDependencyPolicy::Previous,
                    "ForwardTransparent"
                }
            }
        } };
    }

    void ReserveForwardSceneGraph(
        ::FrameGraph& frameGraph,
        const NLS::Render::FrameDescriptor& frameDescriptor)
    {
        NLS_PROFILE_SCOPE();
        // Reserve for the maximum; the graph grows anyway, and a per-package
        // count here would couple this cheap reservation to the package.
        frameGraph.reserve(
            GetForwardScenePassDescriptors().size(),
            !FrameTargetsSwapchain(frameDescriptor) ? 2 : 0);
    }

    PreparedForwardSceneGraph PrepareForwardSceneGraph(
        ::FrameGraph& frameGraph,
        FrameGraphBlackboard& blackboard,
        const LightGridCompileContext& lightGridContext,
        const char* colorResourceName,
        const char* depthResourceName)
    {
        NLS_PROFILE_SCOPE();
        PreparedForwardSceneGraph preparedGraph;
        ImportSceneRenderTargets(
            frameGraph,
            blackboard,
            lightGridContext.frameDescriptor,
            colorResourceName,
            depthResourceName);
        const auto importedTargets = ResolveImportedSceneRenderTargets(blackboard);
        preparedGraph.execution = CompilePreparedSceneGraphExecution(
            lightGridContext,
            importedTargets.color,
            importedTargets.depth,
            GetForwardScenePassDescriptors());
        return preparedGraph;
    }

    void ExecutePreparedForwardSceneGraph(
        ::FrameGraph& frameGraph,
        const PreparedForwardSceneGraph& preparedGraph,
        const ForwardSceneGraphExecutionCallbacks& callbacks)
    {
        NLS_PROFILE_SCOPE();
        const auto capturedCallbacks = callbacks;
        DispatchForwardCompiledGraphPasses(
            frameGraph,
            preparedGraph.execution.preparedComputeSource,
            preparedGraph.execution.compiledExecution.graphPasses,
            [capturedCallbacks](const auto& compiledPass, const ForwardGraphPassData&, FrameGraphPassResources&, void*, const auto& desc)
            {
                ExecuteOutputRenderPass(
                    desc,
                    [&capturedCallbacks](const auto& beginDesc) -> bool
                    {
                        return capturedCallbacks.beginOutputPass ? capturedCallbacks.beginOutputPass(beginDesc) : false;
                    },
                    [&capturedCallbacks, &compiledPass]()
                    {
                        if (capturedCallbacks.executePass)
                            capturedCallbacks.executePass(compiledPass);
                    },
                    [&capturedCallbacks](bool startedRenderPass, const auto& endDesc)
                    {
                        if (capturedCallbacks.endOutputPass)
                            capturedCallbacks.endOutputPass(startedRenderPass, endDesc);
                    });
            });
    }

    CompiledThreadedRenderSceneExecution CompileAndApplyPreparedForwardLightGridSceneExecution(
        NLS::Render::RenderScenePackage& package,
        const LightGridCompileContext& lightGridContext)
    {
        NLS_PROFILE_SCOPE();
        return CompileAndApplyThreadedRenderSceneExecution(
            package,
            lightGridContext.frameDescriptor,
            -1,
            -1,
            [&lightGridContext]()
            {
                return BuildPreparedLightGridDispatchSource(lightGridContext);
            },
            [&lightGridContext](NLS::Render::RenderScenePackage& scenePackage)
            {
                ResolvePreparedLightGridPassBindings(scenePackage, lightGridContext);
            },
            GetPreparedForwardScenePassDescriptors(package),
            [&package](const auto& lightGridComputeSource, const auto& compiledPasses)
            {
                return BuildPreparedComputeAndScenePassInputs(
                    lightGridComputeSource,
                    compiledPasses,
                    BuildForwardScenePassInputs(package));
            });
    }

    void FinalizePreparedForwardScenePackage(
        NLS::Render::RenderScenePackage& package,
        const NLS::Render::FrameDescriptor& frameDescriptor)
    {
        NLS_PROFILE_SCOPE();
        if (!package.targetsSwapchain &&
            BuildExternalSceneOutputSummary(frameDescriptor).hasExternalOutput)
        {
            ApplyExternalSceneOutputAttachments(
                package,
                frameDescriptor,
                "ForwardOutputColorView",
                "ForwardOutputDepthView",
                {
                    NLS::Render::RenderPassCommandKind::Opaque,
                    NLS::Render::RenderPassCommandKind::Decal,
                    NLS::Render::RenderPassCommandKind::Skybox,
                    NLS::Render::RenderPassCommandKind::Transparent,
                    NLS::Render::RenderPassCommandKind::Helper
                });
            RegisterExternalSceneOutputExtractions(package, frameDescriptor);
        }
    }

    ForwardScenePassExecutionKind GetForwardScenePassExecutionKind(
        NLS::Render::RenderPassCommandKind kind)
    {
        switch (kind)
        {
        case NLS::Render::RenderPassCommandKind::Opaque:
            return ForwardScenePassExecutionKind::Opaque;
        case NLS::Render::RenderPassCommandKind::Decal:
            return ForwardScenePassExecutionKind::Decal;
        case NLS::Render::RenderPassCommandKind::Skybox:
            return ForwardScenePassExecutionKind::Skybox;
        case NLS::Render::RenderPassCommandKind::Transparent:
            return ForwardScenePassExecutionKind::Transparent;
        default:
            return ForwardScenePassExecutionKind::Unknown;
        }
    }

    ForwardScenePassPipelineKind GetForwardScenePassPipelineKind(
        NLS::Render::RenderPassCommandKind kind)
    {
        return GetForwardScenePassExecutionKind(kind) == ForwardScenePassExecutionKind::Skybox
            ? ForwardScenePassPipelineKind::Skybox
            : ForwardScenePassPipelineKind::Default;
    }
}
