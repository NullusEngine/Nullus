#include "Core/EditorActions.h"
#include "UI/EditorUiScale.h"

#include "Core/CameraController.h"
#include "Core/CameraMovement.h"
#include "Core/SceneCameraFocus.h"
#include "Core/SceneViewToolbarState.h"
#include "Core/SceneViewOrientation.h"

#include <array>
#include <cmath>
#include <utility>
#include "Shortcuts/EditorShortcutService.h"
#include "Panels/AView.h"

#include <algorithm>

#include <Components/LightComponent.h>
#include <Components/MeshFilter.h>
#include <Components/TransformComponent.h>
#include <Rendering/Geometry/BoundingSphereUtils.h>
#include "ServiceLocator.h"
using namespace NLS;
using namespace NLS::Editor;
namespace
{
CameraController* g_keyboardCamera = nullptr;
uint64_t g_keyboardCameraFrame = 0;

UI::Panel* FocusedEditorPanel()
{
    if (!NLS::Core::ServiceLocator::Contains<EditorActions>()) return nullptr;
    return EDITOR_EXEC(GetPanelsManager()).GetRegistry().GetFocused();
}
}

CameraController::CameraController(
	AView& p_view,
	Render::Camera& p_camera
) : CameraController(p_camera,*EDITOR_CONTEXT(inputManager),*EDITOR_CONTEXT(window))
{
    m_view = &p_view;
    m_camera.SetFov(60.0f);
}

CameraController::CameraController(Render::Camera& camera,
    Windowing::InputManager& input, Windowing::Window& window)
    : m_inputManager(input),m_window(window),m_camera(camera)
{}

CameraController::~CameraController()
{
    if (g_keyboardCamera == this) g_keyboardCamera = nullptr;
    if (IsCameraControlActive() || m_forcedNoMouseCursorChange) ResetMouseInteractionState();
}

void CameraController::SetViewportInputBounds(const Maths::Vector2& minimum,const Maths::Vector2& maximum,bool available)
{
    m_viewportMin = minimum; m_viewportMax = maximum;
    m_hasViewportBounds = available && maximum.x > minimum.x && maximum.y > minimum.y;
    SetViewportHeight(maximum.y-minimum.y);
}

void CameraController::ClearViewportInputBounds()
{
    m_hasViewportBounds = false; m_inputActive = false;
    m_leftMousePressed = false; m_firstMouse = true;
    m_currentMovementSpeed = Maths::Vector3::Zero; m_targetSpeed = Maths::Vector3::Zero;
    if (IsCameraControlActive() || m_forcedNoMouseCursorChange) ResetMouseInteractionState();
}

float GetActorFocusDist(Engine::GameObject& p_gameObject)
{
	float distance = 4.0f;

	if (p_gameObject.IsActive())
	{
		if (p_gameObject.GetComponent<Engine::MeshRenderer>() != nullptr)
		{
			auto* meshFilter = p_gameObject.GetComponent<Engine::MeshFilter>();
			const auto* mesh = meshFilter != nullptr ? meshFilter->ResolveMesh() : nullptr;
			const auto& actorPosition = p_gameObject.GetTransform()->GetWorldPosition();

            if (mesh != nullptr)
            {
                const auto worldBounds = Render::TransformBounds(
                    mesh->GetBounds(),
                    p_gameObject.GetTransform()->GetWorldMatrix());
                const auto halfExtents = worldBounds.size * 0.5f;
                const float boundsRadius = Maths::Vector3::Length(halfExtents);
                const float pivotOffset = Maths::Vector3::Distance(worldBounds.center, actorPosition);
                distance = std::max(distance, (boundsRadius + pivotOffset) * 2.0f);
            }
            else
            {
                distance = std::max(distance, 10.0f);
            }
		}

		for (auto child : p_gameObject.GetChildren())
			distance = std::max(distance, GetActorFocusDist(*child));
	}

	return distance;
}

CameraController* CameraController::GetKeyboardInputTarget()
{
    return g_keyboardCamera && g_keyboardCameraFrame == g_keyboardCamera->m_inputManager.GetInputSystem().GetFrameIndex() ? g_keyboardCamera : nullptr;
}
bool CameraController::IsSceneViewCamera() const { return m_view && m_view->GetIdentity() == "scene-view"; }
bool CameraController::NavigationOwnsInput()
{
    auto* camera = g_keyboardCamera;
    if (!camera || camera->m_inputBlocked || !camera->m_inputManager.HasFocusedWindow()) return false;
    if (camera->IsCameraControlActive()) return true;
    const auto fly = GetEditorInputState(EditorInputAction::CameraFly);
    return fly.pressed && fly.actuated && camera->m_view && camera->m_view->IsMouseHoveringView(EditorUiScale::FromWindow(camera->m_window).ToPoints(camera->m_inputManager.GetMousePosition()));
}
bool CameraController::FocusInputTarget(const Maths::Vector3& angle)
{
    if (IsSceneViewCamera() && angle != Maths::Vector3::Zero)
    {
        if (m_inputBlocked || m_planarNavigation || m_sceneRotationLocked || !m_focusState) return false;
        const std::array axes{Maths::Vector3::Right, Maths::Vector3::Up, Maths::Vector3::Forward,
            -Maths::Vector3::Right, -Maths::Vector3::Up, -Maths::Vector3::Forward};
        const auto index = std::find(axes.begin(), axes.end(), angle);
        if (index == axes.end()) return false;
        AnimateScenePose(m_focusState->focusPoint, GetSceneViewAxisRotation(static_cast<SceneViewOrientationPart>(index - axes.begin())),
            GetSceneViewSize(), IsSceneOrthographicTarget());
        return true;
    }
    auto* target = GetTargetGameObject();
    if (m_inputBlocked || (!target && (!m_focusState || !m_focusState->hasFocus))) return false;
    const auto point = target ? target->GetTransform()->GetWorldPosition() : m_focusState->focusPoint;
    const auto distance = target ? GetActorFocusDist(*target) : m_focusState->focusDistance;
    if (angle == Maths::Vector3::Zero) { MoveToPoint(point, distance); return true; }
    if (m_planarNavigation) return false;
    const auto position = point + angle * distance;
    const auto direction = Maths::Vector3::Normalize(point - position);
    m_camera.SetRotation(Maths::Quaternion::LookAt(direction, std::abs(direction.y) == 1.0f ? Maths::Vector3::Right : Maths::Vector3::Up));
    m_cameraDestinations.push({position, m_camera.GetRotation()});
    if (m_focusState) *m_focusState = {point, distance, true};
    return true;
}

