#pragma once

#include "Overlays/Overlay.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/OverlayMenuOverlay.generated.h"

namespace NLS::Editor
{
class SceneView;

/// @brief Visibility controls and catalog entry shared by horizontal and vertical toolbars.
CLASS(OverlayMenuOverlay, Overlay(SceneView, "Overlays/OverlayMenu",
                                  displayName = "Overlay Menu",
                                  ussName = "overlay-menu",
                                  defaultDockZone = LeftColumn,
                                  defaultDockPosition = Bottom,
                                  defaultDockIndex = 0,
                                  defaultLayout = HorizontalToolbar,
                                  defaultSize = {46, 24},
                                  priority = Default,
                                  group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    using ReflectionBase = Overlay;

    OverlayMenuOverlay() = default;
    bool Initialize(UI::Panel & panel, const NLS::meta::OverlayAttribute& attribute) override;
    /// @brief Reports whether the scene can retain this overlay between frames.
    /// @return True when the scene tracks the inputs used by this overlay.
    [[nodiscard]] bool CanRetainContent() const override
    {
        return true;
    }
    Maths::Vector2 GetPreferredSize(Maths::Rect viewport) const override;
    /// @brief Returns the preferred orientation when no dock forces an axis.
    /// @return Horizontal for the default lower-left strip.
    OverlayToolbarAxis GetToolbarAxis() const override
    {
        return OverlayToolbarAxis::Horizontal;
    }

    /// @brief Creates all visibility toggles followed by the catalog button.
    /// @param frame Available layout area for the toolbar.
    /// @return Controls in menu priority order.
    std::vector<std::unique_ptr<UI::UIElement>> CreateToolbarItems(const OverlayFrame& frame) override;
};
} // namespace NLS::Editor
