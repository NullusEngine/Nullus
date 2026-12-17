#pragma once

#include "RenderDef.h"
#include "Rendering/Data/PipelineState.h"
#include "Rendering/RHI/Core/RHIPipeline.h"

namespace NLS::Render
{
    NLS_RENDER_API void ApplyPipelineStateToGraphicsPipelineDesc(
        const NLS::Render::PipelineState& pipelineState,
        RHIGraphicsPipelineDesc& desc);
}
