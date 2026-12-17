#pragma once
#include <Math/Vector3.h>

#include <algorithm>
#include <cmath>

namespace NLS::Editor
{
struct SceneViewCameraMovementLerp
{
    Maths::Vector3 start{};
    Maths::Vector3 target{};
    float elapsed = 0.0f;
    bool active = false;
};

inline float UpdateSceneViewFlySpeed(const float currentSpeed, const float deltaTime, const bool moving,
    const bool acceleration, const float accelerationSpeed)
{
    if (!moving) return 0.0f;
    constexpr float baseSpeed = 9.0f;
    if (!acceleration || !(currentSpeed > 0.0001f)) return baseSpeed;
    return currentSpeed * std::pow(1.0f + std::clamp(accelerationSpeed, 0.1f, 4.0f),
        std::max(0.0f, deltaTime));
}

inline Maths::Vector3 IntegrateSceneViewCameraMovement(Maths::Vector3& velocity, SceneViewCameraMovementLerp& easing,
    const Maths::Vector3& targetVelocity, const float deltaTime, const bool easingEnabled, const float easingDuration)
{
    if (!(deltaTime > 0.0f) || !std::isfinite(deltaTime)) return {};
    if (!easingEnabled)
    {
        velocity = targetVelocity;
        easing = {velocity, targetVelocity, 0.0f, false};
        return velocity * deltaTime;
    }

    const float duration = std::clamp(easingDuration, 0.1f, 2.0f);
    if (!easing.active && velocity == targetVelocity) return velocity * deltaTime;
    if (!easing.active || easing.target != targetVelocity)
        easing = {velocity, targetVelocity, 0.0f, true};

    easing.elapsed = std::min(duration, easing.elapsed + deltaTime);
    const float t = easing.elapsed / duration;
    const float eased = 1.0f - std::pow(1.0f - t, 4.0f);
    velocity = Maths::Vector3::Lerp(easing.start, easing.target, eased);
    if (t >= 1.0f) easing.active = false;
    return velocity * deltaTime;
}

inline Maths::Vector3 IntegrateCameraMovement(Maths::Vector3& velocity,
    const Maths::Vector3& targetVelocity, float deltaTime, bool easing)
{
    if (!(deltaTime > 0.0f) || !std::isfinite(deltaTime)) return {};
    if (!easing)
    {
        velocity = targetVelocity;
        return velocity * deltaTime;
    }
    constexpr float response = 10.0f;
    const float decay = std::exp(-response * deltaTime);
    const auto difference = velocity - targetVelocity;
    const auto displacement = targetVelocity * deltaTime + difference * ((1.0f - decay) / response);
    velocity = targetVelocity + difference * decay;
    return displacement;
}
}
