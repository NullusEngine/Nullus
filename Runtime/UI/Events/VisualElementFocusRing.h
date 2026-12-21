#pragma once

#include "UI/UIDef.h"

#include <vector>

namespace NLS::UI
{
    class UIElement;

    /** @brief Shared tab order for a panel's focusable controls. */
    class NLS_UI_API VisualElementFocusRing final
    {
    public:
        /**
         * @brief Orders keyboard candidates by tab index, preserving ties.
         * @param elements Focusable nodes in tree order.
         */
        static void OrderForTab(std::vector<UIElement*>& elements);
    };
}
