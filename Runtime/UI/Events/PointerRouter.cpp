#include "UI/Events/PointerRouter.h"

namespace NLS::UI
{
PointerRouter::PointerRouter() = default;
PointerRouter::~PointerRouter() = default;

void PointerRouter::SetRoot(UIElement& root)
{
    m_focus.m_router.SetRoot(&root);
    m_gesture = {};
}

UIInputRouter& PointerRouter::RouterFor(UIElement& root)
{
    if (m_focus.m_router.GetRoot() != &root)
        SetRoot(root);
    return m_focus.m_router;
}

void PointerRouter::Reset()
{
    m_focus.m_router.Clear();
    m_gesture = {};
    m_pressedPointerId = 0u;
}

UIElement* PointerRouter::GetPressed() const
{
    const auto& presses = m_focus.m_router.m_pointerDownTargets;
    const auto found = presses.find(m_pressedPointerId);
    return found != presses.end() ? found->second.element : nullptr;
}

UIElement* PointerRouter::OnScroll(UIElement& root, const Maths::Vector2 position, const float wheel, const uint32_t pointerId)
{
    if (wheel == 0.0f)
        return nullptr;
    UIEvent event;
    event.type = UIEventType::Scroll;
    event.position = position;
    event.wheel = wheel;
    event.pointerId = pointerId;
    event.device = UIInputDevice::Mouse;
    RouterFor(root).DispatchScrollEvent(event);
    return event.consumed ? event.currentTarget : nullptr;
}

PointerOutcome PointerRouter::OnPointerMove(UIElement& root, const Maths::Vector2 position, const uint32_t pointerId)
{
    auto& router = RouterFor(root);
    const auto* previous = GetHovered();
    router.DispatchPointer(UIEventType::PointerMove, position, pointerId, {}, 0u, 0u, UIInputDevice::Mouse);
    return {GetHovered(), GetPressed(), false, previous != GetHovered()};
}

PointerOutcome PointerRouter::OnPointerDown(UIElement& root, const Maths::Vector2 position, const uint32_t pointerId)
{
    m_pressedPointerId = pointerId;
    m_gesture = {};
    RouterFor(root).DispatchPointer(UIEventType::PointerDown, position, pointerId, {}, 0u, 0u, UIInputDevice::Mouse);
    return {GetHovered(), GetPressed()};
}

PointerOutcome PointerRouter::OnPointerUp(UIElement& root, const Maths::Vector2 position, const uint32_t pointerId)
{
    auto& router = RouterFor(root);
    PointerGesture gesture;
    gesture.released = router.HitTest(position);
    if (const auto pressed = router.m_pointerDownTargets.find(pointerId); pressed != router.m_pointerDownTargets.end())
    {
        gesture.pressed = pressed->second.element;
        const auto travel = position - pressed->second.pressPosition;
        gesture.dragged = travel.x * travel.x + travel.y * travel.y > m_dragThreshold * m_dragThreshold;
    }

    UIInputEvent input;
    input.type = UIEventType::PointerUp;
    input.position = position;
    input.pointerId = pointerId;
    input.device = UIInputDevice::Mouse;
    router.DispatchPointerEvent(input, &gesture.clicked);
    gesture.dropped = gesture.pressed && gesture.released && !gesture.clicked && gesture.pressed != gesture.released;
    m_gesture = gesture;
    return {gesture.released, nullptr, gesture.clicked};
}
} // namespace NLS::UI
