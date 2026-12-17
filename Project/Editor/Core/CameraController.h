#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <queue>

#include <Windowing/Inputs/InputManager.h>
#include <Windowing/Window.h>
#include <Rendering/Entities/Camera.h>

#include "Core/CameraMovement.h"
#include "Core/SceneCameraFocus.h"
#include "Core/SceneViewCameraInteractionStateMachine.h"
#include "Panels/AView.h"

namespace NLS::Editor
{
/**
 * A simple camera controller used to navigate into views
 */
class CameraController
{
public:
    static constexpr uint8_t GetLookCaptureSuppressionFrameCount()
    {
        return 1u;
    }

    static constexpr float GetMaxLookMouseDeltaPerFrame()
    {
        return 64.0f;
    }

    static constexpr float GetMaxPanOrbitMouseDeltaPerFrame()
    {
        return 16.0f;
    }

    static Maths::Vector2 ClampMouseDeltaForCameraControl(const Maths::Vector2& p_mouseOffset, float p_maxDeltaPerFrame)
    {
        return
        {
            std::clamp(p_mouseOffset.x, -p_maxDeltaPerFrame, p_maxDeltaPerFrame),
            std::clamp(p_mouseOffset.y, -p_maxDeltaPerFrame, p_maxDeltaPerFrame)
        };
    }

    static constexpr bool ShouldResetMouseInteractionForInputBlockChange(
        const bool p_wasInputBlocked,
        const bool p_isInputBlocked)
    {
        return !p_wasInputBlocked && p_isInputBlocked;
    }

    static constexpr bool ShouldHandleWheelZoom(
        const bool p_viewportInputAvailable,
        const bool p_mouseOverView)
    {
        return p_viewportInputAvailable && p_mouseOverView;
    }

    /**
     * Constructor
     * @param p_view
     * @param p_camera
     */
    CameraController(
        NLS::Editor::AView& p_view,
        Render::Camera& p_camera);
    CameraController(Render::Camera& camera,
        Windowing::InputManager& input, Windowing::Window& window);
    ~CameraController();
    void SetViewportInputBounds(const Maths::Vector2& minimum, const Maths::Vector2& maximum, bool available = true);
    void ClearViewportInputBounds();

    /**
     * Handle mouse and keyboard inputs
     * @parma p_deltaTime
     */
    void HandleInputs(float p_deltaTime);
    void HandleInputs(float p_deltaTime, bool handleWheel);
    // Reconcile ownership after widgets draw, without moving or zooming twice.
    void RefreshPointerCaptureAfterUi();

    /**
     * Asks the camera to move to the target GameObject
     * @param p_target
     */
    void MoveToTarget(Engine::GameObject& p_target);
    void MoveToPoint(const Maths::Vector3& point, float distance);
    bool FocusInputTarget(const Maths::Vector3& angle = Maths::Vector3::Zero);
    static CameraController* GetKeyboardInputTarget();
    static bool NavigationOwnsInput();
    bool IsSceneViewCamera() const;

    /**
     * Defines the speed of the camera
     * @param p_speed
     */
    void SetSpeed(float p_speed);

    /**
     * Returns the camera speed
     */
    float GetSpeed() const;

    /**
     * Defines the position of the camera
     * @param p_position
     */
    void SetPosition(const Maths::Vector3& p_position);

    /**
     * Defines the rotation of the camera
     * @param p_rotation
     */
    void SetRotation(const Maths::Quaternion& p_rotation);

    /**
     * Returns the position of the camera
     */
    const Maths::Vector3& GetPosition() const;

    /**
     * Returns the position of the camera
     */
    const Maths::Quaternion& GetRotation() const;

    /**
     * Returns true if the right mouse click is being pressed
     */
    bool IsRightMousePressed() const;
    bool IsMiddleMousePressed() const;
    bool IsCameraControlActive() const;
    void ResetMouseInteractionState();
    void SetFocusState(SceneCameraFocusState* p_focusState);
    void SetViewportHeight(float p_viewportHeight);
    void SetInputActive(bool p_inputActive);
    void SetInputBlocked(bool p_inputBlocked);
    bool IsInputBlocked() const;
    void SetPlanarNavigation(bool enabled);
    void SetSceneNavigationMode(bool viewTool, bool rotationLocked);
    void AnimateScenePose(Maths::Vector3 pivot, Maths::Quaternion rotation, float sceneViewSize, bool orthographic);
    float GetSceneHalfHeight() const;
    float GetSceneViewSize() const;
    void SetScenePerspectiveLens(float perspectiveFov);
    std::optional<float> TakeSceneCameraSpeedChange();
    bool IsSceneOrthographicTarget() const;
    float GetSceneOrthographicAmount() const;
    std::optional<Maths::Vector2> TakeSceneMiddleClick();
    bool IsScenePoseAnimating() const { return m_scenePose.has_value(); }
    void SetNavigationOptions(bool easing, bool acceleration, float minSpeed, float maxSpeed,
        float easingDuration, float accelerationSpeed, float speedModifier)
    {
        m_cameraEasing = easing;
        m_cameraAcceleration = acceleration;
        const float previousMinimum = m_minCameraSpeed;
        const float previousMaximum = m_maxCameraSpeed;
        m_minCameraSpeed = std::clamp(minSpeed, 0.01f, 1.98f);
        m_maxCameraSpeed = std::clamp(maxSpeed, m_minCameraSpeed + 0.01f, 2.0f);
        if (m_hasSceneCameraSpeedSetting &&
            (previousMinimum != m_minCameraSpeed || previousMaximum != m_maxCameraSpeed))
            m_cameraMoveSpeed = std::lerp(m_minCameraSpeed, m_maxCameraSpeed, m_sceneCameraSpeedNormalized);
        m_cameraEasingDuration = std::clamp(easingDuration, 0.1f, 2.0f);
        m_cameraAccelerationSpeed = std::clamp(accelerationSpeed, 0.1f, 4.0f);
        m_cameraSpeedModifier = std::clamp(speedModifier, 1.1f, 25.0f);
    }

