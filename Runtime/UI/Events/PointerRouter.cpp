#include "UI/Events/PointerRouter.h"

#include <string>
#include "UI/Core/UIElement.h"

namespace NLS::UI
{
    namespace
    {
        using NLS::UI::UIElement;
        using NLS::UI::UIEvent;
        using NLS::UI::UIEventPhase;
        using NLS::UI::UIEventType;
        using NLS::UI::UIInputDevice;
        using NLS::Maths::Vector2;

        // A tree is walked target-first for the bubble phase and root-first for capture. Both are
        // bounded by the element count, which is small for a panel; a frame's depth is tens of
        // nodes, not thousands.
        void BuildAncestorChain(UIElement* element, std::vector<UIElement*>& chain)
        {
            chain.clear();
            for (auto* current = element; current != nullptr; current = current->GetParent())
                chain.push_back(current);
        }
    }

    PointerRouter::PointerRouter() = default;
    PointerRouter::~PointerRouter() = default;

    void PointerRouter::Reset()
    {
        // Clear the element's own flags before dropping the pointers, the way UIInputRouter::Clear
        // does (UIInputRouter.cpp:403-411). Dropping the pointer alone leaves the element painting
        // itself as hovered -- SetHovered(false) is what marks it dirty (UIElement.cpp:672-678) --
        // so the two routers would disagree about the same element's highlight.
        //
        // Safe because the only caller clears while the tree that owns these elements is still
        // alive (CorePanelHost::SetRoot, CorePanelHost.cpp:63-66).
        if (m_hovered != nullptr)
            m_hovered->SetHovered(false);
        if (m_pressed != nullptr)
            m_pressed->SetPressed(false);
        m_hovered = nullptr;
        m_pressed = nullptr;
        m_pressedPointerId = 0u;
    }

    bool PointerRouter::Dispatch(UIElement& root, const UIEventType type,
        const NLS::Maths::Vector2 position, const uint32_t pointerId, const bool capturePhase)
    {
        auto* target = root.HitTest(position);
        if (target == nullptr)
            return false;

        // An ancestor chain from the target upward lets the same event run in both directions:
        // capture from the root down to the target, then bubble from the target back up. A
        // container that wants to intercept a child's press uses capture; one that reacts after
        // the child did uses the bubble.
        std::vector<UIElement*> chain;
        BuildAncestorChain(target, chain);

        UIEvent event;
        event.type = type;
        event.target = target;
        event.device = UIInputDevice::Mouse;
        event.position = position;
        event.pointerId = pointerId;

        if (capturePhase)
        {
            for (auto it = chain.rbegin(); it != chain.rend(); ++it)
            {
                event.currentTarget = *it;
                event.phase = (*it == target) ? UIEventPhase::Target : UIEventPhase::Capture;
                (*it)->InvokeEventListeners(event, true);
                if (event.propagationStopped)
                    break;
            }
        }
        else
        {
            for (auto* element : chain)
            {
                event.currentTarget = element;
                event.phase = (element == target) ? UIEventPhase::Target : UIEventPhase::Bubble;
                element->InvokeEventListeners(event, false);
                if (event.propagationStopped)
                    break;
            }

            // The control's own behaviour runs after the listeners and only if nobody prevented it.
            // UIElement holds that behaviour -- a toggle flips, a radio sets, a slider takes the
            // pointer position -- so skipping this call would leave every control inert while the
            // event itself still looked delivered.
            if (!event.defaultPrevented)
            {
                event.currentTarget = target;
                event.phase = UIEventPhase::DefaultAction;
                target->PerformDefaultAction(event);
            }
        }

        return event.consumed;
    }

    NLS::UI::UIElement* PointerRouter::OnScroll(UIElement& root,
        const NLS::Maths::Vector2 position, const float wheel, const uint32_t pointerId)
    {
        if (wheel == 0.0f)
            return nullptr;

        // Walk from the hit element upward and give the first scrollable container the gesture.
        // Nearest-first is what makes nested scrollers work: an inner list scrolls before the
        // panel that contains it.
        auto* target = root.HitTest(position);
        for (auto* element = target; element != nullptr; element = element->GetParent())
        {
            if (element->GetLayout().mode != NLS::UI::UILayoutMode::Scroll)
                continue;

            auto offset = element->GetScrollOffset();
            // A positive wheel value scrolls the content up the screen, which means the view offset
            // grows. Subtracting it instead drove the offset negative, where SetScrollOffset clamps
            // it to zero -- so every downward gesture looked like no gesture at all.
            offset.y = std::max(0.0f, offset.y + wheel);
            element->SetScrollOffset(offset);

            // The container's own listeners still see the event, so a host can observe the gesture
            // while the offset change stays where it belongs.
            UIEvent event;
            event.type = UIEventType::Scroll;
            event.target = element;
            event.currentTarget = element;
            event.phase = UIEventPhase::Target;
            event.device = UIInputDevice::Mouse;
            event.position = position;
            event.wheel = wheel;
            event.pointerId = pointerId;
            element->InvokeEventListeners(event, false);
            return element;
        }

        return nullptr;
    }

