#pragma once

#include "ParticleRenderer.h"

namespace NLS::VFX
{
using MeshDrawResources = ParticleDrawResources;
class MeshRenderer final : public ParticleRenderer
{
public:
    bool Initialize(std::shared_ptr<Render::RHIDevice> device, const std::vector<Attribute>& attributes,
        const Render::RHIShaderModuleDesc& vertex, const Render::RHIShaderModuleDesc& fragment,
        const Render::RHIRenderTargetLayoutDesc& targets, std::string& error, const MeshSettings& mesh,
        const GpuSortShaders& sorting, const GpuVisibilityShaders& visibility, const GpuBoundsShaders& bounds,
        const SpriteSettings& material = {}, bool sort = false)
    { return ParticleRenderer::Initialize(std::move(device),attributes,vertex,fragment,targets,error,sort ? &sorting : nullptr,&visibility,&bounds,material,&mesh); }
};
}
