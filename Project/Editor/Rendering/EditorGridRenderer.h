#pragma once

#include "Core/SceneGrid.h"
#include <array>
#include <memory>
#include <span>
#include <Math/Matrix4.h>
#include <Math/Vector3.h>
#include <Rendering/Context/RenderScenePackage.h>
#include <Rendering/RHI/Core/RHIDevice.h>
#include <Rendering/Debug/DebugDrawTypes.h>

namespace NLS::Render { class Shader; }
namespace NLS::Editor
{
struct EditorGridShaders
{
    Render::RHIShaderModuleDesc vertex, fragment;
    uint64_t generation = 0;
};
std::shared_ptr<const EditorGridShaders> CaptureEditorGridShaders(const Render::Shader& shader,
    Render::NativeBackendType backend);
/// @brief Builds the three colored axes through the grid origin.
/// @param eye Camera position used to center each visible interval.
/// @param extent Half length of each axis in world units.
/// @param origin World point where the grid axes intersect.
/// @return Grid lines ordered by X, Y and Z.
std::array<Render::DebugDrawPrimitive, 3> BuildEditorOriginAxes(const Maths::Vector3& eye, float extent = 5000.0f,
                                                                const Maths::Vector3& origin = {});
/// @brief Positions an editor grid perpendicular to its selected world axis.
/// @param eye Camera position used to center the finite plane.
/// @param grid Grid plane and origin.
/// @param extent Plane scale in world units.
/// @return Model matrix for the grid mesh.
Maths::Matrix4 BuildEditorGridModelMatrix(const Maths::Vector3& eye, const SceneGrid& grid, float extent = 5000.0f);

/// @brief Resolves the horizontal or 2D plane for existing preview hosts.
/// @param eye Camera position.
/// @param planarXY True for a 2D view.
/// @param extent Plane scale in world units.
/// @return Model matrix for the selected plane.
inline Maths::Matrix4 BuildEditorGridModelMatrix(const Maths::Vector3& eye, bool planarXY, float extent = 5000.0f)
{
    return BuildEditorGridModelMatrix(eye, SceneGrid{planarXY ? 2 : 1}, extent);
}

// Shared by Scene/Asset View grid passes and embedded asset previews.
class EditorGridRenderer final
{
public:
    EditorGridRenderer();
    ~EditorGridRenderer();
    std::optional<Render::RecordedDrawCommandInput> Prepare(
        std::shared_ptr<Render::RHIDevice> device,
        const std::shared_ptr<const EditorGridShaders>& shaders,
        const Render::RHIRenderTargetLayoutDesc& targets,
        const Maths::Matrix4& viewProjection,const Maths::Vector3& eye,
        const Maths::Vector3& color,std::string& error,bool planarXY = false);

    /// @brief Prepares a draw for a configurable Scene View grid.
    /// @param device Destination graphics device.
    /// @param shaders Grid shaders.
    /// @param targets Render target formats.
    /// @param viewProjection Current view-projection transform.
    /// @param eye Camera position.
    /// @param color Grid line tint.
    /// @param error Failure description.
    /// @param grid Grid orientation, offset, spacing and opacity.
    /// @return Prepared draw on success.
    std::optional<Render::RecordedDrawCommandInput> Prepare(
        std::shared_ptr<Render::RHIDevice> device, const std::shared_ptr<const EditorGridShaders>& shaders,
        const Render::RHIRenderTargetLayoutDesc& targets, const Maths::Matrix4& viewProjection, const Maths::Vector3& eye,
        const Maths::Vector3& color, std::string& error, const SceneGrid& grid);
    /// @brief Prepares the colored grid axes.
    /// @param device Destination graphics device.
    /// @param shaders Axis shaders.
    /// @param targets Render target formats.
    /// @param viewProjection Current view-projection transform.
    /// @param eye Camera position.
    /// @param error Failure description.
    /// @param origin World point where the grid axes intersect.
    /// @return One draw per axis on success.
    std::optional<std::array<Render::RecordedDrawCommandInput, 3>> PrepareAxes(
        std::shared_ptr<Render::RHIDevice> device,
        const std::shared_ptr<const EditorGridShaders>& shaders,
        const Render::RHIRenderTargetLayoutDesc& targets,
        const Maths::Matrix4& viewProjection, const Maths::Vector3& eye, std::string& error, const Maths::Vector3& origin = {});
    static void Record(Render::RHICommandBuffer& commands,
        const Render::RecordedDrawCommandInput& draw,
        const Render::RHIRenderPassDesc& pass);
private:
    struct State;
    std::optional<Render::RecordedDrawCommandInput> PrepareHelper(
        std::unique_ptr<State>& state, bool axes, std::shared_ptr<Render::RHIDevice> device,
        const std::shared_ptr<const EditorGridShaders>& shaders, const Render::RHIRenderTargetLayoutDesc& targets,
        const Maths::Matrix4& viewProjection, const Maths::Vector3& eye, std::span<const std::byte> material, std::string& error, const SceneGrid& grid = {});
    std::unique_ptr<State> m_state,m_axesState;
};
}
