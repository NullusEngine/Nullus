#include "UI/Panels/PanelView.h"

#include "UI/Panels/PanelWindowBackend.h"
#include "UI/Panels/Panel.h"

namespace NLS::UI
{
PanelView::PanelView(Panel& panel, const EntityId entityId)
    : GUIView(panel.GetIdentity(), panel.GetName())
    , m_panel(panel)
{
    SetBackend(std::make_unique<PanelWindowBackend>(m_panel, entityId));
}

UIElement* PanelView::GetHoveredElement() const
{
    return m_panel.GetHoveredElement();
}

bool PanelView::HasActivePointerInteraction() const
{
    return m_panel.HasActivePointerInteraction();
}

bool PanelView::Dispatch(const UIInputEvent& input)
{
    // DockArea performs the global hit test and converts split-leaf input to local coordinates before
    // it reaches a PanelView. Checking the stored global rect here rejects valid clicks in any leaf
    // whose origin is not (0, 0).
    if (GetRect().width <= 0.0f || GetRect().height <= 0.0f)
        return false;
    return m_panel.DispatchAt(input);
}

void PanelView::CancelInput()
{
    m_panel.CancelInputAt();
}

} // namespace NLS::UI