bool CameraController::UpdatePointerState(bool& viewportInputAvailable, bool& mouseOverView)
{
    viewportInputAvailable = mouseOverView = false;
    if (m_inputBlocked)
    {
        ResetMouseInteractionState();
        return false;
    }

    if (!m_inputManager.HasFocusedWindow())
    {
        ResetMouseInteractionState();
        return false;
    }

    const Maths::Vector2 mousePosition = EditorUiScale::FromWindow(m_window).ToPoints(m_inputManager.GetMousePosition());
    if (IsCameraControlActive() && !m_inputManager.GetPlatformBackend().OwnsPointerCapture(this)) ResetNavigationInteractionState();
    viewportInputAvailable = m_view ? m_view->HasViewportImageInputBounds() : m_hasViewportBounds;
    mouseOverView = viewportInputAvailable && (m_view ? m_view->IsMouseHoveringView(mousePosition) :
        mousePosition.x >= m_viewportMin.x && mousePosition.x < m_viewportMax.x &&
        mousePosition.y >= m_viewportMin.y && mousePosition.y < m_viewportMax.y);
    const bool inputActive = mouseOverView && (!m_view || m_inputActive);
    const auto* focusedPanel = FocusedEditorPanel();
    if (inputActive && (!focusedPanel || (!focusedPanel->WantsTextInput() && !focusedPanel->HasPointerCapture())))
    { g_keyboardCamera = this; g_keyboardCameraFrame = m_inputManager.GetInputSystem().GetFrameIndex(); }
    const bool capturingMouse = m_leftMousePressed || IsCameraControlActive();
    const bool shouldProcessMouseState = inputActive || capturingMouse;

    if (IsSceneViewCamera())
        UpdateSceneNavigation(inputActive);
    else if (shouldProcessMouseState)
        UpdateMouseState(inputActive);
    return true;
}

void CameraController::RefreshPointerCaptureAfterUi()
{
    const bool wasNavigating = IsCameraControlActive();
    bool viewportInputAvailable = false, mouseOverView = false;
    if (UpdatePointerState(viewportInputAvailable, mouseOverView) && !wasNavigating && IsCameraControlActive())
        ConsumeSuppressedMouseDelta(EditorUiScale::FromWindow(m_window).ToPoints(m_inputManager.GetMousePosition()));
}

void CameraController::HandleInputs(float p_deltaTime)
{
    HandleInputs(p_deltaTime, true);
}

void CameraController::HandleInputs(float p_deltaTime, const bool handleWheel)
{
    bool viewportInputAvailable = false, mouseOverView = false;
    const bool allowInput = UpdatePointerState(viewportInputAvailable, mouseOverView);
    if (m_scenePose)
    {
        StepScenePose(p_deltaTime);
        return;
    }
    if (!allowInput) return;

	if (!m_cameraDestinations.empty())
	{
		m_currentMovementSpeed = 0.0f;

		while (m_cameraDestinations.size() != 1)
			m_cameraDestinations.pop();

		auto& [destPos, destRotation] = m_cameraDestinations.front();

		float t = m_focusLerpCoefficient * p_deltaTime;

		if (Maths::Vector3::Distance(m_camera.GetPosition(), destPos) <= 0.03f)
		{
			m_camera.SetPosition(destPos);
			m_camera.SetRotation(destRotation);
			m_cameraDestinations.pop();
		}
		else
		{
			m_camera.SetPosition(Maths::Vector3::Lerp(m_camera.GetPosition(), destPos, t));
			m_camera.SetRotation(Maths::Quaternion::Lerp(m_camera.GetRotation(), destRotation, t));
		}
	} 
	else
	{
        if (IsCameraControlActive())
        {
            m_inputManager.PollInfiniteCursorWrap();
            auto pos = EditorUiScale::FromWindow(m_window).ToPoints(m_inputManager.GetMousePosition());

            if (!ConsumeSuppressedMouseDelta(pos))
            {
                bool wasFirstMouse = m_firstMouse;

                if (m_firstMouse)
                {
                    ResetLastMousePosition(pos);
                    m_firstMouse = false;
                }

                Maths::Vector2 mouseOffset = GetEditorInputState(EditorInputAction::CameraLook).value.AsVector2();
                const float maxMouseDeltaPerFrame = m_interactionState == SceneViewCameraInteractionStateId::Fly
                    ? GetMaxLookMouseDeltaPerFrame()
                    : GetMaxPanOrbitMouseDeltaPerFrame();
                if (!IsSceneViewCamera())
                    mouseOffset = ClampMouseDeltaForCameraControl(mouseOffset, maxMouseDeltaPerFrame);

                ResetLastMousePosition(pos);

                if (IsSceneViewCamera())
                    ApplySceneCameraDrag(mouseOffset);
                else if (m_interactionState == SceneViewCameraInteractionStateId::Fly)
                {
                    HandleCameraFPSMouse(mouseOffset, wasFirstMouse);
                }
                else if (m_interactionState == SceneViewCameraInteractionStateId::Orbit)
                {
                    if (auto target = GetTargetGameObject())
                    {
                        HandleCameraOrbit(target->GetTransform()->GetWorldPosition(), mouseOffset, wasFirstMouse);
                    }
                    else if (m_focusState && m_focusState->hasFocus)
                        HandleCameraOrbit(m_focusState->focusPoint,mouseOffset,wasFirstMouse);
                }
                else if (m_interactionState == SceneViewCameraInteractionStateId::Pan)
                {
                    HandleCameraPanning(mouseOffset, wasFirstMouse);
                }
            }
		}

		if (handleWheel && ShouldHandleWheelZoom(viewportInputAvailable, mouseOverView))
		{
			HandleCameraZoom();
		}

		HandleCameraFPSKeyboard(p_deltaTime);
	}
}

