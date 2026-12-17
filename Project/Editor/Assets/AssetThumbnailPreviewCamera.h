#pragma once

namespace NLS::Editor
{
inline constexpr float FieldOfViewDegrees = 30.0f;
// Object-to-view rotation is the inverse of the camera orbit.
inline constexpr float MeshYawDegrees = 130.0f;
inline constexpr float MeshPitchDegrees = 0.0f;
inline constexpr float PrefabYawDegrees = 120.0f;
inline constexpr float PrefabPitchDegrees = -20.0f;
inline constexpr float MeshDistanceInRadii = 4.0f;
inline constexpr float PrefabDistanceInRadii = 3.8f;
inline constexpr float PrefabMinimumRadius = 0.0001f;
inline constexpr float PrefabClipRangeInRadii = 1.1f;
inline constexpr float MeshNearPlane = 0.0001f;
inline constexpr float MeshFarPlane = 1000.0f;
inline constexpr float MaterialDistanceInDiameters = 5.0f;
// Material previews use a 15-degree camera, unlike the 30-degree GameObject/Mesh framing.
inline constexpr float MaterialFieldOfViewDegrees = 15.0f;
inline constexpr float DegreesToRadians = 3.14159265358979323846f / 180.0f;
}
