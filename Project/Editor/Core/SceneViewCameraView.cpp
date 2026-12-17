#include "Core/SceneViewCameraView.h"

#include <Components/CameraComponent.h>
#include <Components/TransformComponent.h>
#include <GameObject.h>
#include <SceneSystem/Scene.h>

namespace NLS::Editor
{
bool ApplySceneCamera(const Engine::GameObject& source, Render::Camera& destination)
{
    if (!source.IsAlive() || source.IsEditorTransient())
        return false;
    const auto* component = source.GetComponent<Engine::CameraComponent>();
    const auto* transform = source.GetTransform();
    if (!component || !transform)
        return false;
    destination.SetPosition(transform->GetWorldPosition());
    destination.SetRotation(transform->GetWorldRotation());
    destination.SetFov(component->GetFov());
    destination.SetSize(component->GetSize());
    destination.SetNear(component->GetNear());
    destination.SetFar(component->GetFar());
    destination.SetProjectionMode(component->GetProjectionMode());
    destination.CacheViewMatrix();
    return true;
}

bool SceneViewCameraView::Enter(const Engine::GameObject& source, Render::Camera& camera, const SceneCameraFocusState& focus)
{
    if (Active())
        return false;
    const auto saved = CaptureSceneViewCamera(camera, focus);
    m_fov = camera.GetFov();
    m_near = camera.GetNear();
    m_far = camera.GetFar();
    if (!ApplySceneCamera(source, camera))
        return false;
    m_targetId = source.GetInstanceID();
    m_saved = saved;
    return true;
}

void SceneViewCameraView::Update(const Engine::Scene* scene, Render::Camera& camera, SceneCameraFocusState& focus)
{
    if (!Active())
        return;
    if (scene)
    {
        for (auto* component : scene->GetFastAccessComponents().cameras)
        {
            const auto* owner = component ? component->gameobject() : nullptr;
            if (owner && owner->GetInstanceID() == m_targetId && ApplySceneCamera(*owner, camera))
                return;
        }
    }
    Exit(camera, focus);
}

void SceneViewCameraView::Exit(Render::Camera& camera, SceneCameraFocusState& focus)
{
    if (!m_saved)
        return;
    RestoreSceneViewCamera(camera, focus, *m_saved);
    camera.SetFov(m_fov);
    camera.SetNear(m_near);
    camera.SetFar(m_far);
    m_saved.reset();
    m_targetId = 0;
}
} // namespace NLS::Editor
