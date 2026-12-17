#include "UI/Events/FocusManager.h"
#include "UI/Events/VisualElementFocusRing.h"
#include "UI/Core/UIElement.h"

#include <algorithm>
#include <vector>

namespace NLS::UI
{
    namespace
    {
        using NLS::UI::UIElement;
        using NLS::UI::UIEvent;
        using NLS::UI::UIEventPhase;
        using NLS::UI::UIEventType;

        bool ContainsElement(const UIElement& root, const UIElement* candidate)
        {
            if (&root == candidate)
                return true;
            return std::any_of(root.GetChildren().begin(), root.GetChildren().end(),
                [candidate](const auto& child) { return child && ContainsElement(*child, candidate); });
        }

        void SendFocusEvent(UIElement& element, const UIEventType type)
        {
            UIEvent event;
            event.type = type;
            event.target = &element;
            event.currentTarget = &element;
            event.phase = UIEventPhase::Target;
            // Focus transitions are seen by listeners as well as by the element flag, because a
            // text field that starts editing has to know it did.
            element.InvokeEventListeners(event, true);
            element.InvokeEventListeners(event, false);
        }
    }

    FocusManager::FocusManager() = default;
    FocusManager::~FocusManager() = default;

    bool FocusManager::IsFocusable(const UIElement& element)
    {
        const auto& style = element.GetStyle();
        return element.IsVisibleInHierarchy() && style.enabled && element.IsFocusable();
    }

    bool FocusManager::SetFocus(UIElement* const element)
    {
        if (element == m_focused)
            return false;

        // Focusable check happens before any state changes, so a caller that passes an invisible
        // element gets a no-op instead of clearing the existing focus as a side effect.
        if (element != nullptr)
        {
            if (!IsFocusable(*element))
                return false;
        }

        if (m_focused != nullptr)
        {
            m_focused->SetFocused(false);
            SendFocusEvent(*m_focused, UIEventType::FocusLost);
        }

        m_focused = element;

        if (m_focused != nullptr)
        {
            m_focused->SetFocused(true);
            SendFocusEvent(*m_focused, UIEventType::FocusGained);
        }

        return true;
    }

    bool FocusManager::FocusNext(UIElement& root)
    {
        VisualElementFocusRing ring;
        ring.Rebuild(root);
        return ring.GetCount() && SetFocus(ring.GetNext(m_focused));
    }

    bool FocusManager::FocusPrevious(UIElement& root)
    {
        VisualElementFocusRing ring;
        ring.Rebuild(root);
        return ring.GetCount() && SetFocus(ring.GetPrevious(m_focused));
    }

    void FocusManager::Validate(UIElement& root)
    {
        if (m_focused == nullptr)
            return;

        if (ContainsElement(root, m_focused))
        {
            if (IsFocusable(*m_focused))
                return;
            SetFocus(nullptr);
        }
        else
            m_focused = nullptr;
    }
}
