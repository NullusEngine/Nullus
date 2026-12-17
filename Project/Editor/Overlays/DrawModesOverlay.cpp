#include "Overlays/DrawModesOverlay.h"
#include "Overlays/OverlayCanvas.h"

#include "Panels/SceneView.h"
#include "Overlays/SceneToolbarButton.h"
#include "Icons/Generated/IconIds.generated.h"

namespace NLS::Editor
{
bool DrawModesOverlay::Initialize(UI::Panel& panel, const NLS::meta::OverlayAttribute& attribute)
{
    m_view = dynamic_cast<SceneView*>(&panel);
    if (!m_view)
        return false;
    SetDescriptor(MakeOverlayDescriptor(&attribute, {.collapsedLabel = "Draw", .dragHandle = {0, 0, 0, 4}, .icon = std::string(ToolbarShaded.value)}));
    return true;
}

std::vector<std::unique_ptr<UI::UIElement>> DrawModesOverlay::CreateToolbarItems(const OverlayFrame&)
{
    std::vector<std::unique_ptr<UI::UIElement>> items;
    if (!m_view)
        return items;

    const auto select = [view = m_view](SceneViewDrawMode mode)
    {
        view->SetDrawMode(mode);
        if (view->m_toolbarSettingsDirty)
            view->SaveSceneToolbarSettings();
    };
    const auto toggle = [view = m_view, select]
    {
        select(view->m_drawModeHistory.ToggleTarget(view->GetToolbarState().drawMode));
    };
    const auto open = [this, select](const UI::UIElement& anchor)
    {
        const auto current = m_view->GetToolbarState().drawMode;
        std::vector<OverlayCanvas::MenuAction> rows;
        for (const auto& entry : GetSceneViewDrawModes())
        {
            rows.push_back({entry.label, [select, mode = entry.mode]
                            { select(mode); },
                            entry.mode == current,
                            entry.category});
        }
        GetCanvas()->OpenToolbarMenu(GetDescriptor().id, anchor, std::move(rows));
    };
    const auto mode = m_view->GetToolbarState().drawMode;
    const std::string title = std::string("Debug Draw Mode (") + GetSceneViewDrawModeInfo(mode).label + ")";
    items.push_back(MakeSceneToolbarButton(SceneToolbarGlyph::DrawMode, "draw-mode", title, SceneViewDrawModeHistory::IsDebug(mode), toggle, open));
    return items;
}
} // namespace NLS::Editor
