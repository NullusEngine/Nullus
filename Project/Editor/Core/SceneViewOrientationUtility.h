#pragma once

#include <array>
#include "Math/Quaternion.h"
#include "Math/Vector2.h"
#include "Math/Vector3.h"

namespace NLS::Editor
{
Maths::Vector3 OrientationGizmoProjectAxis(Maths::Vector3 worldAxis, Maths::Quaternion cameraRotation);
Maths::Vector2 OrientationGizmoAxisScreenPosition(Maths::Vector3 worldAxis, Maths::Quaternion cameraRotation, Maths::Vector2 center, float radius);
float OrientationGizmoAxisDepth(Maths::Vector3 worldAxis, Maths::Quaternion cameraRotation);
float OrientationGizmoBehindCenterFadeAlpha(float depth, float fadeStartDepth = 0.3f);
int OrientationGizmoPickNearestAxis(Maths::Vector2 point, const std::array<Maths::Vector2, 6>& positions, float hitRadius);
Maths::Quaternion OrientationGizmoNiceAngle(Maths::Quaternion current);
int OrientationGizmoAxisForSwipe(Maths::Vector2 delta, Maths::Quaternion cameraRotation);
}
