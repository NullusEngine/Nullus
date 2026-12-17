#pragma once

#include "UI/Controls/GenericMenu.h"
#include "UI/Core/UIElement.h"

#include <functional>
#include <string>

namespace NLS::UI
{
// Bridges a GenericMenu into a UIElement tree.
//
// The element fills the popup layer, forwards pointer/wheel/keyboard events to the menu, and paints
// the menu into the panel snapshot. The menu itself is owned by the panel so its hover, submenu and
// scroll state survive a content rebuild; the element is recreated each frame and only references
// it. The surface origin maps local pointer positions and drawing to the menu's coordinate system.
class NLS_UI_API GenericMenuElement final : public UIElement
{
public:
    explicit GenericMenuElement(GenericMenu& menu, std::string name = "generic-menu");
    ~GenericMenuElement() override = default;

    // Called once after Dispatch when the menu closed itself (selection, Escape, outside press).
    void SetClosedHandler(std::function<void()> handler) { m_closed = std::move(handler); }
    // Carries the declaration's state onto the element the reconciler reused. The declaration is
    // destroyed after the reconcile, so nothing on it may be referenced from here on.
    void Synchronize(const GenericMenuElement& declaration);

    /**
     * @brief Positions the popup surface without moving the menu's anchor.
     * @param origin Upper-left corner of the surface in menu coordinates.
     */
    void SetSurfaceOrigin(NLS::Maths::Vector2 origin)
    {
        if (m_surfaceOrigin == origin)
            return;
        m_surfaceOrigin = origin;
        MarkPaintDirtyForElement();
    }
    void Tick();
    void OnPaint(UiPaintContext& context) const override;

protected:
    // The element is the event target itself, so forwarding belongs here. A listener registered in
    // the constructor would capture the declaration element, and the reconciler moves listeners from
    // the rebuilt declaration onto the reused element -- leaving that capture pointing at a
    // destroyed object, which crashed on the next click.
    void OnDefaultAction(UIEvent& event) override;

private:
    void Handle(UIEvent& event);

    GenericMenu* m_menu = nullptr;
    NLS::Maths::Vector2 m_surfaceOrigin{};
    std::function<void()> m_closed;
};
} // namespace NLS::UI
