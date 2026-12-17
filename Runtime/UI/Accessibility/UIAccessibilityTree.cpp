#include "UI/Accessibility/UIAccessibilityTree.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
void UIAccessibilityTree::Clear()
{
    m_nodes.clear();
}

void UIAccessibilityTree::Build(UIElement& root)
{
    Clear();
    BuildElement(root, static_cast<std::size_t>(-1));
}

std::size_t UIAccessibilityTree::BuildElement(UIElement& element, const std::size_t parent)
{
    if (!element.IsVisible() || !element.GetStyle().enabled)
        return static_cast<std::size_t>(-1);

    const bool accessible = element.GetAccessibilityRole() != UIAccessibilityRole::None ||
        !element.GetAccessibilityLabel().empty();
    const std::size_t index = accessible ? m_nodes.size() : parent;
    if (accessible)
    {
        UIAccessibilityNode node;
        node.element = &element;
        node.role = element.GetAccessibilityRole();
        node.label = element.GetAccessibilityLabel();
        node.hint = element.GetAccessibilityHint();
        const auto& layout = element.GetLayoutRect();
        const auto& transform = element.GetRenderData().worldTransform;
        node.rect = { layout.x + transform.translation.x, layout.y + transform.translation.y,
            layout.width, layout.height };
        node.parent = parent;
        m_nodes.push_back(std::move(node));
        if (parent != static_cast<std::size_t>(-1))
            m_nodes[parent].children.push_back(index);
    }

    for (const auto& child : element.GetChildren())
    {
        if (child)
            BuildElement(*child, index);
    }
    return index;
}

const UIAccessibilityNode* UIAccessibilityTree::GetNode(const std::size_t index) const
{
    return index < m_nodes.size() ? &m_nodes[index] : nullptr;
}
}
