#include "UI/Events/KeyboardRouter.h"
#include "UI/Events/FocusManager.h"
#include "UI/Core/UIElement.h"

#include <utility>

namespace NLS::UI
{
    namespace
    {
        using NLS::UI::UIElement;
        using NLS::UI::UIEvent;
        using NLS::UI::UIEventPhase;
        using NLS::UI::UIEventType;
        using NLS::UI::UIInputDevice;

        // A text field is the only element that wants raw text. Buttons and sliders would swallow characters if this
        // returned true for anything focusable.
        //
        // Asked of the element rather than derived from its type tag. The tag test that used to be here meant a
        // control could only be typed into if it carried UIElementType::TextField, which made typing a property of an
        // enum value rather than of the control -- and a C++ subclass could not have it at all.
        bool ElementWantsText(const UIElement& element)
        {
            return element.AcceptsTextInput();
        }
    }

    KeyboardRouter::KeyboardRouter() = default;
    KeyboardRouter::~KeyboardRouter() = default;

    bool KeyboardRouter::WantsTextInput(const FocusManager& focus)
    {
        const auto* focused = focus.GetFocused();
        return focused != nullptr && ElementWantsText(*focused);
    }

    KeyboardOutcome KeyboardRouter::Dispatch(const UIEventType type, UIElement* const target,
        FocusManager& focus, const uint32_t keyCode, const uint32_t modifiers,
        std::string text, const uint32_t replaceBeforeBytes, const uint32_t replaceAfterBytes,
        const bool isRepeat)
    {
        KeyboardOutcome outcome;
        if (target == nullptr)
            return outcome;
        outcome.target = target;

        // Capture runs from the root down, the default action runs on the target, and the bubble
        // runs back up. The same three phases a pointer event gets, so a container can intercept a
        // key before the focused control sees it and can also observe one it did not consume.
        std::vector<UIElement*> chain;
        for (auto* element = target; element != nullptr; element = element->GetParent())
            chain.push_back(element);

        UIEvent event;
        event.type = type;
        event.target = target;
        event.device = UIInputDevice::Keyboard;
        event.keyCode = keyCode;
        event.modifiers = modifiers;
        event.isRepeat = isRepeat;
        event.text = std::move(text);
        event.replaceBeforeBytes = replaceBeforeBytes;
        event.replaceAfterBytes = replaceAfterBytes;

        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
        {
            if (*it == target)
                continue;
            event.currentTarget = *it;
            event.phase = UIEventPhase::Capture;
            (*it)->InvokeEventListeners(event, true);
            if (event.propagationStopped)
                break;
        }

        if (!event.propagationStopped)
        {
            event.currentTarget = target;
            event.phase = UIEventPhase::DefaultAction;
            target->PerformDefaultAction(event);
            outcome.textChanged = event.consumed;
        }

        if (!event.propagationStopped)
        {
            for (auto* element : chain)
            {
                if (element == target)
                    continue;
                event.currentTarget = element;
                event.phase = UIEventPhase::Bubble;
                element->InvokeEventListeners(event, false);
                if (event.propagationStopped)
                    break;
            }
        }

        outcome.consumed = event.consumed;
        // Validate keeps a focused element that lost the tree from receiving further keys.
        focus.Validate(*chain.back());
        return outcome;
    }

    KeyboardOutcome KeyboardRouter::OnKey(const UIEventType type, FocusManager& focus,
        const uint32_t keyCode, const uint32_t modifiers, const bool isRepeat)
    {
        return Dispatch(type, focus.GetFocused(), focus, keyCode, modifiers, std::string {}, 0u,
            0u, isRepeat);
    }

    KeyboardOutcome KeyboardRouter::OnTextInput(FocusManager& focus, std::string text)
    {
        // Text only reaches a field. Delivering it to a focused button would let a stray character
        // claim the event and hide it from the host, which can legitimately treat it as a shortcut.
        const auto* focused = focus.GetFocused();
        if (focused == nullptr || !ElementWantsText(*focused))
            return KeyboardOutcome {};
        return Dispatch(UIEventType::TextInput, focus.GetFocused(), focus, 0u, 0u,
            std::move(text), 0u, 0u, false);
    }

    KeyboardOutcome KeyboardRouter::OnImeCompositionCommit(FocusManager& focus, std::string text,
        const uint32_t replaceBeforeBytes, const uint32_t replaceAfterBytes)
    {
        const auto* focused = focus.GetFocused();
        if (focused == nullptr || !ElementWantsText(*focused))
            return KeyboardOutcome {};
        return Dispatch(UIEventType::ImeCompositionCommit, focus.GetFocused(), focus, 0u, 0u,
            std::move(text), replaceBeforeBytes, replaceAfterBytes, false);
    }
}
