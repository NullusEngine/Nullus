#include "UI/Core/UQuery.h"

namespace NLS::UI
{
UQueryBuilder::UQueryBuilder(UIElement& root)
    : m_root(&root)
{
}

UQueryBuilder& UQueryBuilder::Name(std::string name)
{
    m_name = std::move(name);
    return *this;
}

UQueryBuilder& UQueryBuilder::ClassName(std::string className)
{
    m_className = std::move(className);
    return *this;
}

UQueryBuilder& UQueryBuilder::Type(const UIElementType type)
{
    m_hasType = true;
    m_type = type;
    return *this;
}

bool UQueryBuilder::Matches(const UIElement& element) const
{
    if (!m_name.empty() && element.GetName() != m_name)
        return false;
    if (!m_className.empty() && !element.HasClass(m_className))
        return false;
    if (m_hasType && element.GetElementType() != m_type)
        return false;
    return true;
}

void UQueryBuilder::Collect(UIElement& element, std::vector<UIElement*>& output, const bool firstOnly) const
{
    if (Matches(element))
    {
        output.push_back(&element);
        if (firstOnly)
            return;
    }

    for (const auto& child : element.GetChildren())
    {
        if (!child)
            continue;
        Collect(*child, output, firstOnly);
        if (firstOnly && !output.empty())
            return;
    }
}

UIElement* UQueryBuilder::First()
{
    std::vector<UIElement*> output;
    if (m_root != nullptr)
        Collect(*m_root, output, true);
    return output.empty() ? nullptr : output.front();
}

std::vector<UIElement*> UQueryBuilder::ToList()
{
    std::vector<UIElement*> output;
    if (m_root != nullptr)
        Collect(*m_root, output, false);
    return output;
}

std::size_t UQueryBuilder::Count()
{
    return ToList().size();
}

UQueryBuilder UQuery(UIElement& root)
{
    return UQueryBuilder(root);
}
}
