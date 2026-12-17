#include "Rendering/Core/ARenderPass.h"
#include "Rendering/Core/CompositeRenderer.h"

#include <Debug/Assertion.h>

namespace NLS::Render
{
ARenderPass::ARenderPass(CompositeRenderer& p_renderer)
    : m_renderer(p_renderer)
{
}

void ARenderPass::SetEnabled(bool p_enabled)
{
    NLS_ASSERT(!m_renderer.IsDrawing(), "Cannot toggle a render feature while rendering is in progress.");
    m_enabled = p_enabled;
}

bool ARenderPass::IsEnabled() const
{
    return m_enabled;
}

bool ARenderPass::ManagesOwnRenderPass() const
{
    return false;
}

void ARenderPass::OnBeginFrame(const FrameDescriptor& p_frameDescriptor)
{
}

void ARenderPass::OnEndFrame()
{
}
}
