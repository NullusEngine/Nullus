#include "UI/Events/VisualElementFocusRing.h"

#include "UI/Core/UIElement.h"

#include <algorithm>

namespace NLS::UI
{
void VisualElementFocusRing::OrderForTab(std::vector<UIElement*>& elements)
{
    std::erase_if(elements, [](const UIElement* item)
                  { return item->GetTabIndex() < 0; });
    const auto before = [](const UIElement* left, const UIElement* right)
    {
        const auto a = left->GetTabIndex();
        const auto b = right->GetTabIndex();
        return a != 0 && (b == 0 || a < b);
    };
    if (!std::is_sorted(elements.begin(), elements.end(), before))
        std::stable_sort(elements.begin(), elements.end(), before);
}
} // namespace NLS::UI
