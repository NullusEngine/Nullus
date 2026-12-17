#pragma once

#include <Math/Rect.h>
#include <Math/Vector2.h>

#include <vector>

namespace NLS::Editor
{
// One hot control owns the left button: it either picks
// a single object on release or continuously updates a rectangle selection while dragging.
enum class RectSelectionType : unsigned char
{
    Normal,
    Additive,
    Subtractive
};

class SceneViewRectSelection
{
public:
    void Begin(NLS::Maths::Vector2 start, RectSelectionType type);
    void Update(NLS::Maths::Vector2 current);
    void End();
    void Cancel();
    [[nodiscard]] bool IsActive() const { return m_active; }
    [[nodiscard]] bool IsDragging() const { return m_dragging; }
    [[nodiscard]] RectSelectionType GetType() const { return m_type; }
    [[nodiscard]] NLS::Maths::Vector2 GetStart() const { return m_start; }
    [[nodiscard]] NLS::Maths::Rect GetRect() const;

    // A release without movement is a click: it picks instead of box-selecting.
    static bool IsDrag(NLS::Maths::Vector2 start, NLS::Maths::Vector2 current);
    // Shift adds, Control subtracts.
    static RectSelectionType TypeForModifiers(bool shift, bool control);

private:
    NLS::Maths::Vector2 m_start{};
    NLS::Maths::Vector2 m_current{};
    RectSelectionType m_type = RectSelectionType::Normal;
    bool m_active = false;
    bool m_dragging = false;
};
}
