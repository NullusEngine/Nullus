#include "UI/Events/ContextualMenuManipulator.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
ContextualMenuManipulator::ContextualMenuManipulator(MenuBuilder builder)
    : m_builder(std::move(builder))
{
}

ContextualMenuManipulator::~ContextualMenuManipulator()
{
    Detach();
}

void ContextualMenuManipulator::Attach(UIElement& element)
{
    Detach();
    m_target = &element;
    m_handle = element.AddEventCallback(UIEventClass::ContextClick, [this](EventBase& event)
    {
        event.PreventDefault();
        if (m_builder && m_target != nullptr)
            m_builder(*m_target);
    }, false);
}

void ContextualMenuManipulator::Detach()
{
    if (m_target != nullptr && m_handle != 0u)
        m_target->RemoveEventCallback(m_handle);
    m_handle = 0u;
    m_target = nullptr;
}
}
