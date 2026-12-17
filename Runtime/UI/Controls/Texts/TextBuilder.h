#pragma once

#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
// The role a piece of text plays. A role is not a size: it says what the text is for, and the style
// table decides what that looks like. That way a panel that wants a heading asks for a heading, and a
// theme change restyles every heading at once instead of every call site.
enum class ETextRole : uint8_t
{
    // Body text. The default.
    Body,
    // A section or panel title.
    Heading,
    // Secondary text: counts, hints, units.
    Caption,
    // A short label that identifies the control beside it.
    Label,
    // A message the user should read before acting: validation, warnings.
    Notice,
    // Text that explains why a value cannot be shown. Dimmed, and never the only thing on the row.
    Disabled
};

// How the text handles more content than it fits.
enum class ETextOverflow : uint8_t
{
    // Cut at the last glyph that fits and append an ellipsis.
    Elide,
    // Cut at the last glyph that fits, no ellipsis. For values where an ellipsis would read as data.
    Clip,
    // Do not constrain. The caller has measured the space and knows the text fits.
    Allow
};

struct TextSpec
{
    std::string text;
    ETextRole role = ETextRole::Body;
    ETextOverflow overflow = ETextOverflow::Elide;
    // Zero means "whatever the role gives", resolved from the style table.
    uint16_t pixelSize = 0u;
    // Applied after the role colour, so a caller can highlight one line without restyling the role.
    bool hasColourOverride = false;
    NLS::Maths::Color colourOverride{};

    [[nodiscard]] TextSpec& WithText(std::string value)
    {
        text = std::move(value);
        return *this;
    }

    [[nodiscard]] TextSpec& WithRole(ETextRole value)
    {
        role = value;
        return *this;
    }

    [[nodiscard]] TextSpec& WithOverflow(ETextOverflow value)
    {
        overflow = value;
        return *this;
    }

    [[nodiscard]] TextSpec& WithColour(NLS::Maths::Color value)
    {
        hasColourOverride = true;
        colourOverride = value;
        return *this;
    }
};

// Builds one line of text as a Core element.
//
// The width argument is what the caller knows the text has to fit into. It is passed in rather than read
// from a host cursor: a core panel lays its own elements out, so it knows the width before the text
// exists, and a builder that asked someone else would be the one guessing.
[[nodiscard]] NLS_UI_API std::unique_ptr<UIElement> BuildTextElement(
    const TextSpec& spec,
    float availableWidth,
    float availableHeight = 0.0f,
    std::string identity = {});

// The unelided text a given width can show, so a caller that needs the string itself -- a tooltip, a
// clipboard copy -- gets the same string the element draws rather than a second, differently-cut one.
[[nodiscard]] NLS_UI_API std::string ResolveTextForWidth(
    const std::string& text,
    ETextOverflow overflow,
    float availableWidth,
    uint16_t pixelSize);

// Builds several lines with one role, which is what a paragraph or a help block is. Each line becomes
// its own element so the layout stacks them without the builder knowing how to wrap.
[[nodiscard]] NLS_UI_API std::unique_ptr<UIElement> BuildTextBlock(
    const std::vector<TextSpec>& specs,
    float availableWidth,
    std::string identity = {});

[[nodiscard]] NLS_UI_API uint16_t ResolveTextPixelSize(ETextRole role);
[[nodiscard]] NLS_UI_API NLS::Maths::Color ResolveTextColour(ETextRole role);
} // namespace NLS::UI
