#include "Core/SceneViewOrientationUtility.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace NLS::Editor
{
Maths::Vector3 OrientationGizmoProjectAxis(const Maths::Vector3 worldAxis, const Maths::Quaternion cameraRotation)
{
    return Maths::Quaternion::Inverse(cameraRotation) * worldAxis;
}

Maths::Vector2 OrientationGizmoAxisScreenPosition(const Maths::Vector3 worldAxis, const Maths::Quaternion cameraRotation,
    const Maths::Vector2 center, const float radius)
{
    const auto local = OrientationGizmoProjectAxis(worldAxis, cameraRotation);
    return center + Maths::Vector2{local.x, -local.y} * radius;
}

float OrientationGizmoAxisDepth(const Maths::Vector3 worldAxis, const Maths::Quaternion cameraRotation)
{
    return OrientationGizmoProjectAxis(worldAxis, cameraRotation).z;
}

float OrientationGizmoBehindCenterFadeAlpha(const float depth, const float fadeStartDepth)
{
    if (depth <= fadeStartDepth) return 1.0f;
    return std::clamp(1.0f - (depth - fadeStartDepth) / (1.0f - fadeStartDepth), 0.0f, 1.0f);
}

int OrientationGizmoPickNearestAxis(const Maths::Vector2 point, const std::array<Maths::Vector2, 6>& positions,
    const float hitRadius)
{
    int best = -1;
    float bestDistance = hitRadius * hitRadius;
    for (int index = 0; index < static_cast<int>(positions.size()); ++index)
    {
        const auto delta = positions[static_cast<size_t>(index)] - point;
        const float distance = delta.x * delta.x + delta.y * delta.y;
        if (distance <= bestDistance) { bestDistance = distance; best = index; }
    }
    return best;
}

int OrientationGizmoAxisForSwipe(const Maths::Vector2 delta, const Maths::Quaternion cameraRotation)
{
    const auto swipe = delta.y > 0.0f ? Maths::Vector3::Up : delta.y < 0.0f ? -Maths::Vector3::Up
        : delta.x < 0.0f ? Maths::Vector3::Right : -Maths::Vector3::Right;
    const auto goal = cameraRotation * (-swipe - Maths::Vector3::Forward * 0.9f);
    static const std::array axes{Maths::Vector3::Right, Maths::Vector3::Up, Maths::Vector3::Forward,
        -Maths::Vector3::Right, -Maths::Vector3::Up, -Maths::Vector3::Forward};
    int best = 0;
    float bestDot = 0.0f;
    for (int index = 0; index < static_cast<int>(axes.size()); ++index)
    {
        const float dot = Maths::Vector3::Dot(axes[static_cast<size_t>(index)], goal);
        if (dot > bestDot) { bestDot = dot; best = index; }
    }
    return best;
}

Maths::Quaternion OrientationGizmoNiceAngle(const Maths::Quaternion current)
{
    auto direction = current * Maths::Vector3::Forward;
    direction.y = 0.0f;
    direction = Maths::Vector3::Length(direction) > 0.0001f ? Maths::Vector3::Normalize(direction) : Maths::Vector3::Forward;
    direction.y = -0.5f;
    return Maths::Quaternion::LookAt(direction, Maths::Vector3::Up);
}
}
