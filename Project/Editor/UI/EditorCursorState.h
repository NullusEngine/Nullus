#pragma once

#include "UI/EditorDragAndDrop.h"
#include <UI/Layout/UICommon.h>
#include <Windowing/Cursor/ECursorShape.h>
#include <optional>

namespace NLS::Editor
{
class CameraController;

/// @brief Resolves a single cursor for all native surfaces in the editor workspace.
class EditorCursorState
{
public:
    /// @brief Tracks the control under the pointer even during a drag or navigation.
    /// @param cursor Current control or splitter cursor.
    void SetHover(UI::UICursor cursor)
    {
        m_hover = cursor;
    }

    /// @brief Sets or releases a camera's navigation cursor.
    /// @param owner Camera that holds or is releasing pointer capture.
    /// @param shape Navigation shape, or no value when capture ends.
    void SetNavigation(const CameraController& owner, std::optional<Cursor::ECursorShape> shape)
    {
        if (!shape && m_owner != &owner)
            return;
        m_owner = shape ? &owner : nullptr;
        m_navigation = shape;
    }

    /// @brief Resolves drag feedback before navigation and normal hover.
    /// @param drag Active drag mode, or no value outside a drag.
    /// @return The standard or custom shape to apply to native windows.
    [[nodiscard]] Cursor::ECursorShape Resolve(std::optional<DragVisualMode> drag) const
    {
        using Shape = Cursor::ECursorShape;
        if (drag)
        {
            switch (*drag)
            {
                case DragVisualMode::Copy:
                    return Shape::COPY;
                case DragVisualMode::Link:
                    return Shape::LINK;
                case DragVisualMode::Move:
                    return Shape::DRAG_MOVE;
                case DragVisualMode::Rejected:
                case DragVisualMode::None:
                    return Shape::NOT_ALLOWED;
            }
        }
        if (m_navigation)
            return *m_navigation;
        switch (m_hover)
        {
            case UI::UICursor::Text:
                return Shape::IBEAM;
            case UI::UICursor::Pointer:
                return Shape::HAND;
            case UI::UICursor::Move:
                return Shape::PAN_VIEW;
            case UI::UICursor::NumericDrag:
                return Shape::SLIDE_ARROW;
            case UI::UICursor::ResizeHorizontal:
                return Shape::HRESIZE;
            case UI::UICursor::ResizeVertical:
                return Shape::VRESIZE;
            case UI::UICursor::NotAllowed:
                return Shape::NOT_ALLOWED;
            case UI::UICursor::Default:
                return Shape::ARROW;
        }
        return Shape::ARROW;
    }

private:
    UI::UICursor m_hover = UI::UICursor::Default;
    const CameraController* m_owner = nullptr;
    std::optional<Cursor::ECursorShape> m_navigation;
};
} // namespace NLS::Editor
