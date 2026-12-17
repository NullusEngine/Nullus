#pragma once

#include "Overlays/Overlay.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/TransformToolsOverlay.generated.h"

namespace NLS::Editor
{
class SceneView;

/// @brief Scene navigation and transform tools for the Tools panel and toolbar strips.
CLASS(TransformToolsOverlay, Overlay(SceneView, "scene-transform-toolbar",
                                     displayName = "Tools",
                                     defaultDockZone = LeftColumn,
                                     defaultDockPosition = Top,
                                     defaultDockIndex = 0,
                                     defaultLayout = Panel,
                                     defaultSize = {308, 43},
                                     priority = Tools,
                                     group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    using ReflectionBase = Overlay;

    TransformToolsOverlay() = default;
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
    /// @brief Builds the tool row and its object context in panel mode.
    /// @param frame Content area below the title bar.
    /// @return Tool controls sharing the same actions as the docked toolbar.
    std::unique_ptr<UI::UIElement> CreatePanelContent(const OverlayFrame& frame) override;
    std::vector<std::unique_ptr<UI::UIElement>> CreateToolbarItems(const OverlayFrame& frame) override;

private:
    SceneView* m_view = nullptr;
};
} // namespace NLS::Editor
