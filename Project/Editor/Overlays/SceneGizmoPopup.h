#pragma once

#include <Math/Rect.h>
#include <Math/Vector2.h>
#include <functional>
#include <string>

namespace NLS::UI
{
class UIElement;
}

namespace NLS::Editor
{
struct EditorSceneViewSettingsObject;

/// @brief Searchable visibility controls for the current Scene View.
class SceneGizmoPopup
{
public:
    inline static const Maths::Vector2 Size{264, 212};

    /// @brief Builds the settings and filtered icon and gizmo columns.
    /// @param body Canvas popup body.
    /// @param bounds Available local space.
    /// @param settings Live Scene View preferences.
    /// @param changed Requests a redraw and optionally saves the preferences.
    void Build(UI::UIElement& body, Maths::Rect bounds, EditorSceneViewSettingsObject& settings,
               const std::function<void(bool)>& changed);

private:
    std::string m_query;
};
} // namespace NLS::Editor
