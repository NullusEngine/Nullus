#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <memory>
#include <string>

namespace NLS::UI
{
// What a field's frame should look like.
//
// The interaction lives in TextField and NumericField; this is only the box around it, and the two
// controls share it because a row that puts a text field beside a numeric field must not show two
// differently-built frames. Separate appearance structs per control is how that happens.
struct FieldAppearanceOptions
{
    NLS::Maths::Color background{0.16f, 0.17f, 0.19f, 1.0f};
    NLS::Maths::Color backgroundFocused{0.19f, 0.21f, 0.24f, 1.0f};
    NLS::Maths::Color border{0.26f, 0.28f, 0.31f, 1.0f};
    NLS::Maths::Color borderFocused{0.36f, 0.55f, 0.80f, 1.0f};
    NLS::Maths::Color text{0.88f, 0.90f, 0.93f, 1.0f};
    // Text that stands in for a value: a placeholder, a unit, a "mixed" marker. Dimmed so it does not
    // read as the value itself -- a "Mixed" that looks like a value is a bug report waiting to happen.
    NLS::Maths::Color placeholder{0.55f, 0.56f, 0.60f, 1.0f};
    NLS::Maths::Color textDisabled{0.45f, 0.46f, 0.48f, 1.0f};
    NLS::Maths::Color backgroundDisabled{0.13f, 0.14f, 0.15f, 1.0f};
    float borderThickness = 1.0f;
    float cornerRadius = 3.0f;
};

// The state a field's frame is drawn in. Kept separate from the value: a field showing a warning is
// still a field, and a host that has to pass the value in to get the frame right will get it wrong
// somewhere.
enum class EFieldFrame : uint8_t
{
    Normal,
    Focused,
    Disabled,
    // The value is not a single value: several targets are selected and they disagree. The frame looks
    // like normal because the field is still editable, but the text should say so.
    Mixed,
    // The value cannot be shown at all. Drawn like disabled, but distinct so a caller can attach an
    // explanation.
    Unavailable
};

struct FieldSpec
{
    std::string identity;
    std::string text;
    // Shown when `text` is empty. A field with no placeholder and no text is an empty box the user cannot
    // tell from a field that failed to load.
    std::string placeholder;
    EFieldFrame frame = EFieldFrame::Normal;
    bool readOnly = false;
    float width = 0.0f;
    float height = 0.0f;

    [[nodiscard]] FieldSpec& WithIdentity(std::string value)
    {
        identity = std::move(value);
        return *this;
    }

    [[nodiscard]] FieldSpec& WithText(std::string value)
    {
        text = std::move(value);
        return *this;
    }

    [[nodiscard]] FieldSpec& WithPlaceholder(std::string value)
    {
        placeholder = std::move(value);
        return *this;
    }

    [[nodiscard]] FieldSpec& WithFrame(EFieldFrame value)
    {
        frame = value;
        return *this;
    }

    [[nodiscard]] FieldSpec& WithSize(float w, float h = 0.0f)
    {
        width = w;
        height = h;
        return *this;
    }
};

// Which colours a frame in `frame` uses.
struct FieldFrameColors
{
    NLS::Maths::Color background;
    NLS::Maths::Color border;
    NLS::Maths::Color text;
};

[[nodiscard]] NLS_UI_API FieldFrameColors ResolveFieldFrame(
    EFieldFrame frame,
    bool readOnly,
    const FieldAppearanceOptions& options = {});

// Builds a field's box as a Core element with the frame colours applied.
//
// The returned element is the frame, not the text: a control draws its own text into the space this
// reserves, because a text field's caret position and a numeric field's digit grouping are the control's
// business and not the frame's. Returning the frame keeps the two independent.
[[nodiscard]] NLS_UI_API std::unique_ptr<UIElement> BuildFieldFrame(
    const FieldSpec& spec,
    const FieldAppearanceOptions& options = {});

// The string a field should actually display: its text, or its placeholder when the text is empty.
// Both the frame and the control that draws into it need this answer, and computing it twice is how the
// two end up disagreeing.
[[nodiscard]] NLS_UI_API std::string ResolveFieldDisplayText(const FieldSpec& spec);

// Whether the frame should show the placeholder rather than real text. A caller that needs to know
// draws the placeholder dimmed instead of as the value.
[[nodiscard]] NLS_UI_API bool FieldShowsPlaceholder(const FieldSpec& spec);
} // namespace NLS::UI
