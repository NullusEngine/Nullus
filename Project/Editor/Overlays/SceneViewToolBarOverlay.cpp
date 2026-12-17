#include "Overlays/SceneViewToolBarOverlay.h"

#include "Panels/SceneView.h"
#include "Icons/Generated/IconIds.generated.h"

#include <algorithm>

bool NLS::Editor::SceneViewToolBarOverlay::Initialize(UI::Panel& panel,
                                                      const NLS::meta::OverlayAttribute& attribute)
{
    auto* view = dynamic_cast<SceneView*>(&panel);
    if (view == nullptr)
        return false;
    m_view = view;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.id = "scene-view-toolbar", .displayName = "View Options", .collapsedLabel = "View", .preferredSize = {211.0f, 22.0f}, .dragHandle = {0.0f, 0.0f, 0.0f, 4.0f}, .icon = std::string(ToolbarView.value)}));
    return true;
}

NLS::Maths::Vector2 NLS::Editor::SceneViewToolBarOverlay::GetPreferredSize(
    const NLS::Maths::Rect viewport) const
{
    return {(std::min)(GetDescriptor().preferredSize.x, viewport.width), GetDescriptor().preferredSize.y};
}

std::unique_ptr<NLS::UI::UIElement> NLS::Editor::SceneViewToolBarOverlay::CreatePanelContent(
    const OverlayFrame& frame)
{
    if (m_view == nullptr)
        return {};
    return m_view->BuildSceneViewToolBarContent(frame.content);
}
