#pragma once

#include <Reflection/Macros.h>
#include <cstddef>
#include <span>
#include "Core/SceneViewGizmo.h"
#include "Core/SceneCameraFocus.h"
#include <Rendering/Entities/Camera.h>
#include <Engine/Rendering/SceneRenderOptions.h>

namespace NLS::Editor
{
ENUM(SceneViewDrawMode)
{
    Shaded,
    Wireframe,
    ShadedWireframe,
    Albedo,
    Specular,
    Smoothness,
    Normal,
    RenderPaths,
    AlphaChannel,
    Overdraw,
    Mipmaps,
    ValidateAlbedo,
    ValidateMetalSpecular,
    MeshDistanceField,
    GlobalDistanceField
};

/// @brief Tracks the last diagnostic mode independently of the three shading modes.
struct SceneViewDrawModeHistory
{
    SceneViewDrawMode lastDebug = SceneViewDrawMode::RenderPaths;

    /// @brief Checks whether the draw mode activates the debug button.
    /// @param mode Mode displayed in the viewport.
    /// @return True for a diagnostic visualization.
    static bool IsDebug(SceneViewDrawMode mode)
    {
        return mode != SceneViewDrawMode::Shaded && mode != SceneViewDrawMode::Wireframe && mode != SceneViewDrawMode::ShadedWireframe;
    }

    /// @brief Remembers a diagnostic mode when leaving it, including restored settings.
    /// @param mode Mode being replaced.
    void Remember(SceneViewDrawMode mode)
    {
        if (IsDebug(mode))
            lastDebug = mode;
    }

    /// @brief Resolves the main button action for the current viewport.
    /// @param current Current rendering mode.
    /// @return Shaded or the most recent diagnostic mode.
    [[nodiscard]] SceneViewDrawMode ToggleTarget(SceneViewDrawMode current) const
    {
        return IsDebug(current) ? SceneViewDrawMode::Shaded : lastDebug;
    }
};

struct SceneViewDrawModeInfo
{
    SceneViewDrawMode mode;
    const char* label;
    const char* category;
    const char* legend;
    int persistedValue; // -1 for session-only modes
};

std::span<const SceneViewDrawModeInfo> GetSceneViewDrawModes();
const SceneViewDrawModeInfo& GetSceneViewDrawModeInfo(SceneViewDrawMode mode);
SceneViewDrawMode DecodeSceneViewDrawMode(int value);
void ApplySceneViewDrawMode(SceneViewDrawMode mode, Engine::SceneRenderOptions& options);

struct SceneViewToolbarState
{
    EGizmoOperation operation = EGizmoOperation::TRANSLATE;
    SceneViewGizmoPivot pivot = SceneViewGizmoPivot::Pivot;
    SceneViewGizmoSpace space = SceneViewGizmoSpace::Global;
    SceneViewDrawMode drawMode = SceneViewDrawMode::Shaded;
    bool is2D = false;
};

struct SceneViewCameraSnapshot
{
    Maths::Vector3 position;
    Maths::Quaternion rotation;
    Render::EProjectionMode projection;
    float orthographicSize;
    SceneCameraFocusState focus;
};

struct SceneViewPlacementRay
{
    Maths::Vector3 origin;
    Maths::Vector3 direction;
};

SceneViewCameraSnapshot CaptureSceneViewCamera(const Render::Camera& camera,
    const SceneCameraFocusState& focus);
void RestoreSceneViewCamera(Render::Camera& camera, SceneCameraFocusState& focus,
    const SceneViewCameraSnapshot& snapshot);
void EnterSceneView2D(Render::Camera& camera, SceneCameraFocusState& focus);
void EnterSceneView2D(Render::Camera& camera, SceneCameraFocusState& focus, float aspect);
SceneViewPlacementRay BuildSceneViewPlacementRay(const Render::Camera& camera,
    const Maths::Vector2& localPosition, const Maths::Vector2& viewportSize);
std::size_t GetVisibleSceneToolbarGroupCount(std::span<const float> widths,
    float availableWidth, float moreWidth, float spacing);
}
