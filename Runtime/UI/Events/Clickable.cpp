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
    m_handles.push_back(element.AddEventCallback(UIEventClass::PointerUp,
        [this](EventBase& event) { OnPointerUp(static_cast<PointerEventBase&>(event)); }, false));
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

void Clickable::OnPointerUp(PointerEventBase& event)
{
    if (m_target == nullptr || !m_pressed)
        return;

    m_pressed = false;
    event.requestPointerCapture = false;
    if (event.GetTarget() != m_target && m_target->HitTest(event.position) == nullptr)
        return;

    const auto now = std::chrono::steady_clock::now();
    if (m_clickCount > 0u && now - m_lastClick <= std::chrono::duration<double>(m_doubleClickSeconds))
        ++m_clickCount;
    else
        m_clickCount = 1u;
    m_lastClick = now;

    event.PreventDefault();
    if (m_onClick)
        m_onClick();
    if (m_clickCount == 2u && m_onDoubleClick)
        m_onDoubleClick();
}
}
