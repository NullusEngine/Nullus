#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/Styling/UIStyleSheet.h"
#include "UI/UIDef.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace NLS::UI
{
// What a piece of UI is for, so a theme can decide what it looks like.
//
// A role rather than a colour on the call site, because the editor and a runtime canvas want the same panel to
// look like the same kind of thing even though neither passes a colour: the theme is the one place that decides
// what "a warning" or "a selected row" is made of.
//
// Not every role is a surface. Text and border roles name a colour; surface roles name a background; the accent
// family names a colour a caller highlights with. Keeping them in one enum means a theme has one table, and a
// caller that asks for a role gets an answer whether or not the active theme defines it.
enum class UIThemeRole : uint8_t
{
    // Backgrounds, from the furthest back to the nearest.
    WindowBackground,
    PanelBackground,
    SurfaceBackground,
    // A surface the pointer is over, and one that is held. Separate because a hover and a press have to be
    // distinguishable, and a theme that only shifted brightness on hover could not express a press.
    SurfaceHovered,
    SurfacePressed,
    // Fields: the box a text or numeric value sits in, at rest and focused.
    FieldBackground,
    FieldBackgroundFocused,
    FieldBorder,
    FieldBorderFocused,

    // Text, from most to least prominent.
    TextPrimary,
    TextSecondary,
    TextMuted,
    TextDisabled,
    TextOnAccent,

    // Meaning.
    Accent,
    AccentMuted,
    Success,
    Warning,
    Error,

    // Lines and edges.
    Border,
    BorderStrong,
    Separator,

    Count
};

// A theme as data: a colour per role, and nothing else.
//
// What this deliberately does not have: sizes, spacing, fonts or radii. A theme that carried those would be a
// second place to set what UIStyle and UILayoutParams already express, and two places to set one value is how a
// panel ends up with a gap that does not match its own padding.
struct NLS_UI_API UITheme
{
    // One entry per role. A default rather than a table the caller has to fill: a theme that forgot a role
    // would otherwise leave a surface at the default UIStyle's colour, which is black and reads as a missing
    // element rather than as an unstyled one.
    std::array<NLS::Maths::Color, static_cast<size_t>(UIThemeRole::Count)> colours {};

    // Whether the colours are meant for a dark background. A caller that switches between themes uses it to
    // pick an icon set or an image, and a theme that guessed would have to be asked twice.
    bool isDark = true;

    [[nodiscard]] NLS::Maths::Color Get(UIThemeRole role) const;
    // Overrides one role. For a caller that wants the editor's theme with one surface tinted, without copying
    // the whole table to change a single entry.
    void Set(UIThemeRole role, NLS::Maths::Color colour);
};

// The dark theme the editor and the runtime both start from.
//
// Named and shared rather than left to each host to invent: a runtime canvas and a panel beside it have to look
// like they belong to the same product, and the only way to guarantee that is for both to start from one table.
[[nodiscard]] NLS_UI_API const UITheme& GetDefaultDarkTheme();

// Turns a theme into the style rules a UIStyleSheet applies.
//
// Why through a sheet rather than by setting styles on elements: a theme change has to reach every element that
// is already built, and a sheet is the one mechanism that can do that without walking the tree at each call
// site. The generated rules select by type -- a panel gets PanelBackground, a text field gets FieldBackground --
// so they are also the definition of which role an element of each kind takes.
[[nodiscard]] NLS_UI_API UIStyleSheet BuildThemeStyleSheet(const UITheme& theme);
} // namespace NLS::UI
