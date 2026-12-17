#pragma once

#include "Overlays/Overlay.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/ToolSettingsOverlay.generated.h"

namespace NLS::Editor
{
class SceneView;

/// @brief Exposes pivot and transform space settings independently of the active tool strip.
CLASS(ToolSettingsOverlay, Overlay(SceneView, "Tool Settings",
                                   displayName = "Tool Settings",
                                   defaultDockZone = TopToolbar,
                                   defaultDockPosition = Top,
                                   defaultDockIndex = 0,
                                   defaultLayout = HorizontalToolbar,
                                   defaultSize = {59, 22},
                                   priority = ToolSettings,
                                   group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    using ReflectionBase = Overlay;

    /// @brief Creates an unbound overlay for the reflection factory.
    ToolSettingsOverlay() = default;

    /// @brief Binds the controls to the owning Scene View.
    /// @param panel Candidate window.
    /// @param attribute Reflected placement and display settings.
    /// @return Whether the window supplies scene tools.
    bool Initialize(UI::Panel & panel, const NLS::meta::OverlayAttribute& attribute) override;
    /// @brief Reports whether the scene can retain this overlay between frames.
    /// @return True when the scene tracks the inputs used by this overlay.
    [[nodiscard]] bool CanRetainContent() const override
    {
        return true;
    }

    /// @brief Gets the default toolbar orientation.
    /// @return The horizontal axis.
    OverlayToolbarAxis GetToolbarAxis() const override
    {
        return OverlayToolbarAxis::Horizontal;
    }

    /// @brief Creates controls for the current gizmo state.
    /// @param frame Available content area.
    /// @return Icon buttons for toggling handle position and orientation.
    std::vector<std::unique_ptr<UI::UIElement>> CreateToolbarItems(const OverlayFrame& frame) override;

private:
    SceneView* m_view = nullptr;
};
} // namespace NLS::Editor
