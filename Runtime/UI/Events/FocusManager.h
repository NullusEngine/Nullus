#pragma once

#include "UI/UIDef.h"
#include "UI/Events/UIInputRouter.h"

namespace NLS::UI
{
/** @brief Provides focus and sequential navigation for a panel's input router. */
class NLS_UI_API FocusManager
{
public:
    /** @brief Starts with no focused control. */
    FocusManager();
    /** @brief Releases the panel's input state. */
    ~FocusManager();

    FocusManager(const FocusManager&) = delete;
    FocusManager& operator=(const FocusManager&) = delete;

    /**
     * @brief Moves focus to an eligible control or clears the current focus.
     * @param element Control to focus, or null to clear focus.
     * @return Whether focus changed.
     */
    bool SetFocus(UIElement* element);

    /**
     * @brief Advances in tab order, wrapping at the end.
     * @param root Current panel root.
     * @return Whether focus moved to a different control.
     */
    bool FocusNext(UIElement& root);

    /**
     * @brief Moves backwards in tab order, wrapping at the beginning.
     * @param root Current panel root.
     * @return Whether focus moved to a different control.
     */
    bool FocusPrevious(UIElement& root);

    /**
     * @brief Reads the current keyboard target.
     * @return Focused control, or null if the panel has no focus.
     */
    [[nodiscard]] UIElement* GetFocused() const { return m_router.GetFocusedElement(); }

    /**
     * @brief Rebinds focus after a tree change and clears unreachable or disabled targets.
     * @param root Live panel root after rebuilding or changing controls.
     */
    void Validate(UIElement& root);

private:
    friend class PointerRouter;
    friend class KeyboardRouter;
    UIInputRouter m_router;
    };
}
