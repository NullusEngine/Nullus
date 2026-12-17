#pragma once

#include <Math/Rect.h>
#include <Math/Vector2.h>
#include <functional>

namespace NLS::UI
{
class UIElement;
}

namespace NLS::Editor
{
struct EditorSceneViewSettingsObject;
struct EditorViewSettingsObject;

/// @brief Retained settings for the Scene View editor camera.
class SceneCameraPopup
{
public:
    static inline const Maths::Vector2 Size{286, 308};

    /// @brief Adds the lens and navigation fields to a canvas popup.
    /// @param parent Popup body, possibly inside a scroll view.
    /// @param bounds Local content area.
    /// @param scene Scene View user preferences.
    /// @param view Camera movement preferences.
    /// @param perspective Whether the current camera uses a perspective lens.
    /// @param changed Updates the viewport and commits preferences at the end of an edit.
    static void Build(UI::UIElement& parent, Maths::Rect bounds,
                      EditorSceneViewSettingsObject& scene, EditorViewSettingsObject& view,
                      bool perspective, const std::function<void(bool)>& changed);
};
} // namespace NLS::Editor
