#pragma once

#include <array>
#include "Math/Quaternion.h"
#include "Math/Rect.h"
#include "Math/Vector2.h"

namespace NLS::Editor
{
enum class SceneViewOrientationPart : uint8_t
{
    Right, Top, Front, Left, Bottom, Back, Center, Projection, Lock, None
};

inline constexpr std::array<const char*, 6> SceneViewAxisNames{"Right", "Top", "Front", "Left", "Bottom", "Back"};
inline constexpr float SceneViewOrientationElementSize = 85.0f;
inline constexpr float SceneViewOrientationElementHeight = 109.0f;
inline constexpr float SceneViewOrientationVerticalOffset = 6.0f;
inline constexpr float SceneViewOrientationAxisDistance = 29.0f;
inline constexpr float SceneViewOrientationLockIconSize = 16.0f;
inline constexpr float SceneViewOrientationLockIconMargin = 3.0f;
inline constexpr Maths::Rect SceneViewOrientationLabelRect{17, 92, 66, 17};
inline constexpr Maths::Rect SceneViewOrientationLockRect{
    SceneViewOrientationElementSize - SceneViewOrientationLockIconMargin - SceneViewOrientationLockIconSize,
    SceneViewOrientationLockIconMargin, SceneViewOrientationLockIconSize + SceneViewOrientationLockIconMargin, 20};
inline constexpr Maths::Rect SceneViewOrientationMenuHitRect{15, 19, 55, 55};

struct SceneViewOrientationGeometry
{
    Maths::Vector2 center{};
    std::array<Maths::Vector2, 6> axisScreenPositions{};
    std::array<float, 3> axisOpacity{};
};

Maths::Rect GetSceneViewOrientationRect(Maths::Rect viewport);
bool ContainsSceneViewPoint(Maths::Rect rect, Maths::Vector2 point);
Maths::Quaternion GetSceneViewAxisRotation(SceneViewOrientationPart axis);
Maths::Quaternion GetSceneViewObliqueRotation(Maths::Quaternion current);
const char* GetSceneViewOrientationLabel(Maths::Quaternion rotation, bool orthographic, bool planar);
SceneViewOrientationGeometry BuildSceneViewOrientation(Maths::Quaternion rotation, float orthographicAmount);
SceneViewOrientationPart HitTestSceneViewOrientation(const SceneViewOrientationGeometry& geometry,
    Maths::Vector2 point, bool locked);
}