    /**
     * Lock the target GameObject to the given actor.
     * @note Usefull to force orbital camera or camera focus to target a specific actor
     * @param p_gameObject
     */
    void LockTargetGameObject(Engine::GameObject& p_gameObject);

    /**
     * Removes any locked GameObject
     */
    void UnLockTargetGameObject();

private:
    bool UpdatePointerState(bool& viewportInputAvailable, bool& mouseOverView);
    void ApplyInteractionTransition(const SceneViewCameraInteractionTransition& p_transition);
    void ResetNavigationInteractionState();
    Engine::GameObject* GetTargetGameObject() const;

public:
    // Public read-only access to the locked camera target (used by the camera preview overlay).
    [[nodiscard]] Engine::GameObject* GetLockedGameObject() const { return m_lockedGameObject; }

private:
    void ResetLastMousePosition(const Maths::Vector2& p_mousePosition);
    void SuppressMouseDeltaAfterCursorCapture();
    bool ConsumeSuppressedMouseDelta(const Maths::Vector2& p_mousePosition);
    void HandleCameraPanning(const Maths::Vector2& p_mouseOffset, bool p_firstMouse);
    void HandleCameraOrbit(const Maths::Vector3& target, const Maths::Vector2& p_mouseOffset, bool p_firstMouse);
    void HandleCameraFPSMouse(const Maths::Vector2& p_mouseOffset, bool p_firstMouse);

    void HandleCameraZoom();
    void UpdateSceneNavigation(bool canStart);
    void ApplySceneCameraDrag(Maths::Vector2 delta);
    void StepScenePose(float deltaTime);
    void ApplyScenePoseSample(Maths::Vector3 pivot, Maths::Quaternion rotation, float sceneViewSize, float orthographicAmount);
    float GetSceneViewAspect() const;
    void FinishSceneLensForNavigation();
    void ChangeSceneZoom(float halfHeight, const Maths::Vector2* pointer = nullptr);
    void HandleCameraFPSKeyboard(float p_deltaTime);
    void UpdateMouseState(bool p_sceneInputAllowed);

private:
    Windowing::InputManager& m_inputManager;
    Windowing::Window& m_window;
    NLS::Editor::AView* m_view = nullptr;
    Maths::Vector2 m_viewportMin{}, m_viewportMax{};
    bool m_hasViewportBounds = false;
    Render::Camera& m_camera;
    SceneCameraFocusState* m_focusState = nullptr;

    std::queue<std::tuple<Maths::Vector3, Maths::Quaternion>> m_cameraDestinations;

    bool m_leftMousePressed = false;

    Maths::Vector3 m_targetSpeed;
    Maths::Vector3 m_currentMovementSpeed;

    Maths::Vector3 m_orbitStartOffset;
    bool m_firstMouse = true;
    double m_lastMousePosX = 0.0;
    double m_lastMousePosY = 0.0;
    uint8_t m_pendingMouseDeltaSuppressionFrames = 0u;
    Maths::Vector3 m_ypr;
    float m_mouseSensitivity = 0.12f;
    float m_cameraDragSpeed = 0.03f;
    float m_cameraOrbitSpeed = 0.5f;
    float m_cameraMoveSpeed = 15.0f;
    float m_focusDistance = 15.0f;
    float m_focusLerpCoefficient = 8.0f;
    float m_viewportHeight = 1.0f;
    bool m_inputActive = true;
    bool m_inputBlocked = false;
    bool m_planarNavigation = false;
    bool m_sceneViewTool = false;
    bool m_sceneRotationLocked = false;
    std::optional<Windowing::EMouseButton> m_sceneNavigationButton;
    std::optional<Maths::Vector2> m_sceneMiddleClick;
    std::optional<uint64_t> m_sceneMiddleClickFrame;
    Maths::Vector2 m_sceneNavigationPress{};
    bool m_sceneNavigationDragged = false;
    struct ScenePoseTransition
    {
        Maths::Vector3 startPivot, endPivot;
        Maths::Quaternion startRotation, endRotation;
        float startSize, endSize;
        float startOrthographicAmount, endOrthographicAmount;
        float elapsed = 0.0f;
    };
    std::optional<ScenePoseTransition> m_scenePose;
    float m_scenePerspectiveFov = 60.0f;
    float m_sceneOrthographicAmount = 0.0f;
    bool m_cameraEasing = true;
    bool m_cameraAcceleration = false;
    float m_flySpeedTarget = 0.0f;
    float m_flyMovementDuration = 0.0f;
    SceneViewCameraMovementLerp m_sceneMovementEasing;
    float m_cameraEasingDuration = 0.4f;
    float m_cameraAccelerationSpeed = 0.8f;
    float m_cameraSpeedModifier = 5.0f;
    float m_sceneCameraSpeedNormalized = 0.5f;
    float m_sceneCameraSpeedSetting = 1.0f;
    bool m_hasSceneCameraSpeedSetting = false;
    bool m_sceneCameraSpeedChangedByWheel = false;
    float m_minCameraSpeed = 0.01f;
    float m_maxCameraSpeed = 2.0f;
    bool m_forcedNoMouseCursorChange = false;
    SceneViewCameraCursorShapeLease m_cursorShapeLease;
    SceneViewCameraInteractionStateId m_interactionState = SceneViewCameraInteractionStateId::Neutral;

    Engine::GameObject* m_lockedGameObject = nullptr;
};
} // namespace NLS::Editor
