#include "UI/Events/KeyboardRouter.h"
#include "UI/Events/FocusManager.h"
#include "UI/Core/UIElement.h"

#include <utility>

namespace NLS::UI
{
    KeyboardRouter::KeyboardRouter() = default;
    KeyboardRouter::~KeyboardRouter() = default;

    bool KeyboardRouter::WantsTextInput(const FocusManager& focus)
    {
        const auto* focused = focus.GetFocused();
        return focused != nullptr && focused->AcceptsTextInput();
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
        const auto before = target->GetEditableText();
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

        auto* root = focus.m_router.GetRoot();
        focus.m_router.DispatchToTarget(event, target);
        outcome.consumed = event.consumed;
        if (root)
            focus.Validate(*root);
        outcome.textChanged = focus.GetFocused() == target && before != target->GetEditableText();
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
        if (focused == nullptr || !focused->AcceptsTextInput())
            return KeyboardOutcome {};
        return Dispatch(UIEventType::TextInput, focus.GetFocused(), focus, 0u, 0u,
            std::move(text), 0u, 0u, false);
    }

    KeyboardOutcome KeyboardRouter::OnImeCompositionCommit(FocusManager& focus, std::string text,
        const uint32_t replaceBeforeBytes, const uint32_t replaceAfterBytes)
    {
        const auto* focused = focus.GetFocused();
        if (focused == nullptr || !focused->AcceptsTextInput())
            return KeyboardOutcome {};
        return Dispatch(UIEventType::ImeCompositionCommit, focus.GetFocused(), focus, 0u, 0u,
            std::move(text), replaceBeforeBytes, replaceAfterBytes, false);
    }
}
