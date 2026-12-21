#pragma once

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
/**
 * @brief Identifies tagged controls which accept hits without an interactive style.
 * @param type Element kind of a typed or document-created control.
 * @return Whether the element has an intrinsic activation target.
 */
[[nodiscard]] constexpr bool IsIntrinsicControl(UIElementType type)
{
    return type == UIElementType::Button || type == UIElementType::Toggle || type == UIElementType::Slider || type == UIElementType::TextField || type == UIElementType::Dropdown || type == UIElementType::RepeatButton;
}

/**
 * @brief Resolves an explicit focus policy before the control's implicit behavior.
 * @param element Candidate in a visible and enabled subtree.
 * @return Whether the element can receive focus, independent of tab order.
 */
[[nodiscard]] inline bool AcceptsFocus(const UIElement& element)
{
    return element.IsFocusable() || (!element.HasExplicitFocusPolicy() && (element.GetStyle().interactive || IsIntrinsicControl(element.GetElementType())));
}
} // namespace NLS::UI
