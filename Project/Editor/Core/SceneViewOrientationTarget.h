#pragma once

#include "Core/SceneViewOrientation.h"
#include <functional>

namespace NLS::Editor
{
class SceneViewOrientationTarget final
{
public:
    using AlignHandler = std::function<void(SceneViewOrientationPart, bool, bool)>;
    using LockHandler = std::function<void(bool)>;
    using ProjectionHandler = std::function<void()>;

    SceneViewOrientationTarget(Maths::Quaternion rotation, bool orthographic, bool rotationLocked,
        AlignHandler align, LockHandler lock, ProjectionHandler projection);

    [[nodiscard]] Maths::Quaternion Rotation() const { return m_rotation; }
    [[nodiscard]] bool Orthographic() const { return m_orthographic; }
    [[nodiscard]] bool RotationLocked() const { return m_rotationLocked; }
    void AlignTo(SceneViewOrientationPart part, bool alternate = false, bool doubleClick = false) const;
    void SetRotationLocked(bool locked) const;
    void TogglePerspective() const;

private:
    Maths::Quaternion m_rotation;
    bool m_orthographic = false;
    bool m_rotationLocked = false;
    AlignHandler m_align;
    LockHandler m_lock;
    ProjectionHandler m_projection;
};
}
