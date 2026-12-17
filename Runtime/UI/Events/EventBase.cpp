#include "UI/Events/EventBase.h"

namespace NLS::UI
{
EventBase::EventBase(const UIEventClass eventClass)
    : m_eventClass(eventClass)
{
}

PointerEventBase::PointerEventBase(const UIEventClass eventClass)
    : EventBase(eventClass)
{
}

MouseEventBase::MouseEventBase(const UIEventClass eventClass)
    : PointerEventBase(eventClass)
{
}

KeyboardEventBase::KeyboardEventBase(const UIEventClass eventClass)
    : EventBase(eventClass)
{
}

ScrollEvent::ScrollEvent()
    : EventBase(UIEventClass::Scroll)
{
}

GeometryChangedEvent::GeometryChangedEvent()
    : EventBase(UIEventClass::GeometryChanged)
{
}

FocusEvent::FocusEvent(const UIEventClass eventClass)
    : EventBase(eventClass)
{
}

NavigationEvent::NavigationEvent()
    : EventBase(UIEventClass::Navigation)
{
}

TooltipEvent::TooltipEvent()
    : EventBase(UIEventClass::Tooltip)
{
}

DragEvent::DragEvent(const UIEventClass eventClass)
    : EventBase(eventClass)
{
}

ImeCompositionEvent::ImeCompositionEvent(const UIEventClass eventClass)
    : EventBase(eventClass)
{
}

WindowMetricsEvent::WindowMetricsEvent(const UIEventClass eventClass)
    : EventBase(eventClass)
{
}

ValueChangeEvent::ValueChangeEvent()
    : EventBase(UIEventClass::Change)
{
}

SubmitEvent::SubmitEvent()
    : EventBase(UIEventClass::Submit)
{
}

CancelEvent::CancelEvent()
    : EventBase(UIEventClass::Cancel)
{
}

UICommandEvent::UICommandEvent(const UIEventClass eventClass, const UICommand command)
    : EventBase(eventClass)
    , m_command(command)
{
}
}
