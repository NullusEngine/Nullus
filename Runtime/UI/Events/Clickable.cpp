#include "UI/Events/Clickable.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
Clickable::Clickable() = default;

Clickable::Clickable(std::function<void()> onClick)
    : m_onClick(std::move(onClick))
{
}

Clickable::~Clickable()
{
    Detach();
}

void Clickable::Attach(UIElement& element)
{
    Detach();
    m_target = &element;
    m_handles.push_back(element.AddEventCallback(UIEventClass::PointerDown,
        [this](EventBase& event) { OnPointerDown(static_cast<PointerEventBase&>(event)); }, false));
    const auto release = [this](EventBase&)
    { m_pressed = false; };
    m_handles.push_back(element.AddEventCallback(UIEventClass::PointerUp, release, false));
    m_handles.push_back(element.AddEventCallback(UIEventClass::PointerCancel, release, false));
    m_handles.push_back(element.AddEventCallback(UIEventClass::Click, [this](EventBase& event)
                                                 {
        if (auto* click = dynamic_cast<MouseEventBase*>(&event))
            OnClick(*click); },
                                                 false));
}

void Clickable::Detach()
{
    if (m_target != nullptr)
    {
        for (const auto handle : m_handles)
            m_target->RemoveEventCallback(handle);
    }
    m_handles.clear();
    m_target = nullptr;
    m_clickCount = 0u;
    m_pressed = false;
}

void Clickable::OnPointerDown(PointerEventBase& event)
{
    if (m_target == nullptr || !CanStartManipulation(event))
        return;
    m_pressed = true;
    event.requestPointerCapture = true;
    event.PreventDefault();
}

void Clickable::OnClick(MouseEventBase& event)
{
    if (event.GetTarget() != m_target || !CanStartManipulation(event))
        return;
    m_clickCount = event.clickCount;
    event.PreventDefault();
    if (m_onClick)
        m_onClick();
    if (m_clickCount == 2u && m_onDoubleClick)
        m_onDoubleClick();
}
}
