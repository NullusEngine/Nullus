#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIEvent.h"

#include <cstdint>
#include <string>

namespace NLS::UI
{
    class UIElement;
}

namespace NLS::UI
{

// Keys that act on a whole surface rather than on the focused element.
//
// A host reads these outside the router: the router delivers a key to the focused
// element, which is right for typing and wrong for a shortcut. Naming them in the core
// keeps every host mapping the same physical keys to the same meanings, which is the
// difference between Tab moving focus and Tab inserting a character.
enum class ECommandKey : uint8_t
{
    Tab,
    Enter,
    Escape,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
};

    class FocusManager;

    // What a keyboard sample produced, so a host can act on it without re-implementing delivery.
    struct KeyboardOutcome
    {
        // The element the event reached, or null when nothing had focus.
        NLS::UI::UIElement* target = nullptr;
        // True when a listener consumed the event, which is how a host knows not to also treat it
        // as an editor shortcut.
        bool consumed = false;
        // True when the event changed the focused control's content.
        bool textChanged = false;
    };

    // Routes keyboard and text samples to the focused element.
    //
    // Keyboard input goes to focus rather than to hit test: there is no pointer to aim at, which is
    // exactly why FocusManager exists. A host that routed keys by hover or by its own idea of the
    // active widget would edit a different control than the one the user is looking at.
    //
    // Text samples are separate from keys because a text field treats them differently: a key is an
    // intent (move the caret, delete) while text is content to insert, and the two arrive through
    // different platform paths.
    class NLS_UI_API KeyboardRouter
    {
    public:
        KeyboardRouter();
        ~KeyboardRouter();

        KeyboardRouter(const KeyboardRouter&) = delete;
        KeyboardRouter& operator=(const KeyboardRouter&) = delete;

        // A key press or release on the focused element. `keyCode` is the platform's code; the
        // shared core does not translate it, because the mapping belongs to the host's platform.
        KeyboardOutcome OnKey(NLS::UI::UIEventType type, FocusManager& focus,
            uint32_t keyCode, uint32_t modifiers, bool isRepeat = false);

        // Committed text, which a text field inserts at its caret.
        KeyboardOutcome OnTextInput(FocusManager& focus, std::string text);

        // IME composition that the platform has committed. Keeping it a separate entry point lets a
        // text field treat composed text differently from a plain keystroke.
        KeyboardOutcome OnImeCompositionCommit(FocusManager& focus, std::string text,
            uint32_t replaceBeforeBytes, uint32_t replaceAfterBytes);

        // True when the focused element wants text input, which a host uses to decide whether to
        // route printable characters at all. A panel with a focused button should not swallow text.
        [[nodiscard]] static bool WantsTextInput(const FocusManager& focus);

    private:
        // Delivers one event to the focused element and then up through its ancestors, so a
        // container can observe keys that its children did not consume.
        KeyboardOutcome Dispatch(const NLS::UI::UIEventType type,
            NLS::UI::UIElement* target, FocusManager& focus, uint32_t keyCode,
            uint32_t modifiers, std::string text, uint32_t replaceBeforeBytes,
            uint32_t replaceAfterBytes, bool isRepeat);
    };
}
