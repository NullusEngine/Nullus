#pragma once

#include <Math/Matrix4.h>
#include <Rendering/Data/PipelineState.h>
#include <Rendering/Context/RenderScenePackage.h>

namespace NLS::Render { class CompositeRenderer; }
namespace NLS::Render { class Material; class Mesh; }

namespace NLS::Editor
{
/**
 * Utility for drawing editor helper meshes with a single material.
 */
class DebugModelRenderer
{
public:
    explicit DebugModelRenderer(NLS::Render::CompositeRenderer& renderer);

    void DrawMeshWithSingleMaterial(
        NLS::Render::PipelineState pso,
        NLS::Render::Mesh& mesh,
        NLS::Render::Material& material,
        const Maths::Matrix4& modelMatrix);
    void CaptureMeshDrawCommandsWithSingleMaterial(
        NLS::Render::PipelineState pso,
        NLS::Render::Mesh& mesh,
        NLS::Render::Material& material,
        const Maths::Matrix4& modelMatrix,
        std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands,
        bool requiresImmutableObjectBinding = false);

private:
    NLS::Render::CompositeRenderer& m_renderer;
};
}
