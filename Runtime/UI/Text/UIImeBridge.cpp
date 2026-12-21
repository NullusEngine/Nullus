#include "UI/Text/UIImeBridge.h"

#include "UI/Panels/DockArea.h"
#include "UI/Panels/DockWindow.h"
#include "UI/Panels/Panel.h"
#include "UI/Panels/PanelView.h"
#include <Windowing/Inputs/PlatformInputBackend.h>
#include <Windowing/Window.h>

#include <cmath>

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

bool UIImeBridge::SyncRect(Windowing::PlatformInputBackend& backend,
                           const UIImeRectMapping& mapping,
                           const std::optional<Maths::Rect> caret)
{
    const auto* state = backend.GetInputSystem().GetWindowState(mapping.window);
    const bool validScale = std::isfinite(mapping.screenPerPoint.x) && std::isfinite(mapping.screenPerPoint.y) && mapping.screenPerPoint.x > 0.0f && mapping.screenPerPoint.y > 0.0f;
    if (!state || !state->focused || !caret || !validScale || caret->width <= 0.0f || caret->height <= 0.0f)
        return backend.ClearTextInputRect(mapping.window, mapping.owner);

    const Maths::Vector2 screenPosition{
        mapping.screenOrigin.x + caret->x * mapping.screenPerPoint.x,
        mapping.screenOrigin.y + caret->y * mapping.screenPerPoint.y};
    return backend.SetTextInputRect(mapping.window, screenPosition, caret->height * mapping.screenPerPoint.y, mapping.owner, mapping.ownerToken);
}

void UIImeBridge::Sync(const Panel& panel, Maths::Vector2 offset) const
{
    auto caret = panel.GetTextInputRect();
    caret.x += offset.x;
    caret.y += offset.y;
    SyncRect(m_backend, {m_id, m_window.GetClientOriginOnScreen(), {m_clientPerPoint, m_clientPerPoint}, &m_window, 0u}, caret);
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
