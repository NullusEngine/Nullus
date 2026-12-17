#include "UI/Events/KeyboardManipulator.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
KeyboardManipulator::KeyboardManipulator() = default;

KeyboardManipulator::~KeyboardManipulator()
{
    Detach();
}

void KeyboardManipulator::Detach()
{
    if (m_target != nullptr)
    {
        for (const auto handle : m_handles)
            m_target->RemoveEventCallback(handle);
    }
    m_handles.clear();
    m_target = nullptr;
}

void KeyboardManipulator::AttachHandlers(UIElement& element)
{
    m_target = &element;
    m_handles.push_back(element.AddEventCallback(UIEventClass::KeyDown,
        [this](EventBase& event) { OnKeyDown(static_cast<KeyboardEventBase&>(event)); }, false));
    m_handles.push_back(element.AddEventCallback(UIEventClass::KeyUp,
        [this](EventBase& event) { OnKeyUp(static_cast<KeyboardEventBase&>(event)); }, false));
}

bool KeyboardManipulator::ShouldProcessKey(const KeyboardEventBase& event) const
{
    return m_target != nullptr && event.GetTarget() == m_target;
}

void KeyboardManipulator::OnKeyDown(KeyboardEventBase& event)
{
    (void)event;
}

void KeyboardManipulator::OnKeyUp(KeyboardEventBase& event)
{
    (void)event;
}
}
