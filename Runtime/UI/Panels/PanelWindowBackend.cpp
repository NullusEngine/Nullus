#include "UI/Panels/PanelWindowBackend.h"
#include "UI/Panels/Panel.h"

namespace NLS::UI
{
PanelWindowBackend::PanelWindowBackend(Panel& panel, const EntityId entityId)
    : m_panel(panel)
    , m_entityId(entityId)
{
}

VisualPanel* PanelWindowBackend::GetPanel()
{
    return m_panel.GetVisualPanel();
}

UIRenderTreeManager& PanelWindowBackend::GetRenderTree()
{
    VisualPanel* panel = m_panel.GetVisualPanel();
    return panel->GetRenderTree();
}

void PanelWindowBackend::SetViewport(const float width, const float height,
    const float dpiScale, const uint64_t frameId)
{
    m_width = width;
    m_height = height;
    m_dpiScale = dpiScale > 0.0f ? dpiScale : 1.0f;
    m_frameId = frameId;
}

bool PanelWindowBackend::Repaint()
{
    if (m_width <= 0.0f || m_height <= 0.0f)
        return false;
    // The panel appends into the snapshot. Keeping the backend snapshot across
    // frames is fine only after removing the previous frame's runs and geometry.
    m_snapshot.ResetGeometry();
    return m_panel.RepaintAt(m_width, m_height, m_frameId, m_snapshot);
}

bool PanelWindowBackend::RepaintCurrentContent()
{
    if (m_width <= 0.0f || m_height <= 0.0f)
        return false;
    m_snapshot.ResetGeometry();
    return m_panel.RepaintExistingContentAt(m_width, m_height, m_frameId, m_snapshot);
}

void PanelWindowBackend::Render(const std::function<void(const UIRenderCommand&)>& visitor)
{
    m_panel.Render(visitor);
}
}
