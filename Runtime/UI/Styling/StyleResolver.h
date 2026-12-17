#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/Styling/UIStyleSheet.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace NLS::UI
{
class UIElement;

// The cascade: which of several matching rules wins.
//
// This was a private detail of UIStyleSheet::Resolve, and it is the part that can be wrong in a way a user notices
// only as "the theme is not applying" -- a rule that should have lost winning because it was compared the wrong way,
// or two rules of equal specificity resolving in the wrong order. Pulling it out makes it answerable on its own:
// give it rules and an element and it says what the style is, with no sheet, no document and no tree around it.
//
// It holds the rules by pointer rather than by value. A resolver built from a sheet's rules outlives nothing the
// sheet does not, and copying the rules per resolve would be the expensive part of a call that runs over every
// element a sheet is applied to.
class NLS_UI_API StyleResolver final
{
public:
    // From a sheet's own rule list, which is the ordinary construction: a resolver is what a sheet uses to answer
    // Resolve, and a caller that has a sheet should not have to copy its rules to ask.
    explicit StyleResolver(const std::vector<UIStyleRule>& rules);
    // From rules the caller owns. The resolver keeps pointers, so the rules must outlive it.
    explicit StyleResolver(const std::vector<const UIStyleRule*>& rules);

    ~StyleResolver();
    StyleResolver(const StyleResolver&);
    StyleResolver& operator=(const StyleResolver&);
    StyleResolver(StyleResolver&&) noexcept;
    StyleResolver& operator=(StyleResolver&&) noexcept;

    // The style for `element` given every matching rule, applied over `base` in cascade order.
    //
    // `base` is the inherited style and is deliberately a value: the cascade patches it rather than reading through
    // to the element, so a resolver can be asked what a hypothetical element would look like without a tree to put
    // it in.
    [[nodiscard]] UIStyle Resolve(const UIElement& element, UIStyle base = {}, uint32_t stateMask = 0u) const;

    // The layout half of the same cascade. Style patches that set flex, alignment or display values apply to the
    // element layout parameters rather than to the visual style.
    [[nodiscard]] UILayoutParams ResolveLayout(const UIElement& element, UILayoutParams base = {},
        uint32_t stateMask = 0u) const;

    // Which rules match and in what order they apply. Exposed because "why is this element styled this way" is a
    // question a theme author asks, and the answer is the cascade order, not the style it produced.
    //
    // The pointers are into the resolver's own rule set; they live as long as the resolver and the rules behind it.
    [[nodiscard]] std::vector<const UIStyleRule*> CascadeOrder(
        const UIElement& element, uint32_t stateMask = 0u) const;

    [[nodiscard]] size_t GetRuleCount() const { return m_rules.size(); }

private:
    // Held as a vector of pointers in both constructors so the two produce the same cascade; a caller's own vector
    // can be either, and the resolution must not depend on which constructor was used.
    std::vector<const UIStyleRule*> m_rules;
};
} // namespace NLS::UI
