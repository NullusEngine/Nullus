#pragma once

#include "Rendering/FrameGraph/SceneRenderGraphBuilderDeferred.h"
#include "Rendering/FrameGraph/SceneRenderGraphBuilderForward.h"

namespace NLS::Engine
{
    using ForwardScenePassPipelineKind = NLS::Render::ForwardScenePassPipelineKind;
    using ForwardScenePassExecutionKind = NLS::Render::ForwardScenePassExecutionKind;
    using DeferredScenePassExecutionKind = NLS::Render::DeferredScenePassExecutionKind;

    inline ForwardScenePassExecutionKind GetForwardScenePassExecutionKind(
        const NLS::Render::RenderPassCommandKind kind)
    {
        return NLS::Render::GetForwardScenePassExecutionKind(kind);
    }

    inline ForwardScenePassPipelineKind GetForwardScenePassPipelineKind(
        const NLS::Render::RenderPassCommandKind kind)
    {
        return NLS::Render::GetForwardScenePassPipelineKind(kind);
    }

    inline DeferredScenePassExecutionKind GetDeferredScenePassExecutionKind(
        const NLS::Render::RenderPassCommandKind kind)
    {
        return NLS::Render::GetDeferredScenePassExecutionKind(kind);
    }
}
