#include "UI/Text/UIImeBridge.h"

#include "UI/Panels/DockArea.h"
#include "UI/Panels/DockWindow.h"
#include "UI/Panels/Panel.h"
#include "UI/Panels/PanelView.h"
#include "UI/Panels/UiViewScale.h"
#include <Windowing/Inputs/PlatformInputBackend.h>
#include <Windowing/Window.h>

namespace NLS::UI
{
UIImeBridge::UIImeBridge(Windowing::PlatformInputBackend& backend, const Windowing::Window& window, float clientPerPoint)
    : m_backend(backend)
    , m_window(window)
    , m_clientPerPoint(clientPerPoint)
    , m_id(backend.FindWindowId(reinterpret_cast<uintptr_t>(window.GetNativeWindowHandle())))
{
}

void UIImeBridge::Clear() const
{
    // A Game view may own the same window's text rectangle during Play.
    m_backend.ClearTextInputRect(m_id, &m_window);
}

void UIImeBridge::Sync(const Panel& panel, Maths::Vector2 offset) const
{
    const auto* state = m_backend.GetInputSystem().GetWindowState(m_id);
    auto caret = panel.GetTextInputRect();
    if (!state || !state->focused || caret.width <= 0.0f || caret.height <= 0.0f)
    {
        Clear();
        return;
    }
    caret.x += offset.x;
    caret.y += offset.y;
    const auto screen = UiViewScale{m_clientPerPoint}.ToClient(caret, m_window.GetClientOriginOnScreen());
    m_backend.SetTextInputRect(m_id, {screen.x, screen.y}, screen.height, &m_window);
}

void UIImeBridge::Sync(const DockArea& area, Maths::Vector2 origin) const
{
    const auto* view = dynamic_cast<const PanelView*>(area.GetSelected());
    if (!view || !area.IsVisible() || !view->GetSourcePanel().IsFocused())
    {
        Clear();
        return;
    }
    const auto& rect = view->GetRect();
    Sync(view->GetSourcePanel(), {rect.x - origin.x, rect.y - origin.y});
}

void UIImeBridge::Sync(const DockWindow& dock) const
{
    const auto& rect = dock.GetRect();
    const Maths::Vector2 origin{rect.x, rect.y};
    if (const auto* maximized = dock.GetMaximizedArea())
        return Sync(*maximized, origin);

    std::vector<DockArea*> areas;
    dock.CollectAreas(areas);
    for (const auto* area : areas)
    {
        if (!area || area->IsNativeSurface() || !area->IsVisible())
            continue;
        const auto* view = dynamic_cast<const PanelView*>(area->GetSelected());
        if (view && view->GetSourcePanel().IsFocused())
            return Sync(*area, origin);
    }
    Clear();
}
} // namespace NLS::UI