void CameraController::MoveToTarget(Engine::GameObject& p_target)
{
    const Maths::Vector3 focusPoint = p_target.GetTransform()->GetWorldPosition();
    const float focusDistance = GetActorFocusDist(p_target);
    MoveToPoint(focusPoint,focusDistance);
}

void CameraController::MoveToPoint(const Maths::Vector3& focusPoint,const float focusDistance)
{
    if (IsSceneViewCamera() && m_focusState)
    {
        AnimateScenePose(focusPoint, m_camera.GetRotation(), GetSceneCameraSizeFromDistance(focusDistance, m_scenePerspectiveFov),
            IsSceneOrthographicTarget());
        return;
    }
    if (m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC)
        m_camera.SetSize(std::max(0.01f, focusDistance * 0.5f));
	m_cameraDestinations.push({
		focusPoint -
		m_camera.GetRotation() *
		Maths::Vector3::Forward *
		focusDistance,
		m_camera.GetRotation()
	});
    if (m_focusState != nullptr)
    {
        *m_focusState = {
            focusPoint,
            focusDistance,
            true
        };
    }
}

void CameraController::ResetMouseInteractionState()
{
    m_leftMousePressed = false;
    ResetNavigationInteractionState();
}

void CameraController::ResetNavigationInteractionState()
{
    const bool ownedCursorControl = IsCameraControlActive() || m_forcedNoMouseCursorChange;
    m_firstMouse = true;
    m_pendingMouseDeltaSuppressionFrames = 0u;
    if (m_forcedNoMouseCursorChange)
    {
        m_forcedNoMouseCursorChange = false;
    }
    if (ownedCursorControl)
    {
        m_inputManager.SetPointerCapture(false, this);
        m_window.SetCursorMode(Cursor::ECursorMode::NORMAL);
    }
    if (const auto restoredCursorShape = m_cursorShapeLease.Release())
        m_window.SetCursorShape(*restoredCursorShape);
    m_sceneNavigationButton.reset();
    m_sceneMiddleClick.reset();
    m_interactionState = SceneViewCameraInteractionStateId::Neutral;
    m_targetSpeed = Maths::Vector3::Zero;
    m_currentMovementSpeed = Maths::Vector3::Zero;
    m_flySpeedTarget = 0.0f;
    m_flyMovementDuration = 0.0f;
    m_sceneMovementEasing = {};
}

void CameraController::ResetLastMousePosition(const Maths::Vector2& p_mousePosition)
{
    m_lastMousePosX = p_mousePosition.x;
    m_lastMousePosY = p_mousePosition.y;
}

void CameraController::SuppressMouseDeltaAfterCursorCapture()
{
    m_pendingMouseDeltaSuppressionFrames = GetLookCaptureSuppressionFrameCount();
    m_firstMouse = true;
    ResetLastMousePosition(EditorUiScale::FromWindow(m_window).ToPoints(m_inputManager.GetMousePosition()));
}

bool CameraController::ConsumeSuppressedMouseDelta(const Maths::Vector2& p_mousePosition)
{
    if (m_pendingMouseDeltaSuppressionFrames == 0u)
        return false;

    ResetLastMousePosition(p_mousePosition);
    --m_pendingMouseDeltaSuppressionFrames;
    if (!IsSceneViewCamera() && m_interactionState == SceneViewCameraInteractionStateId::Fly)
    {
        // Seed the look orientation during the suppressed capture frame, so
        // the next movement is not discarded as another "first" sample.
        HandleCameraFPSMouse({}, true);
        m_firstMouse = false;
    }
    return true;
}

void CameraController::SetSpeed(float p_speed)
{
    if (!IsSceneViewCamera())
    {
        m_cameraMoveSpeed = std::clamp(p_speed, 1.0f, 50.0f);
        return;
    }

    if (!m_hasSceneCameraSpeedSetting || p_speed != m_sceneCameraSpeedSetting)
    {
        m_sceneCameraSpeedSetting = p_speed;
        m_hasSceneCameraSpeedSetting = true;
        const float setting = std::clamp(p_speed, m_minCameraSpeed, m_maxCameraSpeed);
        m_sceneCameraSpeedNormalized = std::clamp(
            (setting - m_minCameraSpeed) / (m_maxCameraSpeed - m_minCameraSpeed), 0.0f, 1.0f);
    }
    m_cameraMoveSpeed = std::lerp(m_minCameraSpeed, m_maxCameraSpeed, m_sceneCameraSpeedNormalized);
}

float CameraController::GetSpeed() const
{
	return m_cameraMoveSpeed;
}

