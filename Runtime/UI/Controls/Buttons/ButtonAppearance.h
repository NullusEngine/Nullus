#pragma once

#include "UI/Controls/ButtonController.h"
#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

namespace NLS::UI
{
// The visual side of a button: which style a frame should show.
//
// ButtonController owns the gesture -- a press that slides off must stop looking pressed but must not
// cancel. This owns the other half: what the element should look like while that is happening. They are
// separate because the gesture is a state machine and the appearance is a lookup, and a host that draws
// a button should not have to derive the second from the first.
struct ButtonAppearanceOptions
{
    // The resting colours are button skin greys (the "btn" texture's centre in the dark
    // skin), neutral rather than the blue-grey they replaced: a button beside a button styled like the reference skin
    // field should not be the only blue object in the row.
    NLS::Maths::Color normal{0.282f, 0.282f, 0.282f, 1.0f};
    // Transparent state colors inherit the current resting or checked background.
    NLS::Maths::Color hovered{0, 0, 0, 0};
    NLS::Maths::Color pressed{0, 0, 0, 0};
    // A toggle button's on-state: the skin's lighter "btn on" grey. Distinct from `normal`
    // because a toggle that looks like a push button gives no way to tell whether it is on.
    NLS::Maths::Color toggled{0.467f, 0.467f, 0.467f, 1.0f};
    NLS::Maths::Color disabled{0.22f, 0.22f, 0.22f, 1.0f};
    NLS::Maths::Color label{0.91f, 0.91f, 0.91f, 1.0f};
    NLS::Maths::Color labelDisabled{0.47f, 0.47f, 0.47f, 1.0f};
};

// What a button should look like on this frame.
struct ButtonAppearance
{
    NLS::Maths::Color background;
    NLS::Maths::Color label;
    // True when the pointer is over the button, whether or not it is pressed. A host uses this to draw
    // a tooltip or a highlight ring.
    bool hovered = false;
    // True while the pointer is down and still inside, which is the "held" look. A press that slid off
    // reads false here while ButtonController::IsPressed stays true -- that is the difference between
    // "is being pressed" and "looks pressed".
    bool held = false;
    bool toggled = false;
};

// The style for a button in `controller`'s state.
//
// `enabled` comes from the element rather than the controller: a disabled button receives no pointer
// events at all, so the controller never learns it is disabled and cannot report it. Taking it as an
// argument keeps the two sources of truth from disagreeing.
[[nodiscard]] NLS_UI_API ButtonAppearance ResolveButtonAppearance(
    const ButtonController& controller,
    bool hovered,
    bool enabled,
    const ButtonAppearanceOptions& options = {});

// Applies an appearance to an element, so a caller that builds a Core button does not repeat the field
// assignments in every panel.
NLS_UI_API void ApplyButtonAppearance(UIElement& element, const ButtonAppearance& appearance);
} // namespace NLS::UI
