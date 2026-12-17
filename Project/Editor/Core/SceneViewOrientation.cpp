#include "Core/SceneViewOrientation.h"
#include "Core/SceneViewOrientationUtility.h"

#include <cmath>

namespace NLS::Editor
{
namespace
{
using namespace Maths;
using Part = SceneViewOrientationPart;
const std::array axes{Vector3::Right, Vector3::Up, Vector3::Forward,
    -Vector3::Right, -Vector3::Up, -Vector3::Forward};

}

Maths::Rect GetSceneViewOrientationRect(Maths::Rect viewport)
{
    if (viewport.width < SceneViewOrientationElementSize || viewport.height < SceneViewOrientationElementHeight) return {};
    return {viewport.x + viewport.width - SceneViewOrientationElementSize, viewport.y,
        SceneViewOrientationElementSize, SceneViewOrientationElementHeight};
}

bool ContainsSceneViewPoint(Maths::Rect rect, Maths::Vector2 point)
{
    return point.x >= rect.x && point.y >= rect.y && point.x < rect.x + rect.width && point.y < rect.y + rect.height;
}

Maths::Quaternion GetSceneViewAxisRotation(SceneViewOrientationPart axis)
{
    const auto index = static_cast<size_t>(axis);
    if (index >= axes.size()) return Quaternion::Identity;
    const auto forward = -axes[index];
    const auto up = std::abs(forward.y) > 0.9f ? Vector3::Forward * (-forward.y) : Vector3::Up;
    return Quaternion::LookAt(forward, up);
}

Maths::Quaternion GetSceneViewObliqueRotation(Maths::Quaternion current)
{
    return OrientationGizmoNiceAngle(current);
}

const char* GetSceneViewOrientationLabel(Maths::Quaternion rotation, bool orthographic, bool planar)
{
    if (planar) return "2D";
    const auto forward = rotation * Vector3::Forward;
    if (std::abs(forward.x * forward.y) < 0.0001f && std::abs(forward.y * forward.z) < 0.0001f &&
        std::abs(forward.z * forward.x) < 0.0001f)
        for (size_t index = 0; index < axes.size(); ++index)
            if (Vector3::Dot(-axes[index], forward) > 0.9f) return SceneViewAxisNames[index];
    return orthographic ? "Iso" : "Persp";
}

SceneViewOrientationGeometry BuildSceneViewOrientation(Maths::Quaternion rotation, float orthographicAmount)
{
    (void)orthographicAmount;
    SceneViewOrientationGeometry result;
    result.center = {SceneViewOrientationElementSize * 0.5f,
        SceneViewOrientationElementSize * 0.5f + SceneViewOrientationVerticalOffset};
    for (size_t index = 0; index < axes.size(); ++index)
    {
        result.axisScreenPositions[index] = OrientationGizmoAxisScreenPosition(
            axes[index], rotation, result.center, SceneViewOrientationAxisDistance);
        if (index < result.axisOpacity.size())
            result.axisOpacity[index] = OrientationGizmoBehindCenterFadeAlpha(
                OrientationGizmoAxisDepth(axes[index], rotation));
    }


    return result;
}


SceneViewOrientationPart HitTestSceneViewOrientation(const SceneViewOrientationGeometry& geometry,
    Maths::Vector2 point, bool locked)
{
    if (ContainsSceneViewPoint(SceneViewOrientationLockRect, point)) return Part::Lock;
    if (locked) return Part::None;
    if (ContainsSceneViewPoint(SceneViewOrientationLabelRect, point)) return Part::Projection;
    const auto centerDelta = point - geometry.center;
    if (centerDelta.x * centerDelta.x + centerDelta.y * centerDelta.y <= 49.0f)
        return Part::Center;
    size_t nearest = geometry.axisScreenPositions.size();
    float nearestDistance = 81.0f;
    for (size_t index = 0; index < geometry.axisScreenPositions.size(); ++index)
    {
        const auto delta = point - geometry.axisScreenPositions[index];
        const float distance = delta.x * delta.x + delta.y * delta.y;
        if (distance <= nearestDistance) { nearestDistance = distance; nearest = index; }
    }
    if (nearest < geometry.axisScreenPositions.size()) return static_cast<Part>(nearest);
    return Part::None;
}
}