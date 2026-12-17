#include "UI/Controls/InputFields/FieldBuilder.h"

#include "UI/Documents/UIElementFactory.h"

namespace NLS::UI
{
FieldFrameColors ResolveFieldFrame(
    const EFieldFrame frame,
    const bool readOnly,
    const FieldAppearanceOptions& options)
{
    FieldFrameColors colors;
    colors.background = options.background;
    colors.border = options.border;
    colors.text = options.text;

    // Read-only comes first because it outranks focus: a field the user cannot type into must not light
    // up on focus, or the frame promises an edit it will not accept.
    if (readOnly || frame == EFieldFrame::Disabled)
    {
        colors.background = options.backgroundDisabled;
        colors.text = options.textDisabled;
        colors.border = options.border;
        return colors;
    }

    switch (frame)
    {
    case EFieldFrame::Focused:
        colors.background = options.backgroundFocused;
        colors.border = options.borderFocused;
        break;
    case EFieldFrame::Mixed:
        // Mixed is still editable, so it keeps the normal frame. Only the text differs, and the caller
        // decides that through ResolveFieldDisplayText.
        break;
    case EFieldFrame::Unavailable:
        colors.background = options.backgroundDisabled;
        colors.text = options.textDisabled;
        break;
    case EFieldFrame::Normal:
    case EFieldFrame::Disabled:
    default:
        break;
    }

    return colors;
}

std::string ResolveFieldDisplayText(const FieldSpec& spec)
{
    if (!spec.text.empty())
        return spec.text;
    return spec.placeholder;
}

bool FieldShowsPlaceholder(const FieldSpec& spec)
{
    // A placeholder is shown only when there is no text to show. A field that draws its placeholder over
    // a real value would show the user "Enter a name" instead of the name.
    return spec.text.empty() && !spec.placeholder.empty();
}

std::unique_ptr<UIElement> BuildFieldFrame(
    const FieldSpec& spec,
    const FieldAppearanceOptions& options)
{
    const auto colors = ResolveFieldFrame(spec.frame, spec.readOnly, options);
    const std::string displayText = ResolveFieldDisplayText(spec);

    auto element = CreateElement(UIElementType::TextField, spec.identity);

    UIStyle style = element->GetStyle();
    style.backgroundColor = colors.background;
    style.color = colors.text;
    // A read-only field takes no pointer or keyboard events. `interactive` is the flag that decides
    // whether the router offers it a hit; `enabled` would also skip drawing its subtree, which is not
    // what a read-only field wants -- it has to stay visible and selectable.
    style.interactive = !spec.readOnly && spec.frame != EFieldFrame::Disabled;
    element->SetStyle(style);

    // The placeholder is dimmed rather than shown as the value, and it is only set when there is no text,
    // so the control drawing into this frame can tell the two apart by reading the text back.
    element->SetText(displayText);
    if (FieldShowsPlaceholder(spec))
    {
        UIStyle placeholderStyle = element->GetStyle();
        placeholderStyle.color = options.placeholder;
        element->SetStyle(placeholderStyle);
    }

    UILayoutParams layout = element->GetLayout();
    if (spec.width > 0.0f)
        layout.size.x = spec.width;
    if (spec.height > 0.0f)
        layout.size.y = spec.height;
    element->SetLayout(layout);

    return element;
}
} // namespace NLS::UI
