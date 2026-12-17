#include "Rendering/DebugModelRenderer.h"

#include "Engine/Rendering/EngineDrawableDescriptor.h"
#include "Rendering/Core/CompositeRenderer.h"
#include "Rendering/Resources/Material.h"
#include "Rendering/Resources/Mesh.h"

using namespace NLS;
using namespace NLS::Editor;

DebugModelRenderer::DebugModelRenderer(NLS::Render::CompositeRenderer& renderer)
    : m_renderer(renderer)
{
}

namespace
{
    NLS::Render::Drawable BuildDebugModelDrawable(
        NLS::Render::Material& material,
        const Maths::Matrix4& modelMatrix,
        NLS::Render::Mesh* mesh,
        const bool requiresImmutableObjectBinding = false)
    {
        auto element = NLS::Render::Drawable {};
        element.mesh = mesh;
        element.material = &material;
        element.stateMask = material.GenerateStateMask();
        Engine::EngineDrawableDescriptor descriptor;
        descriptor.modelMatrix = modelMatrix;
        descriptor.requiresImmutableObjectBinding = requiresImmutableObjectBinding;
        element.AddDescriptor(std::move(descriptor));
        return element;
    }
}

void DebugModelRenderer::DrawMeshWithSingleMaterial(
    NLS::Render::PipelineState pso,
    NLS::Render::Mesh& mesh,
    NLS::Render::Material& material,
    const Maths::Matrix4& modelMatrix)
{
    auto element = BuildDebugModelDrawable(material, modelMatrix, &mesh);
    m_renderer.DrawEntity(pso, element);
}

void DebugModelRenderer::CaptureMeshDrawCommandsWithSingleMaterial(
    NLS::Render::PipelineState pso,
    NLS::Render::Mesh& mesh,
    NLS::Render::Material& material,
    const Maths::Matrix4& modelMatrix,
    std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands,
    const bool requiresImmutableObjectBinding)
{
    auto element = BuildDebugModelDrawable(material, modelMatrix, &mesh, requiresImmutableObjectBinding);
    NLS::Render::RecordedDrawCommandInput drawCommand;
    if (m_renderer.CaptureRecordedDrawCommand(pso, element, drawCommand))
        outDrawCommands.push_back(std::move(drawCommand));
}
