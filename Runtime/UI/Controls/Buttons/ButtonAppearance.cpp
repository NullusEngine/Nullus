#include "UI/Controls/Buttons/ButtonAppearance.h"

namespace NLS::UI
{
ButtonAppearance ResolveButtonAppearance(
    const ButtonController& controller,
    const bool hovered,
    const bool enabled,
    const ButtonAppearanceOptions& options)
{
    ButtonAppearance appearance;
    appearance.hovered = hovered;
    appearance.held = controller.IsHeldVisual();
    appearance.toggled = controller.IsToggledOn();

    // A disabled button cannot be pressed: it receives no pointer events, so any press state in the
    // controller is stale from before it was disabled. Resolving the look from `enabled` rather than
    // from the controller keeps a button from drawing as pressed while the user cannot press it.
    if (!enabled)
    {
        appearance.background = options.disabled;
        appearance.label = options.labelDisabled;
        appearance.hovered = false;
        appearance.held = false;
        return appearance;
    }

    appearance.background = appearance.toggled ? options.toggled : options.normal;
    if (appearance.held && options.pressed.a > 0.0f)
        appearance.background = options.pressed;
    else if (!appearance.toggled && hovered && options.hovered.a > 0.0f)
        appearance.background = options.hovered;

    appearance.label = options.label;
    return appearance;
}

void ApplyButtonAppearance(UIElement& element, const ButtonAppearance& appearance)
{
    UIStyle style = element.GetStyle();
    style.backgroundColor = appearance.background;
    style.color = appearance.label;
    element.SetStyle(style);
}
} // namespace NLS::UI
