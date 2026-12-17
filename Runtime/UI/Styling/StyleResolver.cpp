#include "UI/Styling/StyleResolver.h"

#include "UI/Core/UIElement.h"

#include <algorithm>

namespace NLS::UI
{
StyleResolver::StyleResolver(const std::vector<UIStyleRule>& rules)
{
    m_rules.reserve(rules.size());
    for (const auto& rule : rules)
        m_rules.push_back(&rule);
}

StyleResolver::StyleResolver(const std::vector<const UIStyleRule*>& rules)
    : m_rules(rules)
{
}

StyleResolver::~StyleResolver() = default;
StyleResolver::StyleResolver(const StyleResolver&) = default;
StyleResolver& StyleResolver::operator=(const StyleResolver&) = default;
StyleResolver::StyleResolver(StyleResolver&&) noexcept = default;
StyleResolver& StyleResolver::operator=(StyleResolver&&) noexcept = default;

std::vector<const UIStyleRule*> StyleResolver::CascadeOrder(
    const UIElement& element,
    const uint32_t stateMask) const
{
    std::vector<const UIStyleRule*> matches;
    matches.reserve(m_rules.size());

    for (const auto* rule : m_rules)
        if (rule != nullptr && rule->selector.Matches(element, stateMask))
            matches.push_back(rule);

    // Specificity first, then source order, both ascending: a later rule of the same specificity is the one the
    // author wrote to override an earlier one. Stable so that rules which compare equal keep the order they were
    // loaded in -- an unstable sort would make a cascade of equal rules resolve differently between runs, which is
    // the kind of bug a theme author cannot reproduce.
    std::stable_sort(
        matches.begin(), matches.end(),
        [](const UIStyleRule* lhs, const UIStyleRule* rhs)
        {
            if (lhs->selector.Specificity() != rhs->selector.Specificity())
                return lhs->selector.Specificity() < rhs->selector.Specificity();
            return lhs->sourceOrder < rhs->sourceOrder;
        });

    if (const auto& inlineRule = element.GetInlineStyleRule())
        matches.push_back(inlineRule.get());
    return matches;
}

namespace
{
void ApplyCascade(const StyleResolver& resolver, const UIElement& element, uint32_t stateMask,
                  UIStyle* style, UILayoutParams* layout)
{
    NSSVariables variables;
    const auto inherit = [&](const auto& self, const UIElement* ancestor) -> void
    {
        if (!ancestor)
            return;
        self(self, ancestor->GetParent());
        for (const auto* rule : resolver.CascadeOrder(*ancestor, ancestor->GetStateMask()))
            rule->CollectVariables(variables);
    };
    inherit(inherit, element.GetParent());
    const auto matches = resolver.CascadeOrder(element, stateMask);
    for (const auto* rule : matches)
        rule->CollectVariables(variables);
    for (const auto* rule : matches)
        rule->Apply(variables, style, layout);
}
} // namespace

UIStyle StyleResolver::Resolve(
    const UIElement& element,
    UIStyle base,
    const uint32_t stateMask) const
{
    ApplyCascade(*this, element, stateMask, &base, nullptr);
    return base;
}

UILayoutParams StyleResolver::ResolveLayout(
    const UIElement& element,
    UILayoutParams base,
    const uint32_t stateMask) const
{
    ApplyCascade(*this, element, stateMask, nullptr, &base);
    return base;
}
} // namespace NLS::UI
