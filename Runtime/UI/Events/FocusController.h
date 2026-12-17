#pragma once

#include "UI/UIDef.h"
#include "UI/Events/VisualElementFocusRing.h"

namespace NLS::UI
{
    class UIElement;

    // Owns the focused element for one panel and applies its focused flag exactly once. Focus changes are validated
    // against the ring; clearing focus from a removed element cannot leave a stale pointer.
    class NLS_UI_API FocusController final
    {
    public:
        FocusController();
        ~FocusController();

        FocusController(const FocusController&) = delete;
        FocusController& operator=(const FocusController&) = delete;

        bool SetFocused(UIElement* element);
        void ClearFocus() { SetFocused(nullptr); }
        [[nodiscard]] UIElement* GetFocused() const { return m_focused; }

        bool FocusNext(UIElement& root);
        bool FocusPrevious(UIElement& root);

        // Rebuilds the ring if needed, then drops focus when the element is no longer focusable or no longer in the
        // root's tree.
        void Validate(UIElement& root);

        [[nodiscard]] VisualElementFocusRing& GetRing() { return m_ring; }
        [[nodiscard]] const VisualElementFocusRing& GetRing() const { return m_ring; }

    private:
        void RebuildIfNeeded(UIElement& root);

        UIElement* m_focused = nullptr;
        VisualElementFocusRing m_ring;
        bool m_ringValid = false;
    };
}