    PointerOutcome PointerRouter::OnPointerMove(UIElement& root, const NLS::Maths::Vector2 position,
        const uint32_t pointerId)
    {
        PointerOutcome outcome;
        auto* target = root.HitTest(position);

        // Enter and leave are produced by comparing the element under the pointer with the one it
        // was over last sample. Doing it here rather than in the host means hover state cannot
        // disagree between hosts.
        if (target != m_hovered)
        {
            outcome.hoverChanged = true;
            if (m_hovered != nullptr)
            {
                // The element's own hovered flag has to follow the routing, not just the event.
                //
                // UIElement paints a hovered interactive element brighter, and its flag was only ever set by the
                // engine's own input router -- so through this router a menu or button reported hover events to its
                // listeners and changed nothing on screen. Setting it here is what makes hover visible from either
                // host, which is the point of routing them the same way.
                m_hovered->SetHovered(false);
                UIEvent leave;
                leave.type = UIEventType::HoverLeave;
                leave.target = m_hovered;
                leave.currentTarget = m_hovered;
                leave.device = UIInputDevice::Mouse;
                leave.position = position;
                leave.pointerId = pointerId;
                m_hovered->InvokeEventListeners(leave, false);
            }
            if (target != nullptr)
            {
                target->SetHovered(true);
                UIEvent enter;
                enter.type = UIEventType::HoverEnter;
                enter.target = target;
                enter.currentTarget = target;
                enter.device = UIInputDevice::Mouse;
                enter.position = position;
                enter.pointerId = pointerId;
                target->InvokeEventListeners(enter, false);
            }
            m_hovered = target;
        }

        Dispatch(root, UIEventType::PointerMove, position, pointerId, false);
        outcome.hovered = m_hovered;
        outcome.pressed = m_pressed;
        return outcome;
    }

    PointerOutcome PointerRouter::OnPointerDown(UIElement& root, const NLS::Maths::Vector2 position,
        const uint32_t pointerId)
    {
        PointerOutcome outcome;
        auto* target = root.HitTest(position);

        // Capture goes to the element under the press, so a drag that leaves it keeps reporting
        // to the same element until release. Without capture a slider dragged past its own edge
        // would stop receiving moves.
        m_pressed = target;
        m_pressedPointerId = pointerId;
        m_pressPosition = position;
        // A stale gesture would let a host react to a previous drop, so the gesture is reset on every press.
        m_gesture = PointerGesture {};

        Dispatch(root, UIEventType::PointerDown, position, pointerId, true);
        Dispatch(root, UIEventType::PointerDown, position, pointerId, false);

        outcome.hovered = m_hovered;
        outcome.pressed = m_pressed;
        return outcome;
    }

    PointerOutcome PointerRouter::OnPointerUp(UIElement& root, const NLS::Maths::Vector2 position,
        const uint32_t pointerId)
    {
        PointerOutcome outcome;
        auto* target = root.HitTest(position);

        Dispatch(root, UIEventType::PointerUp, position, pointerId, true);
        Dispatch(root, UIEventType::PointerUp, position, pointerId, false);

        // A click is a press and its release on the same element. Comparing the release target
        // with the captured one is what distinguishes a click from a drag that ended elsewhere.
        const bool samePointer = m_pressedPointerId == pointerId;
        const bool sameTarget = m_pressed != nullptr && samePointer && target == m_pressed;

        // The gesture is recorded before the click decision so a host reading GetGesture() on the frame its
        // release returned sees the same thing the outcome reports.
        const float travelX = position.x - m_pressPosition.x;
        const float travelY = position.y - m_pressPosition.y;
        m_gesture = PointerGesture {
            m_pressed,
            target,
            sameTarget,
            // Ending on another element is a drop. Ending outside the tree is a cancelled drag: there is no
            // target to receive it, and calling that a drop onto nothing would put the burden of the null
            // check on every host.
            m_pressed != nullptr && samePointer && target != nullptr && target != m_pressed,
            m_pressed != nullptr && samePointer &&
                (travelX * travelX + travelY * travelY) > m_dragThreshold * m_dragThreshold };

        if (sameTarget)
        {
            outcome.clicked = true;
            root.HitTest(position);
            Dispatch(root, UIEventType::Click, position, pointerId, false);
        }

        outcome.hovered = target;
        outcome.pressed = nullptr;
        m_pressed = nullptr;
        m_pressedPointerId = 0u;
        return outcome;
    }
}
