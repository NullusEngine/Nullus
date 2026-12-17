#pragma once

#include "Overlays/Overlay.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/SceneViewToolBarOverlay.generated.h"

namespace NLS::Editor
{
class SceneView;

// The SceneView View Options toolbar. Placement, drag, collapse, right-click menu and
// persistence are owned by OverlayCanvas; this type only supplies the retained content.
CLASS(SceneViewToolBarOverlay, Overlay(SceneView, "scene-view-toolbar",
                                       displayName = "View Options",
                                       defaultDockZone = TopToolbar,
                                       defaultDockPosition = Bottom,
                                       defaultDockIndex = 0,
                                       defaultLayout = HorizontalToolbar,
                                       defaultSize = {211, 22},
                                       priority = ViewOptions,
                                       group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    using ReflectionBase = Overlay;

    SceneViewToolBarOverlay() = default;
    bool Initialize(UI::Panel & panel, const NLS::meta::OverlayAttribute& attribute) override;
    /// @brief Reports whether the scene can retain this overlay between frames.
    /// @return True when the scene tracks the inputs used by this overlay.
    [[nodiscard]] bool CanRetainContent() const override
    {
        return true;
    }
    Maths::Vector2 GetPreferredSize(Maths::Rect viewport) const override;
    std::unique_ptr<UI::UIElement> CreatePanelContent(const OverlayFrame& frame) override;

private:
    SceneView* m_view = nullptr;
};
} // namespace NLS::Editor
