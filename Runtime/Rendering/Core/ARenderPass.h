#pragma once

#include "Rendering/Data/FrameDescriptor.h"
#include "Rendering/Data/PipelineState.h"
#include "Rendering/Settings/ERenderPassOrder.h"
#include "RenderDef.h"

namespace NLS::Render
{
class CompositeRenderer;

/**
 * Represents a rendering step in the graphics pipeline.
 * Subclasses of this class define specific rendering passes.
 */
class NLS_RENDER_API ARenderPass
{
public:
    using PipelineState = PipelineState;

    ARenderPass(CompositeRenderer& p_renderer);
    virtual ~ARenderPass() = default;

    void SetEnabled(bool p_enabled);
    bool IsEnabled() const;
    virtual bool ManagesOwnRenderPass() const;

protected:
    virtual void OnBeginFrame(const FrameDescriptor& p_frameDescriptor);
    virtual void OnEndFrame();
    virtual void Draw(PipelineState p_pso) = 0;

protected:
    CompositeRenderer& m_renderer;
    bool m_enabled = true;

    friend class CompositeRenderer;
};
}
