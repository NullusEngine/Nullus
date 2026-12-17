#include "Overlays/OverlayContainerElement.h"

namespace NLS::Editor
{
OverlayContainerElement::OverlayContainerElement(const OverlayContainerKind kind,
                                                 std::string name, const bool horizontal)
    : UIElement(UI::UIElementType::Panel, std::move(name)), m_kind(kind), m_horizontal(horizontal)
{
    // Only the dynamic panel reserves a continuous surface. Gaps between docked frames
    // must still allow picking and camera gestures in the underlying scene.
    SetInteractive(kind == OverlayContainerKind::DynamicPanel);
    SetFocusable(false);
    switch (kind)
    {
        case OverlayContainerKind::Toolbar:
            AddClass("editor-overlay-toolbar-container");
            AddClass(horizontal ? "editor-overlay-toolbar-container--horizontal" : "editor-overlay-toolbar-container--vertical");
            break;
        case OverlayContainerKind::Column:
            AddClass("editor-overlay-column-container");
            break;
        case OverlayContainerKind::DynamicPanel:
            AddClass("editor-overlay-dynamic-panel-container");
            break;
        case OverlayContainerKind::Floating:
            AddClass("editor-overlay-floating-container");
            break;
    }
}
} // namespace NLS::Editor
