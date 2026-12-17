#pragma once

#include "Overlays/Overlay.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/DrawModesOverlay.generated.h"

namespace NLS::Editor
{
class SceneView;

// The SceneView Draw Modes toolbar. It was previously a dropdown inside View Options; it is
// its own overlay so the two can be docked, hidden and ordered independently.
CLASS(DrawModesOverlay, Overlay(SceneView, "scene-view-camera-mode-toolbar",
                                displayName = "Draw Modes",
                                defaultDockZone = TopToolbar,
                                defaultDockPosition = Bottom,
                                defaultDockIndex = 1,
                                defaultLayout = HorizontalToolbar,
                                defaultSize = {40, 22},
                                priority = DrawModes,
                                group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    using ReflectionBase = Overlay;

    DrawModesOverlay() = default;
    bool Initialize(UI::Panel & panel, const NLS::meta::OverlayAttribute& attribute) override;
    /// @brief Reports whether the scene can retain this overlay between frames.
    /// @return True when the scene tracks the inputs used by this overlay.
    [[nodiscard]] bool CanRetainContent() const override
    {
        return true;
    }
    OverlayToolbarAxis GetToolbarAxis() const override
    {
        return OverlayToolbarAxis::Horizontal;
    }
    std::vector<std::unique_ptr<UI::UIElement>> CreateToolbarItems(const OverlayFrame& frame) override;

private:
    SceneView* m_view = nullptr;
};
} // namespace NLS::Editor
