#include "UI/Controls/GenericMenuElement.h"

#include <utility>

namespace NLS::UI
{
GenericMenuElement::GenericMenuElement(GenericMenu& menu, std::string name)
    : UIElement(UIElementType::Panel, std::move(name))
    , m_menu(&menu)
{
    SetInteractive(true);
    SetFocusable(true);
    AddClass("generic-menu-element");
}

void GenericMenuElement::Synchronize(const GenericMenuElement& declaration)
{
    // The menu belongs to the panel that draws it, so the reused element has to follow the
    // declaration's reference; the panel may hand over a different menu instance after a rebuild.
    m_menu = declaration.m_menu;
    m_closed = declaration.m_closed;
    m_surfaceOrigin = declaration.m_surfaceOrigin;
    // The host can advance hover timers or replace the menu between declarations.
    MarkPaintDirtyForElement();
}

void GenericMenuElement::Tick()
{
    if (m_menu == nullptr)
        return;
    const auto depth = m_menu->GetOpenSubmenuCount();
    m_menu->Tick();
    if (m_menu->GetOpenSubmenuCount() != depth)
        MarkPaintDirtyForElement();
}

void GenericMenuElement::OnDefaultAction(UIEvent& event)
{
    Handle(event);
}

void GenericMenuElement::Handle(UIEvent& event)
{
    if (m_menu == nullptr || !m_menu->IsOpen())
        return;

    switch (event.type)
    {
    case UIEventType::PointerMove:
    case UIEventType::PointerDown:
    case UIEventType::PointerUp:
    case UIEventType::Click:
    case UIEventType::Scroll:
    case UIEventType::KeyDown:
    case UIEventType::KeyUp:
    case UIEventType::Cancel:
        break;
    default:
        return;
    }

    UIInputEvent input;
    input.type = event.type;
    if (event.type == UIEventType::Cancel)
    {
        input.type = UIEventType::KeyDown;
        input.keyCode = 27u;
    }
    else
    {
        input.keyCode = event.keyCode;
    }
    input.device = event.device;
    input.position = event.position + m_surfaceOrigin;
    input.wheel = event.wheel;
    input.modifiers = event.modifiers;
    input.clickCount = event.clickCount;
    input.pointerId = event.pointerId;
    if (m_menu->Dispatch(input))
        MarkPaintDirtyForElement();
    if (!m_menu->IsOpen() && m_closed)
        m_closed();
    event.StopPropagation();
}

void GenericMenuElement::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid() || m_menu == nullptr)
        return;
    m_menu->Draw(context.Snapshot(), m_surfaceOrigin);
}
} // namespace NLS::UI