std::optional<float> CameraController::TakeSceneCameraSpeedChange()
{
    if (!std::exchange(m_sceneCameraSpeedChangedByWheel, false)) return std::nullopt;
    return m_cameraMoveSpeed;
}

void CameraController::SetPosition(const Maths::Vector3 & p_position)
{
	m_camera.SetPosition(p_position);
}

void CameraController::SetRotation(const Maths::Quaternion & p_rotation)
{
	m_camera.SetRotation(p_rotation);
}

const Maths::Vector3& CameraController::GetPosition() const
{
	return m_camera.GetPosition();
}

const Maths::Quaternion& CameraController::GetRotation() const
{
	return m_camera.GetRotation();
}

bool CameraController::IsRightMousePressed() const
{
	return m_interactionState == SceneViewCameraInteractionStateId::Fly;
}

bool CameraController::IsMiddleMousePressed() const
{
    return m_interactionState == SceneViewCameraInteractionStateId::Pan ||
        m_interactionState == SceneViewCameraInteractionStateId::Orbit;
}

bool CameraController::IsCameraControlActive() const
{
    return SceneViewCameraInteractionStateMachine::IsNavigationState(m_interactionState);
}

void CameraController::SetFocusState(SceneCameraFocusState* p_focusState)
{
    m_focusState = p_focusState;
}

void CameraController::SetViewportHeight(const float p_viewportHeight)
{
    m_viewportHeight = std::max(1.0f, p_viewportHeight);
}

void CameraController::SetInputActive(const bool p_inputActive)
{
    m_inputActive = p_inputActive;
}

void CameraController::SetInputBlocked(const bool p_inputBlocked)
{
    const bool shouldResetMouseInteraction =
        ShouldResetMouseInteractionForInputBlockChange(m_inputBlocked, p_inputBlocked);
    m_inputBlocked = p_inputBlocked;
    if (shouldResetMouseInteraction)
        ResetMouseInteractionState();
}

bool CameraController::IsInputBlocked() const
{
    return m_inputBlocked;
}

void CameraController::LockTargetGameObject(Engine::GameObject& p_gameObject)
{
	m_lockedGameObject = &p_gameObject;
}

void CameraController::UnLockTargetGameObject()
{
	m_lockedGameObject = nullptr;
}

Engine::GameObject* CameraController::GetTargetGameObject() const
{
	if (m_lockedGameObject)
	{
		return m_lockedGameObject;
	}
    else if (m_view && EDITOR_EXEC(IsAnyGameObjectSelected()))
	{
		return EDITOR_EXEC(GetSelectedGameObject());
	}

	return nullptr;
}

void CameraController::HandleCameraPanning(const Maths::Vector2& p_mouseOffset, bool p_firstMouset)
{
    Maths::Vector3 panDelta;
    if (m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC)
    {
        const float unitsPerPixel = 2.0f * m_camera.GetSize() / std::max(1.0f, m_viewportHeight);
        panDelta = m_camera.transform->GetWorldRight() * (p_mouseOffset.x * unitsPerPixel) -
            m_camera.transform->GetWorldUp() * (p_mouseOffset.y * unitsPerPixel);
    }
    else if (m_focusState != nullptr && m_focusState->hasFocus)
    {
        panDelta = GetSceneCameraPanDelta(
            m_camera.GetRotation(),
            p_mouseOffset,
            m_focusState->focusDistance,
            m_camera.GetFov(),
            m_viewportHeight);
    }
    else
    {
	    auto mouseOffset = p_mouseOffset * m_cameraDragSpeed;
        panDelta = m_camera.transform->GetWorldRight() * mouseOffset.x -
            m_camera.transform->GetWorldUp() * mouseOffset.y;
    }

	m_camera.SetPosition(m_camera.GetPosition() + panDelta);
    if (m_focusState != nullptr)
        *m_focusState = UpdateSceneCameraFocusAfterPan(*m_focusState, panDelta);
}

Maths::Vector3 RemoveRoll(const Maths::Vector3& p_ypr)
{
	Maths::Vector3 result = p_ypr;

	if (result.z >= 179.0f || result.z <= -179.0f)
	{
		result.x += result.z;
		result.y = 180.0f - result.y;
		result.z = 0.0f;
	}

	if (result.x > 180.0f) result.x -= 360.0f;
	if (result.x < -180.0f) result.x += 360.0f;

	return result;
}

void CameraController::HandleCameraOrbit(
    const Maths::Vector3& target,
	const Maths::Vector2& p_mouseOffset,
	bool p_firstMouse
)
{
	auto mouseOffset = p_mouseOffset * m_cameraOrbitSpeed;

	if (p_firstMouse)
	{
		m_ypr = Maths::Quaternion::EulerAngles(m_camera.GetRotation());
		m_ypr = RemoveRoll(m_ypr);
        m_orbitStartOffset = -Maths::Vector3::Forward * Maths::Vector3::Distance(target, m_camera.GetPosition());
	}

	m_ypr.y += -mouseOffset.x;
	m_ypr.x += -mouseOffset.y;
	m_ypr.x = std::max(std::min(m_ypr.x, 90.0f), -90.0f);

    Maths::Transform pivotTransform(target);
	Maths::Transform cameraTransform(m_orbitStartOffset);
	cameraTransform.SetParent(pivotTransform);
	pivotTransform.RotateLocal(Maths::Quaternion(m_ypr));
	m_camera.SetPosition(cameraTransform.GetWorldPosition());
	m_camera.SetRotation(cameraTransform.GetWorldRotation());
    if (m_focusState != nullptr)
    {
        *m_focusState = {
            target,
            Maths::Vector3::Distance(target, m_camera.GetPosition()),
            true
        };
    }
}

