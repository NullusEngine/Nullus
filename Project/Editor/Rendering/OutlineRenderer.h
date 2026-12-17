#pragma once

#include <GameObject.h>
#include <Math/Matrix4.h>
#include <Math/Vector3.h>
#include <Resources/Material.h>
#include <Rendering/Context/RenderScenePackage.h>

#include <optional>
#include <vector>

#include "Rendering/DebugGameObjectSelectionCollector.h"
#include "Rendering/EditorHelperLifecycle.h"

namespace NLS::Render { class CompositeRenderer; }
namespace NLS::Render { class Mesh; }

namespace NLS::Editor
{
class DebugModelRenderer;

/**
 * Draws editor selection outlines with explicit renderer-owned helpers.
 */
class OutlineRenderer
{
public:
    OutlineRenderer(
        NLS::Render::CompositeRenderer& renderer,
        DebugModelRenderer& debugModelRenderer);

    static bool ShouldIncludeInThreadedFrame(bool gameObjectPassEnabled, const Engine::GameObject* selectedGameObject)
    {
        ThreadedEditorHelperState helperState;
        helperState.gameObjectPassEnabled = gameObjectPassEnabled;
        helperState.hasSelectedGameObject = selectedGameObject != nullptr;
        return HasThreadedOutlineHelperPass(helperState);
    }

    void CaptureOutlineDrawCommands(
        Engine::GameObject& actor,
        const Maths::Vector4& color,
        float thickness,
        std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
    void CaptureOutlineDrawCommands(
        const DebugGameObjectDebugDrawItems& debugDrawItems,
        const Maths::Vector4& color,
        float thickness,
        std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
    void DrawOutline(Engine::GameObject& actor, const Maths::Vector4& color, float thickness);
    void DrawOutline(
        const DebugGameObjectDebugDrawItems& debugDrawItems,
        const Maths::Vector4& color,
        float thickness);
    bool PrepareOutlineDrawItems(const DebugGameObjectDebugDrawItems& debugDrawItems);
    void DrawPreparedOutline(const Maths::Vector4& color, float thickness);

private:
    struct OutlineDrawItem
    {
        NLS::Render::Mesh* mesh = nullptr;
        Maths::Matrix4 worldMatrix = Maths::Matrix4::Identity;
        Maths::Vector3 worldScale = Maths::Vector3::One;
    };

    void CollectOutlineDrawItems(
        Engine::GameObject& actor,
        std::vector<OutlineDrawItem>& outItems,
        NLS::Render::Mesh* cameraMesh) const;
    bool PrepareOutlineScratchItems(const DebugGameObjectDebugDrawItems& debugDrawItems);
    void CaptureStencilPass(
        const std::vector<OutlineDrawItem>& outlineItems,
        std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
    void CaptureOutlinePass(
        const std::vector<OutlineDrawItem>& outlineItems,
        const Maths::Vector4& color,
        float thickness,
        std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
    void CaptureMeshToStencil(
        NLS::Render::PipelineState pso,
        const Maths::Matrix4& worldMatrix,
        NLS::Render::Mesh& mesh,
        std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
    void CaptureMeshOutline(
        NLS::Render::PipelineState pso,
        const Maths::Matrix4& worldMatrix,
        NLS::Render::Mesh& mesh,
        std::vector<NLS::Render::RecordedDrawCommandInput>& outDrawCommands);
    void DrawStencilPass(const std::vector<OutlineDrawItem>& outlineItems);
    void DrawOutlinePass(
        const std::vector<OutlineDrawItem>& outlineItems,
        const Maths::Vector4& color,
        float thickness);
    void ApplyOutlineMaterialColor(const Maths::Vector4& color);
    void DrawMeshToStencil(NLS::Render::PipelineState pso, const Maths::Matrix4& worldMatrix, NLS::Render::Mesh& mesh);
    void DrawMeshOutline(NLS::Render::PipelineState pso, const Maths::Matrix4& worldMatrix, NLS::Render::Mesh& mesh);
    bool PrepareOutlineScratchItems(Engine::GameObject& actor);

private:
    NLS::Render::CompositeRenderer& m_renderer;
    DebugModelRenderer& m_debugModelRenderer;
    NLS::Render::Material m_stencilFillMaterial;
    NLS::Render::Material m_outlineMaterial;
    std::vector<OutlineDrawItem> m_outlineScratchItems;
    std::optional<Maths::Vector4> m_lastAppliedOutlineColor;
};
}
