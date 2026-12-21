#include "UI/Events/UIInputRouter.h"

#include <string>
#include "UI/Events/UIEventBridge.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Events/VisualElementFocusRing.h"
#include "UI/Controls/ScrollView.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace NLS::UI
{
    namespace
    {
        UIElement* FindScrollContainerAt(UIElement* element, const NLS::Maths::Vector2 point)
        {
            if (element == nullptr || !element->IsVisible() || !element->GetStyle().enabled)
                return nullptr;

            const auto& rect = element->GetLayoutRect();
            if (point.x < rect.x || point.x > rect.x + rect.width ||
                point.y < rect.y || point.y > rect.y + rect.height)
                return nullptr;

            if (element->AreChildrenRevealed())
            {
                NLS::Maths::Vector2 localPoint{ point.x - rect.x, point.y - rect.y };
                if (element->GetLayout().mode == UILayoutMode::Scroll)
                {
                    // Descendants are painted at contentPosition - scrollOffset, so walk them using the inverse
                    // transform while keeping the scroll viewport's own bounds fixed.
                    const auto& scroll = element->GetScrollOffset();
                    localPoint.x += scroll.x;
                    localPoint.y += scroll.y;
                }
                const auto& children = element->GetChildren();
                for (auto iterator = children.rbegin(); iterator != children.rend(); ++iterator)
                {
                    if (auto* target = FindScrollContainerAt(iterator->get(), localPoint))
                        return target;
                }
            }

            return element->GetElementType() == UIElementType::ScrollView ? element : nullptr;
        }
    }

    void UIInputRouter::InputTarget::Bind(UIElement* target)
    {
        element = target;
        identity = target ? target->GetIdentity() : 0u;
        type = target ? target->GetElementType() : UIElementType{};
        name = target && identity == 0u ? target->GetName() : std::string{};
    }

    void UIInputRouter::InputTarget::Rebind(UIElement* root)
    {
        if (!element)
            return;
        UIElement* match = nullptr;
        bool ambiguous = false;
        const auto visit = [&](auto&& self, UIElement& node) -> bool
        {
            // Only the new tree owns live elements. The previous address is used for comparison only.
            const bool sameKey = node.GetIdentity() == identity && (identity != 0u || node.GetName() == name);
            if (node.GetElementType() == type && sameKey)
            {
                if (&node == element)
                {
                    match = &node;
                    ambiguous = false;
                    return true;
                }
                if (identity != 0u || !name.empty())
                {
                    ambiguous |= match != nullptr;
                    match = &node;
                }
            }
            for (const auto& child : node.GetChildren())
                if (child && self(self, *child))
                    return true;
            return false;
        };
        if (root)
            visit(visit, *root);
        element = ambiguous ? nullptr : match;
    }

    void UIInputRouter::SetRoot(UIElement* root)
    {
        m_root = root;
        const auto* previousFocus = m_focused.element;
        m_focused.Rebind(root);
        m_hovered.Rebind(root);
        m_previousPress.Rebind(root);
        for (auto& [id, target] : m_pointerCapture)
            target.Rebind(root);
        for (auto& [id, target] : m_pointerDownTargets)
        {
            target.Rebind(root);
            if (target.element)
                target.element->SetPressed(true);
        }
        const auto missing = [](const auto& entry)
        { return !entry.second.element; };
        std::erase_if(m_pointerCapture, missing);
        std::erase_if(m_pointerDownTargets, missing);
        if (m_focused.element)
        {
            m_focused.element->SetFocused(true);
            if (auto* dropdown = dynamic_cast<Dropdown*>(m_focused.element); dropdown && m_dropdownOpen && dropdown != previousFocus)
                dropdown->RestorePopup(m_dropdownHoveredRow);
        }
        else
            m_dropdownOpen = false;
        if (m_hovered.element)
            m_hovered.element->SetHovered(true);
        UpdateHoveredCursor();
    }

    UIElement* UIInputRouter::HitTest(const NLS::Maths::Vector2 position) const
    {
        if (auto* dropdown = dynamic_cast<Dropdown*>(m_focused.element); dropdown && dropdown->HitTestSurfaceRow(position) >= 0)
            return dropdown;
        auto* hit = m_root ? m_root->HitTest(position) : nullptr;
        return hit;
    }

    bool UIInputRouter::DispatchPointer(
        const UIEventType type,
        const NLS::Maths::Vector2 position,
        const uint32_t pointerId,
        const NLS::Maths::Vector2 delta,
        const uint64_t timestamp,
        const uint32_t modifiers,
        const UIInputDevice device,
        const uint32_t viewportId)
    {
        UIInputEvent input;
        input.type = type;
        input.position = position;
        input.pointerId = pointerId;
        input.delta = delta;
        input.timestamp = timestamp;
        input.modifiers = modifiers;
        input.device = device;
        input.viewportId = viewportId;
        return DispatchPointerEvent(input);
    }

    bool UIInputRouter::DispatchPointerEvent(const UIInputEvent& input)
    {
        const auto type = input.type;
        const auto position = input.position;
        const auto pointerId = input.pointerId;
        const auto delta = input.delta;
        const auto timestamp = input.timestamp;
        const auto modifiers = input.modifiers;
        const auto device = input.device;
        const auto viewportId = input.viewportId;
        UIElement* target = nullptr;
        const auto capture = m_pointerCapture.find(pointerId);
        if (capture != m_pointerCapture.end())
            target = capture->second.element;
        if (!target)
            target = HitTest(position);

        if (type == UIEventType::PointerMove)
        {
            if (target != m_hovered.element)
            {
                if (m_hovered.element)
                {
                    m_hovered.element->SetHovered(false);
                    UIEvent leave;
                    leave.type = UIEventType::HoverLeave;
                    leave.target = m_hovered.element;
                    leave.position = position;
                    leave.pointerId = pointerId;
                    leave.timestamp = timestamp;
                    leave.device = device;
                    leave.viewportId = viewportId;
                    DispatchToTarget(leave, m_hovered.element);
                }
                m_hovered.Bind(target);
                if (m_hovered.element)
                {
                    m_hovered.element->SetHovered(true);
                    UIEvent enter;
                    enter.type = UIEventType::HoverEnter;
                    enter.target = m_hovered.element;
                    enter.position = position;
                    enter.pointerId = pointerId;
                    enter.timestamp = timestamp;
                    enter.device = device;
                    enter.viewportId = viewportId;
                    DispatchToTarget(enter, m_hovered.element);
                }
                UpdateHoveredCursor();
            }
        }
        if (!target)
        {
            // A pointer-up/cancel can legitimately land outside the pressed
            // element when capture was not requested. Always clear the press
            // bookkeeping so controls cannot remain visually pressed forever.
            if (type == UIEventType::PointerUp || type == UIEventType::PointerCancel)
            {
                if (const auto downIterator = m_pointerDownTargets.find(pointerId);
                    downIterator != m_pointerDownTargets.end())
                {
                    if (downIterator->second.element)
                        downIterator->second.element->SetPressed(false);
                    m_pointerDownTargets.erase(downIterator);
                }
                ReleasePointer(pointerId);
            }
            return false;
        }

        UIEvent event;
        event.type = type;
        event.position = position;
        event.delta = delta;
        event.pointerId = pointerId;
        event.device = device;
        event.viewportId = viewportId;
        event.timestamp = timestamp;
        event.modifiers = modifiers;
        event.clickCount = input.clickCount;
        auto* releasedOver = target;
        if (type == UIEventType::PointerDown)
        {
            if (event.clickCount > 1u && m_previousPress.element)
                event.clickCount = m_previousPointer == pointerId && m_previousPress.element == target ?
                                       (std::min)(event.clickCount, m_previousPress.clickCount + 1u) :
                                       1u;
            m_previousPointer = pointerId;
            m_previousPress.Bind(target);
            m_previousPress.clickCount = event.clickCount;
        }
        else if (type == UIEventType::PointerUp)
        {
            if (const auto pressed = m_pointerDownTargets.find(pointerId); pressed != m_pointerDownTargets.end())
            {
                event.clickCount = pressed->second.clickCount;
                // A captured control can move during a rebuild while the pointer stays still.
                if (capture != m_pointerCapture.end() && pressed->second.pressPosition != position)
                    releasedOver = HitTest(position);
            }
        }
        else if (type == UIEventType::PointerCancel)
            m_previousPress = {};
        const bool dispatched = DispatchToTarget(event, target);

        if (type == UIEventType::PointerDown)
        {
            // Keep the press target independently from pointer capture. A
            // control may capture later during dispatch, while a normal click
            // still has to finish on that control.
            auto& pressed = m_pointerDownTargets[pointerId];
            pressed.Bind(target);
            pressed.clickCount = event.clickCount;
            pressed.pressPosition = position;
            if (event.requestPointerCapture) CapturePointer(pointerId, *target);
            target->SetPressed(true);
            Focus(target->IsFocusable() ? target : nullptr);
        }
        if (type == UIEventType::PointerUp)
        {
            const auto downIterator = m_pointerDownTargets.find(pointerId);
            UIElement* const pressedTarget = downIterator != m_pointerDownTargets.end() ? downIterator->second.element : nullptr;
            // A click listener can cancel input or start a new press with the same pointer ID.
            if (downIterator != m_pointerDownTargets.end())
                m_pointerDownTargets.erase(downIterator);
            ReleasePointer(pointerId);
            if (pressedTarget)
            {
                pressedTarget->SetPressed(false);
                const auto isInteractiveControl = [](const UIElement* element)
                {
                    switch (element->GetElementType())
                    {
                    case UIElementType::Button:
                    case UIElementType::Toggle:
                    case UIElementType::Slider:
                    case UIElementType::TextField:
                    case UIElementType::Dropdown:
                    case UIElementType::RepeatButton:
                        return true;
                    default:
                        return false;
                    }
                };

                // Text, image and decoration children can become the deepest hit after a focus/style update even
                // though the pointer is still over the pressed control. Let that control receive the click. A
                // different nested control remains an independent target and must not activate its parent.
                const bool releasedOnPressedControl = pressedTarget == releasedOver || (releasedOver && pressedTarget->ContainsElement(releasedOver) && !isInteractiveControl(releasedOver));
                if (releasedOnPressedControl)
                {
                    UIEvent click = event;
                    click.type = UIEventType::Click;
                    DispatchToTarget(click, pressedTarget);
                }
            }
        }
        else if (type == UIEventType::PointerCancel)
        {
            if (const auto downIterator = m_pointerDownTargets.find(pointerId);
                downIterator != m_pointerDownTargets.end() && downIterator->second.element != nullptr)
                downIterator->second.element->SetPressed(false);
            m_pointerDownTargets.erase(pointerId);
            ReleasePointer(pointerId);
        }
        return dispatched || event.consumed;
    }

    bool UIInputRouter::Dispatch(const UIInputEvent& input)
    {
        switch (input.type)
        {
        case UIEventType::PointerMove:
        case UIEventType::PointerDown:
        case UIEventType::PointerUp:
        case UIEventType::PointerCancel:
            return DispatchPointerEvent(input);
        case UIEventType::ContextMenu:
        {
            auto* target = HitTest(input.position);
            if (!target) return false;
            Focus(target->IsFocusable() ? target : nullptr);
            UIEvent event;
            event.type = input.type;
            event.position = input.position;
            event.timestamp = input.timestamp;
            event.device = input.device;
            event.modifiers = input.modifiers;
            return DispatchToTarget(event, target) || event.consumed;
        }
        case UIEventType::Scroll:
            return DispatchScroll(input.position, input.wheel, input.timestamp, input.modifiers);
        case UIEventType::KeyDown:
        case UIEventType::KeyUp:
        case UIEventType::Cancel:
        case UIEventType::Submit:
        {
            m_lastKeyConsumed = false;
            if (!m_focused.element)
                return false;
            UIEvent event;
            event.type = input.type; event.keyCode = input.keyCode; event.modifiers = input.modifiers;
            event.timestamp = input.timestamp; event.device = input.device; event.deviceId = input.deviceId;
            event.isRepeat = input.isRepeat; event.repeatCount = input.repeatCount;
            const bool delivered = DispatchToTarget(event, m_focused.element) || event.consumed;
            // Reaching the focused control is not the same as that control acting on the key: a row
            // or a plain panel lets it pass. A host that must not also run its own shortcut for a
            // key a control already acted on needs this, not the delivery result.
            m_lastKeyConsumed = event.consumed;
            return delivered;
        }
        case UIEventType::Navigation:
        {
            UIEvent event;
            event.type = UIEventType::Navigation;
            event.focusDirection = input.focusDirection;
            event.timestamp = input.timestamp;
            event.device = input.device;
            if (m_focused.element)
            {
                const bool dispatched = DispatchToTarget(event, m_focused.element);
                const bool navigated = !event.defaultPrevented && !event.consumed && Navigate(input.focusDirection, input.timestamp);
                return dispatched || event.consumed || navigated;
            }
            return Navigate(input.focusDirection, input.timestamp);
        }
        case UIEventType::TextInput:
        {
            if (!m_focused.element)
                return false;
            UIEvent event; event.type = UIEventType::TextInput; event.text = input.text; event.timestamp = input.timestamp;
            event.device = input.device; event.deviceId = input.deviceId;
            event.replaceBeforeBytes = input.replaceBeforeBytes; event.replaceAfterBytes = input.replaceAfterBytes;
            return DispatchToTarget(event, m_focused.element) || event.consumed;
        }
        case UIEventType::ImeCompositionUpdate:
        case UIEventType::ImeCompositionCancel:
        case UIEventType::ImeCompositionCommit:
        {
            if (!m_focused.element)
                return false;
            UIEvent event;
            event.type = input.type;
            event.target = m_focused.element;
            event.text = input.text;
            event.timestamp = input.timestamp;
            event.device = input.device;
            event.deviceId = input.deviceId;
            event.isRepeat = input.isRepeat;
            event.replaceBeforeBytes = input.replaceBeforeBytes;
            event.replaceAfterBytes = input.replaceAfterBytes;
            return DispatchToTarget(event, m_focused.element) || event.consumed;
        }
        case UIEventType::WindowDpiChanged:
        case UIEventType::WindowSafeAreaChanged:
        {
            if (m_root == nullptr)
                return false;
            UIEvent event;
            event.type = input.type;
            event.target = m_root;
            event.dpiScale = input.dpiScale;
            event.viewportSize = input.viewportSize;
            event.timestamp = input.timestamp;
            event.device = input.device;
            return DispatchToTarget(event, m_root) || event.consumed;
        }
        default:
            return false;
        }
    }

    bool UIInputRouter::DispatchScroll(const NLS::Maths::Vector2 position, const float wheel, const uint64_t timestamp, const uint32_t modifiers)
    {
        auto* target = HitTest(position);
        // Static labels and empty space are not pointer targets, but they still sit inside a scroll view.
        UIElement* scrollTarget = target != nullptr ? target : FindScrollContainerAt(m_root, position);
        UIEvent event;
        event.type = UIEventType::Scroll;
        event.position = position;
        event.wheel = wheel;
        event.modifiers = modifiers;
        event.timestamp = timestamp;
        return DispatchToTarget(event, scrollTarget);
    }

    bool UIInputRouter::DispatchKey(
        const UIEventType type,
        const uint32_t keyCode,
        const uint32_t modifiers,
        const uint64_t timestamp)
    {
        m_lastKeyConsumed = false;
        if (!m_focused.element)
            return false;
        UIEvent event;
        event.type = type;
        event.target = m_focused.element;
        event.keyCode = keyCode;
        event.modifiers = modifiers;
        event.timestamp = timestamp;
        const bool delivered = DispatchToTarget(event, m_focused.element) || event.consumed;
        m_lastKeyConsumed = event.consumed;
        return delivered;
    }

    bool UIInputRouter::DispatchTextInput(std::string text, const uint64_t timestamp)
    {
        if (!m_focused.element)
            return false;
        UIEvent event;
        event.type = UIEventType::TextInput;
        event.target = m_focused.element;
        event.text = std::move(text);
        event.timestamp = timestamp;
        return DispatchToTarget(event, m_focused.element) || event.consumed;
    }

    bool UIInputRouter::Navigate(const UIFocusDirection direction, const uint64_t timestamp)
    {
        if (!m_root || direction == UIFocusDirection::None)
            return false;

        std::vector<UIElement*> focusable;
        CollectFocusable(*m_root, focusable);
        if (direction == UIFocusDirection::Next || direction == UIFocusDirection::Previous)
            VisualElementFocusRing::OrderForTab(focusable);
        if (focusable.empty())
            return false;

        auto current = std::find(focusable.begin(), focusable.end(), m_focused.element);
        size_t index = current == focusable.end() ? 0u : static_cast<size_t>(current - focusable.begin());
        if (direction == UIFocusDirection::Previous)
            index = current == focusable.end() || index == 0u ? focusable.size() - 1u : index - 1u;
        else if (direction == UIFocusDirection::Next || current == focusable.end())
            index = current == focusable.end() ? 0u : (index + 1u) % focusable.size();
        else
        {
            // Prefer the nearest element in the requested half-plane. This is
            // the same predictable spatial policy used by console UI systems;
            // document order remains the fallback when no candidate exists.
            if (current != focusable.end())
            {
                const auto& currentRect = (*current)->GetLayoutRect();
                const NLS::Maths::Vector2 currentCenter {
                    currentRect.x + currentRect.width * 0.5f,
                    currentRect.y + currentRect.height * 0.5f };
                UIElement* best = nullptr;
                float bestPrimary = std::numeric_limits<float>::max();
                float bestSecondary = std::numeric_limits<float>::max();
                for (auto* candidate : focusable)
                {
                    if (!candidate || candidate == *current)
                        continue;
                    const auto& candidateRect = candidate->GetLayoutRect();
                    const NLS::Maths::Vector2 candidateCenter {
                        candidateRect.x + candidateRect.width * 0.5f,
                        candidateRect.y + candidateRect.height * 0.5f };
                    const float dx = candidateCenter.x - currentCenter.x;
                    const float dy = candidateCenter.y - currentCenter.y;
                    float primary = 0.0f;
                    float secondary = 0.0f;
                    switch (direction)
                    {
                    case UIFocusDirection::Up:
                        if (dy >= -0.001f) continue;
                        primary = -dy;
                        secondary = std::abs(dx);
                        break;
                    case UIFocusDirection::Down:
                        if (dy <= 0.001f) continue;
                        primary = dy;
                        secondary = std::abs(dx);
                        break;
                    case UIFocusDirection::Left:
                        if (dx >= -0.001f) continue;
                        primary = -dx;
                        secondary = std::abs(dy);
                        break;
                    case UIFocusDirection::Right:
                        if (dx <= 0.001f) continue;
                        primary = dx;
                        secondary = std::abs(dy);
                        break;
                    default:
                        continue;
                    }
                    if (primary < bestPrimary ||
                        (std::abs(primary - bestPrimary) <= 0.001f && secondary < bestSecondary))
                    {
                        best = candidate;
                        bestPrimary = primary;
                        bestSecondary = secondary;
                    }
                }
                if (best)
                    index = static_cast<size_t>(std::find(focusable.begin(), focusable.end(), best) - focusable.begin());
                else
                    index = static_cast<size_t>((current - focusable.begin() + 1u) % focusable.size());
            }
            else
            {
                index = 0u;
            }
        }

        Focus(focusable[index]);
        UIEvent event;
        event.type = UIEventType::Navigation;
        event.focusDirection = direction;
        event.timestamp = timestamp;
        event.target = focusable[index];
        event.currentTarget = focusable[index];
        DispatchToTarget(event, focusable[index]);
        return true; // Moving focus consumes navigation even without a listener.
    }

    void UIInputRouter::SetCursorChangedCallback(CursorChangedCallback callback)
    {
        m_cursorChangedCallback = std::move(callback);
    }

    void UIInputRouter::UpdateHoveredCursor()
    {
        const UICursor cursor = m_hovered.element != nullptr ? m_hovered.element->GetStyle().cursor : UICursor::Default;
        if (cursor == m_hoveredCursor)
            return;
        m_hoveredCursor = cursor;
        if (m_cursorChangedCallback)
            m_cursorChangedCallback(cursor);
    }

    void UIInputRouter::CapturePointer(const uint32_t pointerId, UIElement& element)
    {
        m_pointerCapture[pointerId].Bind(&element);
    }

    void UIInputRouter::ReleasePointer(const uint32_t pointerId)
    {
        m_pointerCapture.erase(pointerId);
    }

    void UIInputRouter::Focus(UIElement* element)
    {
        if (m_focused.element == element)
            return;
        if (m_focused.element)
        {
            m_focused.element->SetFocused(false);
            UIEvent lost;
            lost.type = UIEventType::FocusLost;
            lost.target = m_focused.element;
            DispatchToTarget(lost, m_focused.element);
        }
        m_focused.Bind(element);
        m_dropdownOpen = false;
        if (m_focused.element)
        {
            m_focused.element->SetFocused(true);
            UIEvent gained;
            gained.type = UIEventType::FocusGained;
            gained.target = m_focused.element;
            DispatchToTarget(gained, m_focused.element);
        }
    }

    void UIInputRouter::Clear()
    {
        m_pointerCapture.clear();
        for (const auto& [pointerId, target] : m_pointerDownTargets)
            if (target.element)
                target.element->SetPressed(false);
        m_pointerDownTargets.clear();
        m_previousPress = {};
        if (m_hovered.element)
            m_hovered.element->SetHovered(false);
        if (m_focused.element)
            m_focused.element->SetFocused(false);
        m_hovered = {};
        m_focused = {};
        m_dropdownOpen = false;
        UpdateHoveredCursor();
        m_root = nullptr;
    }

    void UIInputRouter::CancelInput(bool clearFocus)
    {
        m_previousPress = {};
        std::vector<uint32_t> pointers;
        for(const auto& [id,target]:m_pointerDownTargets)pointers.push_back(id);
        for(const auto& [id,target]:m_pointerCapture)
            if(std::find(pointers.begin(),pointers.end(),id)==pointers.end())pointers.push_back(id);
        for(const auto id:pointers)DispatchPointer(UIEventType::PointerCancel,{-1,-1},id);
        if (m_hovered.element)
            m_hovered.element->SetHovered(false);
        m_hovered = {};
        UpdateHoveredCursor();
        if (clearFocus) ClearFocus();
    }

    bool UIInputRouter::DispatchToTarget(UIEvent& event, UIElement* target)
    {
        if (!target)
            return false;
        event.target = target;
        if (m_root != nullptr && DispatchUIEventThroughGraph(*m_root, event, target))
            return true;

        const auto path = BuildPath(target);
        for (auto iterator = path.begin(); iterator != path.end() && *iterator != target &&
             !event.propagationStopped; ++iterator)
        {
            event.phase = UIEventPhase::Capture;
            event.currentTarget = *iterator;
            (*iterator)->InvokeEventListeners(event, true);
        }
        if (!event.propagationStopped)
        {
            event.phase = UIEventPhase::Target;
            event.currentTarget = target;
            target->InvokeEventListeners(event, true);
            target->InvokeEventListeners(event, false);
        }
        for (auto iterator = path.rbegin(); iterator != path.rend() && !event.propagationStopped; ++iterator)
        {
            auto* current = *iterator;
            if (current != target)
            {
                event.phase = UIEventPhase::Bubble;
                event.currentTarget = current;
                current->InvokeEventListeners(event, false);
            }
            if (event.type == UIEventType::Scroll && !event.defaultPrevented)
            {
                // A collection can rebuild its children while scrolling, invalidating the original hit target.
                if (event.consumed || current->ApplyWheel(event.wheel))
                    return true;
            }
        }
        if (event.type == UIEventType::Scroll)
            return true;
        if (!event.defaultPrevented)
        {
            event.phase = UIEventPhase::DefaultAction;
            event.currentTarget = target;
            target->PerformDefaultAction(event);
            if (target == m_focused.element)
            {
                if (auto* dropdown = dynamic_cast<Dropdown*>(target))
                {
                    m_dropdownOpen = dropdown->IsOpen();
                    m_dropdownHoveredRow = dropdown->m_hoveredRow;
                }
            }
        }
        return true;
    }

    std::vector<UIElement*> UIInputRouter::BuildPath(UIElement* target) const
    {
        std::vector<UIElement*> path;
        for (auto* current = target; current != nullptr; current = current->GetParent())
            path.push_back(current);
        std::reverse(path.begin(), path.end());
        return path;
    }

    void UIInputRouter::CollectFocusable(UIElement& element, std::vector<UIElement*>& output) const
    {
        if (!element.IsVisible() || !element.GetStyle().enabled)
            return;
        const auto type = element.GetElementType();
        const bool intrinsicControl = type == UIElementType::Button ||
            type == UIElementType::Toggle ||
            type == UIElementType::Slider ||
            type == UIElementType::TextField ||
            type == UIElementType::Dropdown ||
            type == UIElementType::RepeatButton;
        const bool automatic = !element.HasExplicitFocusPolicy() && (element.GetStyle().interactive || intrinsicControl);
        if (automatic || element.IsFocusable())
            output.push_back(&element);
        for (const auto& child : element.GetChildren())
            if (child)
                CollectFocusable(*child, output);
    }
}
