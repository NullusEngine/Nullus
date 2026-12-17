#include <Utils/PathParser.h>

#include <Rendering/Debug/DebugDrawPass.h>
#include <Rendering/Debug/DebugDrawService.h>
#include <Components/TransformComponent.h>
#include <Components/LightComponent.h>
#include <Components/MeshFilter.h>
#include <Engine/Rendering/SceneRendererFactory.h>

#include "Core/EditorActions.h"
#include "Panels/AssetView.h"
#include "Settings/EditorSettings.h"
#include "Rendering/EditorDefaultResources.h"
#include "Rendering/GridRenderPass.h"
using namespace NLS;
using namespace NLS::Editor;

AssetView::~AssetView()
{
    if (m_renderer) m_renderer->DrainPublishedFramesBeforeTeardown();
}

void AssetView::ApplyViewSettings()
{
	const auto& viewSettings = EditorSettings::GetViewSettingsObject();
	m_cameraController.SetSpeed(viewSettings.assetViewCameraSpeed);
	m_gridColor = Maths::Vector3(
		viewSettings.assetViewGrid.r,
		viewSettings.assetViewGrid.g,
		viewSettings.assetViewGrid.b);
	m_camera.SetClearColor(Maths::Vector3(
		viewSettings.assetViewBackground.r,
		viewSettings.assetViewBackground.g,
		viewSettings.assetViewBackground.b));
}

AssetView::AssetView(const std::string& title, bool opened)
    : AViewControllable({.name = title, .identity = "asset-view", .dock = UI::EPanelDock::Center, .opened = opened})
{
}

void AssetView::EnsureRenderer()
{
    if (m_renderer != nullptr)
        return;
    if (!IsSceneRendererAvailable())
        return;

    NLS_LOG_INFO("[Startup] Creating Asset View renderer");
    m_renderer = Engine::CreateSceneRenderer(*EDITOR_CONTEXT(driver));
    SetRequiresRetiredFrameConsumption(true);
    m_renderer->SetDebugDrawService(std::make_unique<Render::DebugDrawService>());

    m_renderer->AddPass<GridRenderPass>("Grid", Render::ERenderPassOrder::First);
    m_renderer->AddPass<Render::DebugDrawPass>("Debug Draw", Render::ERenderPassOrder::Transparent + 2);

    m_camera.SetFar(5000.0f);

    auto& directionalLightGO = m_scene.CreateGameObject("Directional Light");
    directionalLightGO.GetTransform()->SetLocalPosition({0.0f, 10.0f, 0.0f});
    directionalLightGO.GetTransform()->SetLocalRotation(Maths::Quaternion::LookAt({-0.35f, -1.0f, 0.25f}, Maths::Vector3::Up));
    auto directionalLight = directionalLightGO.AddComponent<Engine::LightComponent>();
    directionalLight->SetLightType(Render::ELightType::DIRECTIONAL);
    directionalLight->SetIntensity(0.75f);

    auto& ambientLightGo = m_scene.CreateGameObject("Ambient Light");
    auto ambientLight = ambientLightGo.AddComponent<Engine::LightComponent>();
    ambientLight->SetLightType(Render::ELightType::AMBIENT_SPHERE);
    ambientLight->SetRange(10000.0f);
    ambientLight->SetIntensity(0.1f);

    m_assetActor = &m_scene.CreateGameObject("Asset");
    m_meshFilter = m_assetActor->AddComponent<Engine::MeshFilter>();
    m_modelRenderer = m_assetActor->AddComponent<Engine::MeshRenderer>();

    m_cameraController.LockTargetGameObject(*m_assetActor);

    m_defaultMaterial.SetShader(EDITOR_CONTEXT(shaderManager)[":Shaders/Standard.hlsl"]);
    m_defaultMaterial.Set("u_Diffuse", Maths::Vector4(1.f, 1.f, 1.f, 1.f));
    m_defaultMaterial.Set("u_Shininess", 100.0f);
    m_defaultMaterial.Set<Render::Texture2D*>("u_DiffuseMap", GetEditorDefaultWhiteTexture());

    m_textureMaterial.SetShader(EDITOR_CONTEXT(shaderManager)[":Shaders/Unlit.hlsl"]);
    m_textureMaterial.Set("u_Diffuse", Maths::Vector4(1.f, 1.f, 1.f, 1.f));
    m_textureMaterial.SetBackfaceCulling(false);
    m_textureMaterial.SetBlendable(true);
    m_textureMaterial.Set<Render::Texture2D*>("u_DiffuseMap", GetEditorDefaultWhiteTexture());
}

NLS::Engine::Scene* AssetView::GetScene()
{
	return &m_scene;
}

void AssetView::SetResource(ViewableResource p_resource)
{
	if (auto pval = std::get_if<Render::Mesh*>(&p_resource); pval && *pval)
	{
		SetMesh(**pval);
	}
	else if (auto pval = std::get_if<Render::Texture2D*>(&p_resource); pval && *pval)
	{
		SetTexture(**pval);
	}
    else if (auto pval = std::get_if<Render::Material*>(&p_resource); pval && *pval)
	{
		SetMaterial(**pval);
	}
}

void AssetView::ClearResource()
{
	m_resource = static_cast<Render::Texture2D*>(nullptr);
    if (m_meshFilter != nullptr)
	    m_meshFilter->SetMesh(nullptr);
}

void AssetView::SetTexture(Render::Texture2D& p_texture)
{
    EnsureRenderer();
    if (m_renderer == nullptr)
        return;
    m_resource = &p_texture;
	m_assetActor->GetTransform()->SetLocalRotation(Maths::Quaternion::Identity);
	m_assetActor->GetTransform()->SetLocalScale(Maths::Vector3::One * 3.0f);
	m_meshFilter->SetMesh(EDITOR_CONTEXT(editorResources)->GetMesh("Plane"));
	m_textureMaterial.Set<Render::Texture2D*>("u_DiffuseMap", &p_texture);
	m_modelRenderer->FillWithMaterial(m_textureMaterial);

	m_cameraController.MoveToTarget(*m_assetActor);
}

void AssetView::SetMesh(Render::Mesh& p_mesh)
{
    EnsureRenderer();
    if (m_renderer == nullptr)
        return;
    m_resource = &p_mesh;
    m_assetActor->GetTransform()->SetLocalRotation(Maths::Quaternion::Identity);
    m_assetActor->GetTransform()->SetLocalScale(Maths::Vector3::One);
	m_meshFilter->SetMesh(&p_mesh);
	m_modelRenderer->FillWithMaterial(m_defaultMaterial);

	m_cameraController.MoveToTarget(*m_assetActor);
}

void AssetView::SetMaterial(Render::Material& p_material)
{
    EnsureRenderer();
    if (m_renderer == nullptr)
        return;
    m_resource = &p_material;
    m_assetActor->GetTransform()->SetLocalRotation(Maths::Quaternion::Identity);
    m_assetActor->GetTransform()->SetLocalScale(Maths::Vector3::One);
	m_meshFilter->SetMesh(EDITOR_CONTEXT(editorResources)->GetMesh("Sphere"));
	m_modelRenderer->FillWithMaterial(p_material);

	m_cameraController.MoveToTarget(*m_assetActor);
}

void AssetView::SetOwnedMaterial(std::shared_ptr<Render::Material> material)
{
    if (!material) {ClearResource();return;}
    SetMaterial(*material);
    m_ownedMaterial=std::move(material);
}

const AssetView::ViewableResource& AssetView::GetResource() const
{
	return m_resource;
}
