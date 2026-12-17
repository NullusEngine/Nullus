#include "Panels/SceneViewCameraPreviewRenderer.h"

#include <Rendering/Context/DriverAccess.h>

#include "Core/EditorActions.h"
#include "Core/SceneViewCameraView.h"
#include "Settings/EditorSettings.h"

#include <GameObject.h>
#include <Rendering/Data/FrameInfo.h>
#include <Rendering/FrameGraph/ExternalResourceBridge.h>
#include <Rendering/SceneRendererFactory.h>
#include <SceneSystem/Scene.h>

#include <utility>

namespace NLS::Editor
{
SceneViewCameraPreviewRenderer::SceneViewCameraPreviewRenderer()
{
    m_camera.SetFar(5000.0f);
}

SceneViewCameraPreviewRenderer::~SceneViewCameraPreviewRenderer() = default;

void SceneViewCameraPreviewRenderer::EnsureRenderer()
{
    if (m_renderer != nullptr) return;
    auto* driver = NLS::Render::TryGetLocatedDriver();
    if (driver == nullptr) return;
    m_renderer = Engine::CreateSceneRenderer(*driver);
}

bool SceneViewCameraPreviewRenderer::RenderPreview(const uint16_t width, const uint16_t height, const bool trustSceneRevision)
{
    if (m_scene == nullptr || m_target == nullptr || width == 0 || height == 0) return false;
    if (!ApplySceneCamera(*m_target, m_camera))
        return false;
    m_camera.CacheMatrices(width, height);
    m_fbo.Resize(width, height);
    EnsureRenderer();
    if (m_renderer == nullptr) return false;
    // The main view has ended its frame. The preview reserves its own frame slot and output.
    Engine::BaseSceneRenderer::SceneDescriptor sceneDescriptor{*m_scene};
    sceneDescriptor.trustSceneRenderContentRevision = trustSceneRevision;
    m_renderer->AddDescriptor<Engine::BaseSceneRenderer::SceneDescriptor>(std::move(sceneDescriptor));
    Render::FrameDescriptor descriptor;
    descriptor.renderWidth = width;
    descriptor.renderHeight = height;
    descriptor.camera = &m_camera;
    const auto& clearColor = m_camera.GetClearColor();
    m_fbo.SetOptimizedColorClearValue(clearColor.x, clearColor.y, clearColor.z, 1.0f);
    auto output = m_fbo.GetOrCreateExplicitColorView("Editor.CameraPreview.Output");
    if (!output)
        return false;
    NLS::Render::SetExternalSceneOutputFramebuffer(descriptor, &m_fbo);
    m_renderer->SetLargeSceneSettings(EditorSettings::BuildLargeSceneSettings());
    m_renderer->BeginFrame(descriptor);
    const bool frameActive = m_renderer->IsFrameActive();
    if (frameActive)
        m_renderer->DrawFrame();
    m_renderer->EndFrame();
    if (!frameActive || !m_renderer->WasLastThreadedFramePublished())
        return false;
    m_outputTextureView = std::move(output);
    return true;
}
}
