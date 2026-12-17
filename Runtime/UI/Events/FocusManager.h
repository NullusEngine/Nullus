#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIEvent.h"

namespace NLS::UI
{
    class UIElement;
}

namespace NLS::UI
{
    // Owns which element has keyboard focus.
    //
    // UIElement can already record the flag, but recording it is not the same as deciding it: focus is
    // a panel-wide property, and a per-element flag can be set on two elements at once. Every host
    // that managed it itself would have to remember to clear the previous one, and any host that
    // forgot would leave two controls editing at the same time.
    //
    // This is deliberately not part of UIElement: focused state belongs to the panel that routes
    // input, because a tree can be shared between panels while only one of them has focus.
    class NLS_UI_API FocusManager
    {
    public:
        FocusManager();
        ~FocusManager();

        FocusManager(const FocusManager&) = delete;
        FocusManager& operator=(const FocusManager&) = delete;

        // Gives focus to `element`, clearing it from whatever held it before. Passing null clears
        // focus entirely, which is what a host does when its window loses activation.
        //
        // Returns true when the focus actually changed, so a caller can skip work on a no-op.
        bool SetFocus(NLS::UI::UIElement* element);

        // Moves focus through the tab order, wrapping at the ends.
        // Navigation is what a keyboard user has instead of a pointer, so it has to be part of the
        // shared core rather than a convenience of one host.
        bool FocusNext(NLS::UI::UIElement& root);
        bool FocusPrevious(NLS::UI::UIElement& root);

        [[nodiscard]] NLS::UI::UIElement* GetFocused() const { return m_focused; }

        // Checks that the focused element is still in `root`'s tree and still focusable. A tree that
        // was rebuilt or had its focused node removed would otherwise keep delivering keys to an
        // element nobody can see.
        void Validate(NLS::UI::UIElement& root);

    private:
        // Whether an element may take keyboard focus. Interactive elements qualify; invisible or
        // disabled ones do not, because focus on them would swallow keys with no visible effect.
        [[nodiscard]] static bool IsFocusable(const NLS::UI::UIElement& element);


        NLS::UI::UIElement* m_focused = nullptr;
    };
}
