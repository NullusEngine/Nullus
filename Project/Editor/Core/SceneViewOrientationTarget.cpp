#include "Core/SceneViewOrientationTarget.h"

#include <utility>

namespace NLS::Editor
{
SceneViewOrientationTarget::SceneViewOrientationTarget(Maths::Quaternion rotation, bool orthographic,
    bool rotationLocked, AlignHandler align, LockHandler lock, ProjectionHandler projection)
    : m_rotation(rotation), m_orthographic(orthographic), m_rotationLocked(rotationLocked),
      m_align(std::move(align)), m_lock(std::move(lock)), m_projection(std::move(projection))
{
}

void SceneViewOrientationTarget::AlignTo(const SceneViewOrientationPart part, const bool alternate, const bool doubleClick) const
{
    if (m_align) m_align(part, alternate, doubleClick);
}

void SceneViewOrientationTarget::SetRotationLocked(const bool locked) const
{
    if (m_lock) m_lock(locked);
}

void SceneViewOrientationTarget::TogglePerspective() const
{
    if (m_projection) m_projection();
}
}
