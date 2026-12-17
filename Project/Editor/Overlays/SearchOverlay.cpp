#include "Overlays/SearchOverlay.h"

#include "Panels/SceneView.h"
#include "Icons/Generated/IconIds.generated.h"

bool NLS::Editor::SearchOverlay::Initialize(UI::Panel& panel,
                                            const NLS::meta::OverlayAttribute& attribute)
{
    auto* view = dynamic_cast<SceneView*>(&panel);
    if (view == nullptr)
        return false;
    m_view = view;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.id = "scene-view-search-toolbar", .displayName = "Search", .collapsedLabel = "Search", .preferredSize = {220.0f, 32.0f}, .dragHandle = {0.0f, 0.0f, 0.0f, 4.0f}, .icon = std::string(GlyphSearch.value)}));
    return true;
}

std::unique_ptr<NLS::UI::UIElement> NLS::Editor::SearchOverlay::CreatePanelContent(
    const OverlayFrame& frame)
{
    if (m_view == nullptr)
        return {};
    return m_view->BuildSearchOverlayContent(frame.content);
}
