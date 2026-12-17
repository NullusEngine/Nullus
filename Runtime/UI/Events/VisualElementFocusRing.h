#pragma once

#include "UI/UIDef.h"

#include "Math/Rect.h"

#include <cstddef>
#include <vector>

namespace NLS::UI
{
    class UIElement;

    /** @brief Sequential focus order with an optional explicit host override. */
    class NLS_UI_API VisualElementFocusRing final
    {
    public:
        /**
         * @brief Orders keyboard candidates by tab index, preserving ties.
         * @param elements Focusable nodes in tree order.
         */
        static void OrderForTab(std::vector<UIElement*>& elements);

        void Rebuild(UIElement& root);
        void Clear();

        void AddToOrder(UIElement& element);
        [[nodiscard]] std::size_t GetCount() const { return m_elements.size(); }

        [[nodiscard]] UIElement* GetNext(UIElement* current) const;
        [[nodiscard]] UIElement* GetPrevious(UIElement* current) const;
        [[nodiscard]] UIElement* GetFirst() const;
        [[nodiscard]] UIElement* GetLast() const;
        [[nodiscard]] bool Contains(const UIElement* element) const;

    private:
        void Collect(UIElement& element, bool explicitOnly);

        std::vector<UIElement*> m_elements;
        std::vector<UIElement*> m_explicitOrder;
        bool m_built = false;
    };
}
