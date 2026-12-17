#pragma once

#include "Overlays/Overlay.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/GridAndSnapOverlay.generated.h"

namespace NLS::Editor
{
class SceneView;

/// @brief Independent grid visualization, absolute grid and incremental snapping controls.
CLASS(GridAndSnapOverlay, Overlay(SceneView, "scene-grid-and-snap-toolbar",
                                  displayName = "Grid and Snap",
                                  defaultDockZone = TopToolbar,
                                  defaultDockPosition = Top,
                                  defaultDockIndex = 1,
                                  defaultLayout = HorizontalToolbar,
                                  defaultSize = {121, 22},
                                  priority = GridAndSnap,
                                  group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    using ReflectionBase = Overlay;

    GridAndSnapOverlay() = default;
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
