#pragma once

#include "Core/SceneViewToolbarState.h"

#include <cstdint>
#include <optional>

namespace NLS::Engine
{
class GameObject;
class Scene;
} // namespace NLS::Engine

namespace NLS::Editor
{
/// @brief Copies a scene camera's world pose and lens to an editor camera.
/// @param source Camera owner in the scene.
/// @param destination Camera used by the preview or viewport.
/// @return Whether a live transform and camera component were available.
[[nodiscard]] bool ApplySceneCamera(const Engine::GameObject& source, Render::Camera& destination);

/// @brief Preserves the editor camera while the viewport follows a scene camera.
class SceneViewCameraView final
{
public:
    /// @brief Enters the selected camera's viewpoint without retaining its address.
    /// @param source Camera owner in the active scene.
    /// @param camera Scene View's editor camera.
    /// @param focus Current Scene View pivot and distance.
    /// @return Whether the viewpoint was entered.
    [[nodiscard]] bool Enter(const Engine::GameObject& source, Render::Camera& camera, const SceneCameraFocusState& focus);

    /// @brief Follows the active camera, restoring the editor pose when the target disappears.
    /// @param scene Current scene or prefab stage.
    /// @param camera Scene View's editor camera.
    /// @param focus Scene navigation focus to restore on exit.
    void Update(const Engine::Scene* scene, Render::Camera& camera, SceneCameraFocusState& focus);

    /// @brief Restores the pose, lens and focus captured on entry.
    /// @param camera Scene View's editor camera.
    /// @param focus Scene navigation focus.
    void Exit(Render::Camera& camera, SceneCameraFocusState& focus);

    /// @brief Checks whether the view is following a camera.
    /// @return True between successful entry and exit.
    [[nodiscard]] bool Active() const { return m_saved.has_value(); }

private:
    std::optional<SceneViewCameraSnapshot> m_saved;
    int32_t m_targetId = 0;
    float m_fov = 0;
    float m_near = 0;
    float m_far = 0;
};
} // namespace NLS::Editor
