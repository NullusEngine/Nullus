#include "UI/Events/MouseManipulator.h"

namespace NLS::UI
{
MouseManipulator::MouseManipulator() = default;
MouseManipulator::~MouseManipulator() = default;

void MouseManipulator::Detach()
{
    m_target = nullptr;
}

bool MouseManipulator::CanStartManipulation(const PointerEventBase& event) const
{
    return event.button == 0u;
}
}
