#include "Core/LauncherWindowBackend.h"

namespace NLS
{
LauncherWindowBackend::LauncherWindowBackend(UI::Panel& panel, Windowing::Window& window,
    const UI::EntityId entityId)
    : UI::PanelWindowBackend(panel, entityId)
    , m_window(window)
{
}

bool LauncherWindowBackend::SyncViewport(const uint64_t frameId)
{
    const auto client = m_window.GetSize();
    const auto framebuffer = m_window.GetFramebufferSize();
    if (client.x <= 0.0f || client.y <= 0.0f || framebuffer.x <= 0.0f || framebuffer.y <= 0.0f)
        return false;

    // Layout runs in logical points; the overlay magnifies by the resolved pixel scale.
    const auto scale = UI::UiViewScale::Resolve(m_window.GetDpiScale(), client.x, framebuffer.x);
    const auto points = scale.ToPoints(client);
    SetViewport(points.x, points.y, scale.pixelsPerPoint, frameId);
    return true;
}

bool LauncherWindowBackend::Repaint()
{
    return SyncViewport(++m_frameCounter) && UI::PanelWindowBackend::Repaint();
}

bool LauncherWindowBackend::RepaintCurrentContent()
{
    return SyncViewport(++m_frameCounter) && UI::PanelWindowBackend::RepaintCurrentContent();
}
} // namespace NLS