void CameraController::HandleCameraZoom()
{
    const float mouseWheel = GetEditorInputState(EditorInputAction::CameraZoom).value.vector.y;
    if (mouseWheel == 0.0f)
        return;
    if (IsSceneViewCamera() && m_interactionState == SceneViewCameraInteractionStateId::Fly)
    {
        m_sceneCameraSpeedNormalized = std::clamp(m_sceneCameraSpeedNormalized + mouseWheel * 0.01f, 0.0f, 1.0f);
        m_cameraMoveSpeed = std::lerp(m_minCameraSpeed, m_maxCameraSpeed, m_sceneCameraSpeedNormalized);
        m_sceneCameraSpeedChangedByWheel = true;
        return;
    }
    if (IsSceneViewCamera() && m_focusState)
    {
        const float size = GetSceneViewSize();
        // Positive wheel input zooms in, so the scene view size must decrease.
        float change = -mouseWheel * 0.015f * size;
        if (std::abs(change) < 0.0001f) change = std::copysign(0.0001f, change);
        const auto pointer = EditorUiScale::FromWindow(m_window).ToPoints(m_inputManager.GetMousePosition());
        const bool towardsPointer = m_planarNavigation != GetEditorInputState(EditorInputAction::SceneSuspendSelection).actuated;
        ChangeSceneZoom(size + change, towardsPointer ? &pointer : nullptr);
        return;
    }

    if (m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC)
    {
        m_camera.SetSize(std::clamp(m_camera.GetSize() * std::exp(-mouseWheel * 0.15f), 0.01f, 100000.0f));
        return;
    }

    const float focusDistance =
        (m_focusState != nullptr && m_focusState->hasFocus)
            ? m_focusState->focusDistance
            : m_focusDistance;
    const Maths::Vector3 zoomDelta = GetSceneCameraZoomDelta(
        m_camera.transform->GetWorldForward(),
        mouseWheel,
        focusDistance);
    m_camera.SetPosition(m_camera.GetPosition() + zoomDelta);
    if (m_focusState != nullptr)
        *m_focusState = UpdateSceneCameraFocusAfterZoom(*m_focusState, m_camera.GetPosition());
}

void CameraController::HandleCameraFPSMouse(const Maths::Vector2& p_mouseOffset, bool p_firstMouse)
{
	auto mouseOffset = p_mouseOffset * m_mouseSensitivity;

	if (p_firstMouse)
	{
		m_ypr = Maths::Quaternion::EulerAngles(m_camera.GetRotation());
		m_ypr = RemoveRoll(m_ypr);
        return;
	}

	m_ypr.y -= mouseOffset.x;
	m_ypr.x += -mouseOffset.y;
	m_ypr.x = std::max(std::min(m_ypr.x, 90.0f), -90.0f);

	m_camera.SetRotation(Maths::Quaternion(m_ypr));
    if (m_focusState != nullptr)
    {
        *m_focusState = UpdateSceneCameraFocusAfterRotation(
            *m_focusState,
            m_camera.GetPosition(),
            m_camera.GetRotation() * Maths::Vector3::Forward);
    }
}

