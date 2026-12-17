#include "Panels/SceneViewRectSelection.h"

#include <algorithm>

namespace NLS::Editor
{
void SceneViewRectSelection::Begin(const NLS::Maths::Vector2 start, const RectSelectionType type)
{
    m_start = start;
    m_current = start;
    m_type = type;
    m_active = true;
    m_dragging = false;
}

void SceneViewRectSelection::Update(const NLS::Maths::Vector2 current)
{
    if (!m_active) return;
    m_current = current;
    m_dragging = IsDrag(m_start, m_current);
}

void SceneViewRectSelection::End()
{
    m_active = false;
    m_dragging = false;
}

void SceneViewRectSelection::Cancel()
{
    End();
}

NLS::Maths::Rect SceneViewRectSelection::GetRect() const
{
    const float x = (std::min)(m_start.x, m_current.x);
    const float y = (std::min)(m_start.y, m_current.y);
    return {x, y, std::abs(m_current.x - m_start.x), std::abs(m_current.y - m_start.y)};
}

bool SceneViewRectSelection::IsDrag(const NLS::Maths::Vector2 start, const NLS::Maths::Vector2 current)
{
    constexpr float kDragThreshold = 2.0f;
    return std::abs(current.x - start.x) > kDragThreshold || std::abs(current.y - start.y) > kDragThreshold;
}

RectSelectionType SceneViewRectSelection::TypeForModifiers(const bool shift, const bool control)
{
    if (control) return RectSelectionType::Subtractive;
    if (shift) return RectSelectionType::Additive;
    return RectSelectionType::Normal;
}
}
