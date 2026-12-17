#pragma once

#include "Overlays/Overlay.h"
#include "Reflection/RuntimeMetaProperties.h"
#include "Project/Editor/Overlays/SearchOverlay.generated.h"

namespace NLS::Editor
{
class SceneView;

// The SceneView Search overlay. Hidden by default: it appears in the overlay menu and filters
// the viewport by object name while a query is present.
CLASS(SearchOverlay, Overlay(SceneView, "scene-view-search-toolbar",
                             displayName = "Search",
                             defaultDisplay = false,
                             defaultDockZone = TopToolbar,
                             defaultDockPosition = Bottom,
                             defaultDockIndex = 2,
                             defaultLayout = HorizontalToolbar,
                             defaultSize = {220, 32},
                             priority = Search,
                             group = "--builtin-group"))
final : public Overlay
{
public:
    GENERATED_BODY()

    using ReflectionBase = Overlay;

    SearchOverlay() = default;
    bool Initialize(UI::Panel & panel, const NLS::meta::OverlayAttribute& attribute) override;
    std::unique_ptr<UI::UIElement> CreatePanelContent(const OverlayFrame& frame) override;

private:
    SceneView* m_view = nullptr;
};
} // namespace NLS::Editor