void CameraController::HandleCameraFPSKeyboard(const float deltaTime)
{
    m_targetSpeed = Maths::Vector3::Zero;
    Maths::Vector3 movement = Maths::Vector3::Zero;
    if (!m_planarNavigation && m_interactionState == SceneViewCameraInteractionStateId::Fly &&
        NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
        movement = NLS_SERVICE(EditorShortcutService).GetNavigationValue();

    const float magnitude = Maths::Vector3::Length(movement);
    if (IsSceneViewCamera())
    {
        const bool moving = magnitude > 0.0001f;
        m_flySpeedTarget = UpdateSceneViewFlySpeed(m_flySpeedTarget, deltaTime, moving,
            m_cameraAcceleration, m_cameraAccelerationSpeed);
        if (moving)
        {
            const auto direction = Maths::Vector3::Normalize(movement);
            const bool boost = GetEditorInputState(EditorInputAction::CameraBoost).actuated;
            const float speed = m_flySpeedTarget * m_cameraMoveSpeed * (boost ? m_cameraSpeedModifier : 1.0f);
            m_targetSpeed = (m_camera.transform->GetWorldForward() * direction.z -
                m_camera.transform->GetWorldRight() * direction.x + Maths::Vector3(0, direction.y, 0)) * speed;
        }
    }
    else if (magnitude > 0.0001f)
    {
        const bool boost = GetEditorInputState(EditorInputAction::CameraBoost).actuated;
        const float speed = m_cameraMoveSpeed * (boost ? 2.0f : 1.0f);
        m_targetSpeed = (m_camera.transform->GetWorldForward() * movement.z -
            m_camera.transform->GetWorldRight() * movement.x + Maths::Vector3(0, movement.y, 0)) * speed;
    }

    const auto displacement = IsSceneViewCamera()
        ? IntegrateSceneViewCameraMovement(m_currentMovementSpeed, m_sceneMovementEasing, m_targetSpeed,
            deltaTime, m_cameraEasing, m_cameraEasingDuration)
        : IntegrateCameraMovement(m_currentMovementSpeed, m_targetSpeed, deltaTime, m_cameraEasing);
    m_camera.SetPosition(m_camera.GetPosition() + displacement);
    if (m_focusState != nullptr && Maths::Vector3::Length(displacement) > 0.0f)
        *m_focusState = UpdateSceneCameraFocusAfterPan(*m_focusState, displacement);
}

void CameraController::ApplyInteractionTransition(const SceneViewCameraInteractionTransition& p_transition)
{
    if (p_transition.shouldAcquireCursorControl && !m_forcedNoMouseCursorChange && !m_inputManager.SetPointerCapture(true, this)) return;
    if (p_transition.shouldReleaseCursorControl && m_forcedNoMouseCursorChange)
    {
        m_forcedNoMouseCursorChange = false;
    }

    if (p_transition.shouldDisableInfiniteWrap)
        m_inputManager.SetPointerCapture(false, this);

    if (p_transition.shouldResetTransientMouseState)
    {
        m_firstMouse = true;
        m_pendingMouseDeltaSuppressionFrames = 0u;
    }

    if (p_transition.shouldAcquireCursorControl && !m_forcedNoMouseCursorChange)
    {
        m_cursorShapeLease.CaptureIfNeeded(m_window.GetCursorShape());
        m_forcedNoMouseCursorChange = true;
    }

    if (p_transition.shouldEnableInfiniteWrap)
    {
        m_window.SetCursorMode(Cursor::ECursorMode::NORMAL);
        m_inputManager.SetPointerCapture(true, this);
    }

    if (p_transition.cursorShape.has_value())
    {
        m_window.SetCursorMode(Cursor::ECursorMode::NORMAL);
        m_window.SetCursorShape(*p_transition.cursorShape);
    }

    if (p_transition.shouldReleaseCursorControl)
    {
        if (const auto restoredCursorShape = m_cursorShapeLease.Release())
            m_window.SetCursorShape(*restoredCursorShape);
    }

    if (p_transition.shouldSuppressInitialMouseDelta)
        SuppressMouseDeltaAfterCursorCapture();

    m_interactionState = p_transition.nextState;
}

void CameraController::UpdateMouseState(const bool p_sceneInputAllowed)
{
    using Windowing::EMouseButton;
    using Windowing::EMouseButtonState;

    const bool leftDown = m_inputManager.GetMouseButtonState(EMouseButton::MOUSE_BUTTON_LEFT) == EMouseButtonState::MOUSE_DOWN;

	if (m_inputManager.IsMouseButtonPressed(EMouseButton::MOUSE_BUTTON_LEFT))
    {
        m_leftMousePressed = true;
    }

	if (m_inputManager.IsMouseButtonReleased(EMouseButton::MOUSE_BUTTON_LEFT) || (m_leftMousePressed && !leftDown))
	{
		m_leftMousePressed = false;
		m_firstMouse = true;
	}

    SceneViewCameraInteractionInputSnapshot inputSnapshot;
    inputSnapshot.sceneInputAllowed = p_sceneInputAllowed;
    inputSnapshot.cameraInputBlocked = m_inputBlocked;
    inputSnapshot.windowFocused = m_inputManager.HasFocusedWindow();
    const auto* focusedPanel = FocusedEditorPanel();
    inputSnapshot.wantTextInput = focusedPanel && focusedPanel->WantsTextInput();
    const auto fly = GetEditorInputState(EditorInputAction::CameraFly);
    const auto pan = GetEditorInputState(EditorInputAction::CameraPan);
    const auto orbit = GetEditorInputState(EditorInputAction::CameraOrbit);
    inputSnapshot.altDown = orbit.actuated;
    inputSnapshot.middlePressed = (pan.pressed && pan.actuated) || (orbit.pressed && orbit.actuated);
    inputSnapshot.rightPressed = fly.pressed && fly.actuated;
    inputSnapshot.middleDown = pan.actuated || orbit.actuated;
    inputSnapshot.rightDown = fly.actuated;
    if (m_planarNavigation)
    {
        inputSnapshot.altDown = false;
        inputSnapshot.middlePressed |= inputSnapshot.rightPressed;
        inputSnapshot.middleDown |= inputSnapshot.rightDown;
        inputSnapshot.rightPressed = false;
        inputSnapshot.rightDown = false;
    }
    const auto transition = SceneViewCameraInteractionStateMachine::EvaluateTransition(m_interactionState, inputSnapshot);
    ApplyInteractionTransition(transition);
}

void CameraController::SetSceneNavigationMode(bool viewTool, bool rotationLocked)
{
    m_sceneViewTool = viewTool;
    if (m_sceneRotationLocked != rotationLocked) ResetMouseInteractionState();
    m_sceneRotationLocked = rotationLocked;
}

void CameraController::UpdateSceneNavigation(bool canStart)
{
    using Button = Windowing::EMouseButton;
    using State = SceneViewCameraInteractionStateId;
    using ModeButton = SceneViewNavigationButton;
    constexpr std::array bindings{
        std::pair{Button::MOUSE_BUTTON_MIDDLE, ModeButton::Middle},
        std::pair{Button::MOUSE_BUTTON_RIGHT, ModeButton::Right},
        std::pair{Button::MOUSE_BUTTON_LEFT, ModeButton::Left}};
    const auto queueMiddleClick = [&] {
        const auto& input = m_inputManager.GetInputSystem();
        const auto frame = input.GetFrameIndex();
        if (m_sceneMiddleClickFrame == frame) return;
        m_sceneMiddleClickFrame = frame;
        m_sceneMiddleClick = EditorUiScale::FromWindow(m_window).ToPoints(m_inputManager.GetMousePosition());
    };
    if (GetEditorInputState(EditorInputAction::SceneCancel).pressed)
    {
        ResetMouseInteractionState();
        return;
    }
    if (m_sceneNavigationButton)
    {
        const bool held = m_inputManager.GetMouseButtonState(*m_sceneNavigationButton) == Windowing::EMouseButtonState::MOUSE_DOWN;
        ApplyInteractionTransition(SceneViewCameraInteractionStateMachine::EvaluateCapturedNavigation(
            m_interactionState, State::Neutral, false, held));
        if (!held)
        {
            const auto pointer = EditorUiScale::FromWindow(m_window).ToPoints(m_inputManager.GetMousePosition());
            const auto travel = pointer - m_sceneNavigationPress;
            if (*m_sceneNavigationButton == Button::MOUSE_BUTTON_MIDDLE && !m_sceneNavigationDragged &&
                m_inputManager.IsMouseButtonReleased(Button::MOUSE_BUTTON_MIDDLE) &&
                std::hypot(travel.x, travel.y) <= 2.0f)
                queueMiddleClick();
            m_sceneNavigationButton.reset();
        }
        return;
    }
    const auto* panel = FocusedEditorPanel();
    if (!canStart || (panel && (panel->WantsTextInput() || panel->HasPointerCapture()))) return;
    const bool alt = GetEditorInputState(EditorInputAction::SceneSuspendSelection).actuated;
    const bool ortho = IsSceneOrthographicTarget();
    for (const auto& [button, intent] : bindings)
    {
        if (!m_inputManager.IsMouseButtonPressed(button)) continue;
        if (m_inputManager.GetMouseButtonState(button) != Windowing::EMouseButtonState::MOUSE_DOWN)
        {
            if (button == Button::MOUSE_BUTTON_MIDDLE && m_inputManager.IsMouseButtonReleased(button))
                queueMiddleClick();
            continue;
        }
        const auto requested = ResolveSceneViewNavigation(intent, alt, m_sceneViewTool,
            m_planarNavigation || m_sceneRotationLocked, ortho);
        if (!SceneViewCameraInteractionStateMachine::IsNavigationState(requested)) continue;
        ApplyInteractionTransition(SceneViewCameraInteractionStateMachine::EvaluateCapturedNavigation(
            m_interactionState, requested, true, false));
        if (IsCameraControlActive())
        {
            m_sceneNavigationButton = button;
            m_sceneNavigationPress = EditorUiScale::FromWindow(m_window).ToPoints(m_inputManager.GetMousePosition());
            m_sceneNavigationDragged = false;
            m_sceneMiddleClick.reset();
            FinishSceneLensForNavigation();
            m_cameraDestinations = {};
            m_view->Focus();
        }
        break;
    }
}

std::optional<Maths::Vector2> CameraController::TakeSceneMiddleClick()
{
    return std::exchange(m_sceneMiddleClick, std::nullopt);
}

float CameraController::GetSceneHalfHeight() const
{
    if (m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC) return m_camera.GetSize();
    const float distance = m_focusState && m_focusState->hasFocus ? m_focusState->focusDistance : m_focusDistance;
    return GetSceneCameraHalfHeight(distance, m_camera.GetFov());
}

float CameraController::GetSceneViewAspect() const
{
    if (!m_view || !m_view->HasViewportImageBounds()) return 1.0f;
    const auto minimum = m_view->GetViewportImageMin();
    const auto maximum = m_view->GetViewportImageMax();
    const float width = maximum.x - minimum.x;
    const float height = maximum.y - minimum.y;
    return width > 0.0f && height > 0.0f ? width / height : 1.0f;
}

float CameraController::GetSceneViewSize() const
{
    if (m_focusState && m_focusState->hasSceneViewSize)
        return m_focusState->sceneViewSize;
    const float aspect = GetSceneViewAspect();
    float size = 0.0f;
    if (m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC)
        size = GetSceneCameraSizeFromVerticalSize(m_camera.GetSize(), aspect, true, m_scenePerspectiveFov);
    else
    {
        const float distance = m_focusState && m_focusState->hasFocus ? m_focusState->focusDistance : m_focusDistance;
        const float currentFov = m_scenePerspectiveFov * (1.0f - std::clamp(m_sceneOrthographicAmount, 0.0f, 1.0f));
        size = GetSceneCameraSizeFromDistance(distance, currentFov);
    }
    if (m_focusState)
    {
        m_focusState->sceneViewSize = size;
        m_focusState->hasSceneViewSize = true;
    }
    return size;
}

void CameraController::SetScenePerspectiveLens(const float perspectiveFov)
{
    m_scenePerspectiveFov = std::clamp(perspectiveFov, 1.0f, 179.0f);
    if (!m_scenePose)
        m_camera.SetFov(GetSceneCameraVerticalFov(m_scenePerspectiveFov, GetSceneViewAspect()));
}

bool CameraController::IsSceneOrthographicTarget() const
{
    return m_scenePose ? m_scenePose->endOrthographicAmount > 0.0f
        : m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC;
}

float CameraController::GetSceneOrthographicAmount() const
{
    return m_scenePose ? m_sceneOrthographicAmount : (IsSceneOrthographicTarget() ? 1.0f : 0.0f);
}

void CameraController::AnimateScenePose(Maths::Vector3 pivot, Maths::Quaternion rotation, float sceneViewSize, bool orthographic)
{
    if (!m_focusState || !std::isfinite(sceneViewSize)) return;
    const float startSize = GetSceneViewSize();
    const auto startPivot = m_focusState->focusPoint;
    const float startOrthographicAmount = GetSceneOrthographicAmount();
    ResetMouseInteractionState();
    m_cameraDestinations = {};
    m_scenePose = ScenePoseTransition{startPivot, pivot, m_camera.GetRotation(), rotation,
        startSize, std::clamp(sceneViewSize, 0.0001f, 3.2e34f), startOrthographicAmount, orthographic ? 1.0f : 0.0f};
    StepScenePose(m_cameraEasing ? 0.0f : 1.0f);
}

void CameraController::StepScenePose(float deltaTime)
{
    auto& pose = *m_scenePose;
    pose.elapsed += std::max(0.0f, deltaTime);
    const float progress = std::min(1.0f, pose.elapsed / 0.22f);
    const float blend = progress * progress * (3.0f - 2.0f * progress);
    const auto pivot = Maths::Vector3::Lerp(pose.startPivot, pose.endPivot, blend);
    const auto rotation = Maths::Quaternion::Normalize(Maths::Quaternion::Slerp(pose.startRotation, pose.endRotation, blend));
    const float sceneViewSize = std::lerp(pose.startSize, pose.endSize, blend);
    ApplyScenePoseSample(pivot, rotation, sceneViewSize, std::lerp(pose.startOrthographicAmount, pose.endOrthographicAmount, blend));
    if (progress >= 1.0f) m_scenePose.reset();
}

void CameraController::ApplyScenePoseSample(Maths::Vector3 pivot, Maths::Quaternion rotation, float sceneViewSize, float orthographicAmount)
{
    m_sceneOrthographicAmount = orthographicAmount;
    const auto lens = EvaluateSceneCameraProjection(sceneViewSize, m_scenePerspectiveFov, GetSceneViewAspect(), orthographicAmount);
    m_camera.SetFov(lens.verticalFov);
    m_camera.SetProjectionMode(lens.orthographic ? Render::EProjectionMode::ORTHOGRAPHIC : Render::EProjectionMode::PERSPECTIVE);
    m_camera.SetSize(lens.orthographicSize);
    m_camera.SetRotation(rotation);
    m_camera.SetPosition(pivot - rotation * Maths::Vector3::Forward * lens.distance);
    m_focusState->focusPoint = pivot;
    m_focusState->focusDistance = lens.distance;
    m_focusState->hasFocus = true;
    m_focusState->sceneViewSize = sceneViewSize;
    m_focusState->hasSceneViewSize = true;
}

void CameraController::FinishSceneLensForNavigation()
{
    if (!m_scenePose) return;
    const float sceneViewSize = GetSceneViewSize();
    const bool orthographic = m_camera.GetProjectionMode() == Render::EProjectionMode::ORTHOGRAPHIC;
    m_scenePose.reset();
    ApplyScenePoseSample(m_focusState->focusPoint, m_camera.GetRotation(), sceneViewSize, orthographic ? 1.0f : 0.0f);
}

void CameraController::ChangeSceneZoom(float sceneViewSize, const Maths::Vector2* pointer)
{
    const float previous = GetSceneViewSize();
    const float next = std::clamp(sceneViewSize, 0.0001f, 3.2e34f);
    const auto rotation = m_camera.GetRotation();
    const auto forward = rotation * Maths::Vector3::Forward;
    auto pivot = m_focusState->focusPoint;
    if (pointer && previous > 0.0f)
    {
        const auto origin = m_view->GetViewportImageMin();
        const auto size = m_view->GetViewportImageMax() - origin;
        if (size.x > 0 && size.y > 0)
        {
            const auto ray = BuildSceneViewPlacementRay(m_camera, *pointer - origin, size);
            const float depth = Maths::Vector3::Dot(forward, ray.direction);
            if (depth > 0.0001f)
            {
                const auto mouseAtPivot = ray.origin + ray.direction * (m_focusState->focusDistance / depth);
                pivot += (mouseAtPivot - pivot) * (1.0f - next / previous);
            }
        }
    }
    const float orthographicAmount = GetSceneOrthographicAmount();
    const auto lens = EvaluateSceneCameraProjection(next, m_scenePerspectiveFov, GetSceneViewAspect(), orthographicAmount);
    m_sceneOrthographicAmount = orthographicAmount;
    m_camera.SetFov(lens.verticalFov);
    m_camera.SetProjectionMode(lens.orthographic ? Render::EProjectionMode::ORTHOGRAPHIC : Render::EProjectionMode::PERSPECTIVE);
    m_camera.SetSize(lens.orthographicSize);
    m_camera.SetPosition(pivot - forward * lens.distance);
    m_focusState->focusPoint = pivot;
    m_focusState->focusDistance = lens.distance;
    m_focusState->hasFocus = true;
    m_focusState->sceneViewSize = next;
    m_focusState->hasSceneViewSize = true;
}

void CameraController::ApplySceneCameraDrag(Maths::Vector2 delta)
{
    if (!m_focusState || delta == Maths::Vector2::Zero) return;
    m_sceneNavigationDragged = true;
    using State = SceneViewCameraInteractionStateId;
    const bool fast = GetEditorInputState(EditorInputAction::CameraBoost).actuated;
    switch (m_interactionState)
    {
    case State::Pan:
        HandleCameraPanning(delta * (fast ? 4.0f : 1.0f), false);
        break;
    case State::Zoom:
        ChangeSceneZoom(GetSceneViewSize() * std::exp(std::clamp((delta.x + delta.y) *
            (fast ? 0.009f : 0.003f), -4.0f, 4.0f)));
        break;
    case State::Fly:
    case State::Orbit:
    {
        const auto rotation = RotateSceneCamera(m_camera.GetRotation(), delta);
        const auto forward = rotation * Maths::Vector3::Forward;
        m_camera.SetRotation(rotation);
        if (m_interactionState == State::Orbit)
            m_camera.SetPosition(m_focusState->focusPoint - forward * m_focusState->focusDistance);
        else
            *m_focusState = UpdateSceneCameraFocusAfterRotation(*m_focusState, m_camera.GetPosition(), forward);
        break;
    }
    default: break;
    }
}

void CameraController::SetPlanarNavigation(const bool enabled)
{
    if (m_planarNavigation == enabled) return;
    ResetMouseInteractionState();
    m_planarNavigation = enabled;
    m_cameraDestinations = {};
    m_targetSpeed = Maths::Vector3::Zero;
    m_currentMovementSpeed = Maths::Vector3::Zero;
}
