#include "Core/SceneCameraFocus.h"

#include <algorithm>
#include <cmath>

namespace NLS::Editor
{
namespace
{
constexpr float kMinimumFocusDistance = 0.05f;
constexpr float kZoomDistanceFractionPerWheelStep = 0.12f;

float ClampFocusDistance(const float distance)
{
    if (!std::isfinite(distance))
        return kMinimumFocusDistance;

    return std::max(distance, kMinimumFocusDistance);
}
}

Maths::Quaternion RotateSceneCamera(const Maths::Quaternion& rotation, const Maths::Vector2& delta)
{
    const auto angleAxis = [](const Maths::Vector3& axis, float radians) {
        const auto vector = axis * std::sin(radians * 0.5f);
        return Maths::Quaternion{vector.x, vector.y, vector.z, std::cos(radians * 0.5f)};
    };
    // Screen right is opposite the camera transform's right in the viewport view matrix.
    // The look binding already flips mouse Y, so restore the legacy FPS pitch direction here.
    const auto pitch = angleAxis(rotation * Maths::Vector3::Right, -delta.y * 0.003f);
    const auto yaw = angleAxis(Maths::Vector3::Up, -delta.x * 0.003f);
    return Maths::Quaternion::Normalize(yaw * pitch * rotation);
}

float GetSceneCameraHalfHeight(float distance, float fov)
{
    return distance * std::tan(Maths::DegreesToRadians(std::clamp(fov, 1.0f, 179.0f)) * 0.5f);
}

float GetSceneCameraDistance(const float sceneViewSize, const float perspectiveFov)
{
    const float halfFovRadians = Maths::DegreesToRadians(std::clamp(perspectiveFov, 0.0001f, 179.0f) * 0.5f);
    return ClampFocusDistance(sceneViewSize / std::sin(halfFovRadians));
}

float GetSceneCameraVerticalFov(const float perspectiveFov, const float aspect)
{
    const float fov = std::clamp(perspectiveFov, 0.0001f, 179.0f);
    const float safeAspect = std::isfinite(aspect) && aspect > 0.0001f ? aspect : 1.0f;
    const float aspectScale = safeAspect < 1.0f ? 1.0f / safeAspect : 1.0f;
    const float tangent = std::tan(Maths::DegreesToRadians(fov * 0.5f)) * aspectScale;
    return Maths::RadiansToDegrees(2.0f * std::atan(tangent));
}

float GetSceneCameraVerticalOrthoSize(const float sceneViewSize, const float aspect)
{
    const float safeAspect = std::isfinite(aspect) && aspect > 0.0001f ? aspect : 1.0f;
    return sceneViewSize / std::min(1.0f, safeAspect);
}

float GetSceneCameraSizeFromVerticalSize(const float verticalSize, const float aspect,
    const bool orthographic, const float perspectiveFov)
{
    const float safeAspect = std::isfinite(aspect) && aspect > 0.0001f ? aspect : 1.0f;
    if (orthographic) return verticalSize * std::min(1.0f, safeAspect);
    const float verticalFov = GetSceneCameraVerticalFov(perspectiveFov, safeAspect);
    const float tangent = std::tan(Maths::DegreesToRadians(verticalFov * 0.5f));
    const float neutralSine = std::sin(Maths::DegreesToRadians(std::clamp(perspectiveFov, 0.0001f, 179.0f) * 0.5f));
    return verticalSize * neutralSine / tangent;
}

float GetSceneCameraSizeFromDistance(const float distance, const float perspectiveFov)
{
    return ClampFocusDistance(distance) *
        std::sin(Maths::DegreesToRadians(std::clamp(perspectiveFov, 0.0001f, 179.0f) * 0.5f));
}

SceneCameraProjectionSample EvaluateSceneCameraProjection(const float sceneViewSize, const float perspectiveFov,
    const float aspect, const float orthographicAmount)
{
    const float baseFov = std::clamp(perspectiveFov, 1.0f, 179.0f);
    const float fov = baseFov * (1.0f - std::clamp(orthographicAmount, 0.0f, 1.0f));
    const bool orthographic = fov <= 3.0f;
    const float distance = orthographic ? ClampFocusDistance(sceneViewSize * 2.0f) :
        GetSceneCameraDistance(sceneViewSize, fov);
    return {GetSceneCameraVerticalFov(fov, aspect), distance,
        GetSceneCameraVerticalOrthoSize(sceneViewSize, aspect), orthographic};
}

float GetMinimumSceneCameraFocusDistance()
{
    return kMinimumFocusDistance;
}

SceneCameraFocusState EnsureSceneCameraFocus(
    const SceneCameraFocusState& p_focus,
    const Maths::Vector3& p_cameraPosition,
    const Maths::Vector3& p_cameraForward,
    const float p_defaultDistance)
{
    if (p_focus.hasFocus)
    {
        return {
            p_focus.focusPoint,
            ClampFocusDistance(p_focus.focusDistance),
            true,
            p_focus.sceneViewSize,
            p_focus.hasSceneViewSize
        };
    }

    const float distance = ClampFocusDistance(p_defaultDistance);
    const Maths::Vector3 forward = Maths::Vector3::Normalize(p_cameraForward);
    return {
        p_cameraPosition + forward * distance,
        distance,
        true,
        p_focus.sceneViewSize,
        p_focus.hasSceneViewSize
    };
}

SceneCameraFocusState UpdateSceneCameraFocusAfterRotation(
    const SceneCameraFocusState& p_focus,
    const Maths::Vector3& p_cameraPosition,
    const Maths::Vector3& p_cameraForward)
{
    const float distance = ClampFocusDistance(p_focus.focusDistance);
    const Maths::Vector3 forward = Maths::Vector3::Normalize(p_cameraForward);
    return {
        p_cameraPosition + forward * distance,
        distance,
        true,
        p_focus.sceneViewSize,
        p_focus.hasSceneViewSize
    };
}

SceneCameraFocusState UpdateSceneCameraFocusAfterPan(
    const SceneCameraFocusState& p_focus,
    const Maths::Vector3& p_worldDelta)
{
    return {
        p_focus.focusPoint + p_worldDelta,
        ClampFocusDistance(p_focus.focusDistance),
        true,
        p_focus.sceneViewSize,
        p_focus.hasSceneViewSize
    };
}

SceneCameraFocusState UpdateSceneCameraFocusAfterZoom(
    const SceneCameraFocusState& p_focus,
    const Maths::Vector3& p_cameraPosition)
{
    return {
        p_focus.focusPoint,
        ClampFocusDistance(Maths::Vector3::Distance(p_cameraPosition, p_focus.focusPoint)),
        true,
        p_focus.sceneViewSize,
        false
    };
}

Maths::Vector3 GetSceneCameraPanDelta(
    const Maths::Quaternion& p_cameraRotation,
    const Maths::Vector2& p_mouseDelta,
    const float p_focusDistance,
    const float p_verticalFovDegrees,
    const float p_viewportHeight)
{
    if (p_viewportHeight <= 0.0f)
        return Maths::Vector3::Zero;

    const float distance = ClampFocusDistance(p_focusDistance);
    const float fovRadians = p_verticalFovDegrees * 3.14159265358979323846f / 180.0f;
    const float worldPerPixel = 2.0f * distance * std::tan(fovRadians * 0.5f) / p_viewportHeight;
    const Maths::Vector3 right = p_cameraRotation * Maths::Vector3::Right;
    const Maths::Vector3 up = p_cameraRotation * Maths::Vector3::Up;

    return right * (p_mouseDelta.x * worldPerPixel) - up * (p_mouseDelta.y * worldPerPixel);
}

Maths::Vector3 GetSceneCameraZoomDelta(
    const Maths::Vector3& p_cameraForward,
    const float p_mouseWheelDelta,
    const float p_focusDistance)
{
    if (p_mouseWheelDelta == 0.0f)
        return Maths::Vector3::Zero;

    const float distance = ClampFocusDistance(p_focusDistance);
    const float maxForwardStep = std::max(0.0f, distance - kMinimumFocusDistance);
    float step = distance * kZoomDistanceFractionPerWheelStep * p_mouseWheelDelta;
    if (step > 0.0f)
        step = std::min(step, maxForwardStep);

    return Maths::Vector3::Normalize(p_cameraForward) * step;
}
}
