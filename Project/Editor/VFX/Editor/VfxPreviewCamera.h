#pragma once

#include <array>
#include <memory>
#include <Rendering/Entities/Camera.h>
#include <Rendering/EditorGridRenderer.h>
#include <VFX/ParticleBounds.h>
#include "Core/CameraController.h"

namespace NLS::Editor
{
// Adapts the shared editor camera to particle render and simulation snapshots.
class VfxPreviewCamera final
{
public:
    VfxPreviewCamera();
    ~VfxPreviewCamera();
    Render::Camera& Camera() { return m_camera; }
    const Render::Camera& Camera() const { return m_camera; }
    const SceneCameraFocusState& FocusState() const { return m_focus; }
    CameraController* Controller() const { return m_controller.get(); }
    // `inputBlocked` is the host's answer to "is a text field taking the keyboard", which used to be read from
    // ImGui. It is a parameter now because the retained host is the one that knows.
    void HandleInputs(const Maths::Vector2& minimum, const Maths::Vector2& maximum, float deltaTime,
        bool inputAvailable, bool inputBlocked);
    void SuspendInputs();
    bool IsNavigating() const;
    void Focus(const std::array<float, 3>& center, float radius);
    void ResetFocus();
    std::array<float, 3> Position() const;
    std::array<float, 16> ViewProjection(uint32_t width, uint32_t height) const;
    NLS::VFX::SpriteView MakeView(uint32_t width, uint32_t height) const;
    NLS::VFX::CameraContext MakeContext(uint32_t width, uint32_t height) const;
private:
    Maths::Transform m_transform;
    mutable Render::Camera m_camera{&m_transform};
    SceneCameraFocusState m_focus{{0, 0, 0}, 15, true};
    std::unique_ptr<CameraController> m_controller;
};
}
