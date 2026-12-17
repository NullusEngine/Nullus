#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "Core/SceneViewGizmo.h"
#include "Core/SceneGrid.h"
#include "Math/Color.h"

namespace NLS::UI { class Shape; }

namespace NLS::Editor
{
enum class SceneHandleKind : uint8_t { MoveAxis, MovePlane, MoveScreen, RotateAxis, RotateScreen, RotateFree, ScaleAxis, ScaleUniform };

struct SceneHandleView
{
    Maths::Matrix4 viewProjection;
    Maths::Vector2 size;
    Maths::Quaternion cameraRotation;
    Maths::Vector3 cameraPosition;
    bool orthographic = false;
};

struct SceneTransformHandle
{
    SceneHandleKind kind;
    int index;
    Maths::Vector3 axis, otherAxis;
    std::vector<Maths::Vector2> stroke, cap;
    Maths::Color color;
    std::vector<Maths::Vector2> hitHull;
};

struct SceneHandleFrame
{
    SceneHandleView view;
    Maths::Matrix4 model;
    Maths::Vector3 pivot;
    float size;
    std::vector<SceneTransformHandle> handles;
};

struct SceneHandleDrag
{
    SceneHandleView view;
    Maths::Matrix4 model, inverseViewProjection;
    Maths::Vector3 pivot;
    SceneHandleKind kind;
    int index;
    Maths::Vector3 axis, otherAxis;
    Maths::Vector2 start, tangent;
    std::optional<Maths::Vector3> startWorld;
    float size;
    EGizmoOperation operation;
};

std::optional<SceneHandleFrame> BuildSceneHandleFrame(const SceneHandleView& view,
    const Maths::Matrix4& model, const Maths::Quaternion& basis, EGizmoOperation operation, bool freeMove);
std::optional<size_t> HitTestSceneHandles(const SceneHandleFrame& frame, Maths::Vector2 pointer);
bool ShouldCancelSceneHandleDrag(bool mouseDown, bool mouseReleased, bool releaseQueued, bool vertexSnapReleaseQueued);
bool ShouldCommitSceneHandleDrag(bool mouseReleased, bool releaseQueued, bool vertexSnapReleaseQueued);
SceneHandleDrag BeginSceneHandleDrag(const SceneHandleFrame& frame, size_t handle, Maths::Vector2 pointer);
/// @brief Computes a transform from the original drag pose and the current pointer.
/// @param drag Captured handle and initial pose.
/// @param pointer Current viewport point.
/// @param snap Rotation, scale or uniform translation increment.
/// @param grid Absolute snap grid for translating aligned handles.
/// @param move Per-axis translation increments.
/// @return Updated model matrix when the pointer projects onto the handle.
std::optional<Maths::Matrix4> UpdateSceneHandleDrag(const SceneHandleDrag& drag, Maths::Vector2 pointer, float snap,
                                                    const SceneGrid* grid = nullptr, const Maths::Vector3* move = nullptr);
Maths::Matrix4 SnapSceneHandleToVertex(const SceneHandleDrag& drag, Maths::Vector3 target);
void DrawSceneHandles(UI::Shape& shape, const SceneHandleFrame& frame, std::optional<size_t> hovered, const SceneHandleDrag* active);
}
