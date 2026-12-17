
#include "Panels/AViewControllable.h"
#include "Rendering/DebugSceneRenderer.h"
#include "Rendering/GridRenderPass.h"
#include "Core/EditorActions.h"
using namespace NLS;
using namespace NLS::Editor;
const Maths::Vector3 kDefaultGridColor{ 0.176f, 0.176f, 0.176f };
const Maths::Vector3 kDefaultClearColor{ 0.098f, 0.098f, 0.098f };
const Maths::Vector3 kDefaultCameraPosition{ -10.0f, 3.0f, 10.0f };
const Maths::Quaternion kDefaultCameraRotation({ 0.0f, 135.0f, 0.0f });

AViewControllable::AViewControllable(UI::PanelSpec spec)
    : AView(std::move(spec)), m_camera(&camTrans),
	m_cameraController(*this, m_camera)
{
	ResetCameraTransform();
	ResetGridColor();
	ResetClearColor();
	m_camera.SetFrustumGeometryCulling(true);
}

void AViewControllable::Update(float p_deltaTime)
{
	ApplyViewSettings();
	m_cameraController.HandleInputs(p_deltaTime);
	AView::Update(p_deltaTime);
}

void AViewControllable::InitFrame()
{
	AView::InitFrame();

	m_renderer->AddDescriptor<GridRenderPass::GridDescriptor>({
		m_gridColor,
		m_camera.GetPosition()
	});
}

void AViewControllable::ResetCameraTransform()
{
	if (m_camera.transform)
	{
		m_camera.transform->SetWorldPosition(kDefaultCameraPosition);
		m_camera.transform->SetWorldRotation(kDefaultCameraRotation);
	}
}

CameraController& AViewControllable::GetCameraController()
{
	return m_cameraController;
}

NLS::Render::Camera* AViewControllable::GetCamera()
{
	return &m_camera;
}

void AViewControllable::ResetGridColor()
{
	m_gridColor = kDefaultGridColor;
}

void AViewControllable::ResetClearColor()
{
	m_camera.SetClearColor(kDefaultClearColor);
}
