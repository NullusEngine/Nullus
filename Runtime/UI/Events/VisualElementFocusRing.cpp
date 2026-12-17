#include "UI/Events/VisualElementFocusRing.h"

#include "UI/Core/UIElement.h"

#include <algorithm>

namespace NLS::UI
{
void VisualElementFocusRing::Clear()
{
    m_elements.clear();
    m_explicitOrder.clear();
    m_built = false;
}

void VisualElementFocusRing::Collect(UIElement& element, const bool explicitOnly)
{
    if (!element.IsVisible() || !element.GetStyle().enabled)
        return;
    if (element.IsFocusable())
        (explicitOnly ? m_explicitOrder : m_elements).push_back(&element);
    for (const auto& child : element.GetChildren())
    {
        if (child)
            Collect(*child, explicitOnly);
    }
}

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

void VisualElementFocusRing::Rebuild(UIElement& root)
{
    m_elements.clear();
    m_built = true;
    Collect(root, false);
    OrderForTab(m_elements);
}

void VisualElementFocusRing::AddToOrder(UIElement& element)
{
    if (!Contains(&element))
        m_explicitOrder.push_back(&element);
}

bool VisualElementFocusRing::Contains(const UIElement* element) const
{
    if (element == nullptr)
        return false;
    const auto& order = m_explicitOrder.empty() ? m_elements : m_explicitOrder;
    return std::find(order.begin(), order.end(), element) != order.end();
}

UIElement* VisualElementFocusRing::GetFirst() const
{
    const auto& order = m_explicitOrder.empty() ? m_elements : m_explicitOrder;
    return order.empty() ? nullptr : order.front();
}

UIElement* VisualElementFocusRing::GetLast() const
{
    const auto& order = m_explicitOrder.empty() ? m_elements : m_explicitOrder;
    return order.empty() ? nullptr : order.back();
}

UIElement* VisualElementFocusRing::GetNext(UIElement* current) const
{
    const auto& order = m_explicitOrder.empty() ? m_elements : m_explicitOrder;
    if (order.empty())
        return nullptr;
    if (current == nullptr)
        return order.front();
    const auto found = std::find(order.begin(), order.end(), current);
    if (found == order.end())
        return order.front();
    return (found + 1 == order.end()) ? order.front() : *(found + 1);
}

UIElement* VisualElementFocusRing::GetPrevious(UIElement* current) const
{
    const auto& order = m_explicitOrder.empty() ? m_elements : m_explicitOrder;
    if (order.empty())
        return nullptr;
    if (current == nullptr)
        return order.back();
    const auto found = std::find(order.begin(), order.end(), current);
    if (found == order.end())
        return order.back();
    return found == order.begin() ? order.back() : *(found - 1);
}
}
