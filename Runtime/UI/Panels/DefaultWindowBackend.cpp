#include "UI/Panels/DefaultWindowBackend.h"

namespace NLS::UI
{
DefaultWindowBackend::DefaultWindowBackend(const EntityId entityId)
    : m_entityId(entityId)
{
}

void DefaultWindowBackend::SetRoot(std::unique_ptr<UIElement> root, const bool refreshDeclaredListeners)
{
    m_panel.SetRoot(std::move(root), refreshDeclaredListeners);
}

void DefaultWindowBackend::SetSettings(const PanelSettings& settings)
{
    m_panel.SetSettings(settings);
}

void DefaultWindowBackend::SetViewport(const float width, const float height,
    const float dpiScale, const uint64_t frameId)
{
    m_panel.SetSettings({ width, height, dpiScale, frameId });
}

bool DefaultWindowBackend::Repaint()
{
    // The backend owns one snapshot across frames. BuildFrame appends into the
    // supplied snapshot, so the previous frame has to be cleared first.
    m_snapshot.ResetGeometry();
    return m_panel.BuildFrame(m_snapshot);
}

void DefaultWindowBackend::Render(const std::function<void(const UIRenderCommand&)>& visitor)
{
    m_panel.GetRenderTree().Render(visitor);
}
}
