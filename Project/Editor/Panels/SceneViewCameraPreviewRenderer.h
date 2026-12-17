#pragma once

#include <Rendering/Buffers/Framebuffer.h>
#include <Rendering/Entities/Camera.h>

#include <cstdint>
#include <memory>

namespace NLS::Render
{
    class RHITextureView;
}
namespace NLS::Engine
{
    class BaseSceneRenderer;
    class GameObject;
    class Scene;
}

namespace NLS::Editor
{
// Offscreen camera preview. It is deliberately not a panel or a view: it owns only a
// scene renderer, a camera and a framebuffer, and submits exactly one frame per call.
class SceneViewCameraPreviewRenderer final
{
public:
    SceneViewCameraPreviewRenderer();
    ~SceneViewCameraPreviewRenderer();
    SceneViewCameraPreviewRenderer(const SceneViewCameraPreviewRenderer&) = delete;
    SceneViewCameraPreviewRenderer& operator=(const SceneViewCameraPreviewRenderer&) = delete;

    void SetScene(Engine::Scene* scene) { m_scene = scene; }
    void SetTarget(Engine::GameObject* target) { m_target = target; }

    /**
     * @brief Publishes the target camera to the preview texture.
     * @param width Output width in pixels.
     * @param height Output height in pixels.
     * @param trustSceneRevision Whether unchanged scene content can reuse synchronized render proxies.
     * @return True when the renderer published the preview.
     */
    bool RenderPreview(uint16_t width, uint16_t height, bool trustSceneRevision);
    [[nodiscard]] std::shared_ptr<NLS::Render::RHITextureView> GetOutputView() const { return m_outputTextureView; }

private:
    void EnsureRenderer();

    std::unique_ptr<Engine::BaseSceneRenderer> m_renderer;
    NLS::Render::Camera m_camera;
    NLS::Render::Framebuffer m_fbo;
    std::shared_ptr<NLS::Render::RHITextureView> m_outputTextureView;
    Engine::Scene* m_scene = nullptr;
    Engine::GameObject* m_target = nullptr;
};
}
