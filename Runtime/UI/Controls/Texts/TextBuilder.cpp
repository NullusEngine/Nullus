#include "UI/Controls/Texts/TextBuilder.h"

#include "UI/Controls/Label.h"
#include "UI/Text/UITextMeasure.h"

#include <algorithm>
#include <utility>

namespace NLS::UI
{
uint16_t ResolveTextPixelSize(const ETextRole role)
{
    switch (role)
    {
    case ETextRole::Heading: return 20u;
    case ETextRole::Caption: return 13u;
    case ETextRole::Notice: return 16u;
    case ETextRole::Disabled: return 14u;
    case ETextRole::Label:
    case ETextRole::Body:
    default: return 16u;
    }
}

NLS::Maths::Color ResolveTextColour(const ETextRole role)
{
    switch (role)
    {
    case ETextRole::Heading: return {0.92f, 0.94f, 0.97f, 1.0f};
    case ETextRole::Caption: return {0.58f, 0.60f, 0.64f, 1.0f};
    case ETextRole::Notice: return {0.96f, 0.78f, 0.38f, 1.0f};
    // A disabled role is dimmed rather than hidden: the reason still has to be readable, or the user
    // cannot act on it.
    case ETextRole::Disabled: return {0.52f, 0.53f, 0.56f, 1.0f};
    case ETextRole::Label:
    case ETextRole::Body:
    default: return {0.86f, 0.88f, 0.91f, 1.0f};
    }
}

std::string ResolveTextForWidth(
    const std::string& text,
    const ETextOverflow overflow,
    const float availableWidth,
    const uint16_t pixelSize)
{
    // A width that cannot hold anything is not a reason to hide the text. Eliding to an empty string
    // would leave the caller with nothing to show, and a host that ran out of room is better served by
    // the full string than by an empty one -- it can decide to scroll or reflow.
    if (overflow == ETextOverflow::Allow || availableWidth <= 0.0f)
        return text;

    if (overflow == ETextOverflow::Clip)
    {
        // Cutting without an ellipsis still has to land on a UTF-8 boundary, so the same elide is used
        // and the ellipsis it appends is dropped. A separate cut implementation would be a second place
        // for the boundary arithmetic to be wrong.
        auto elided = ElideToWidth(text, availableWidth, pixelSize);
        if (elided.empty())
            return text;
        const std::string ellipsis = kElideEllipsis;
        if (elided.size() >= ellipsis.size() &&
            elided.compare(elided.size() - ellipsis.size(), ellipsis.size(), ellipsis) == 0)
        {
            elided.erase(elided.size() - ellipsis.size());
        }
        return elided;
    }

    auto elided = ElideToWidth(text, availableWidth, pixelSize);
    // An empty elide means even the ellipsis does not fit. Returning the original keeps the row populated
    // and lets the layout clip it, rather than drawing an empty element that looks like missing data.
    return elided.empty() ? text : elided;
}

std::unique_ptr<UIElement> BuildTextElement(
    const TextSpec& spec,
    const float availableWidth,
    const float availableHeight,
    std::string identity)
{
    const uint16_t pixelSize = spec.pixelSize != 0u ? spec.pixelSize : ResolveTextPixelSize(spec.role);

    auto element = std::make_unique<Label>(std::move(identity));
    element->SetFont(0u, pixelSize);
    element->SetText(ResolveTextForWidth(spec.text, spec.overflow, availableWidth, pixelSize));

    UIStyle style = element->GetStyle();
    style.color = spec.hasColourOverride ? spec.colourOverride : ResolveTextColour(spec.role);
    element->SetStyle(style);

    // A text element is not interactive: it takes no pointer events, so it must not claim a hit. That
    // is the default, and setting it explicitly here documents that the builder decided it.
    element->SetInteractive(false);

    UILayoutParams layout = element->GetLayout();
    if (availableWidth > 0.0f)
        layout.size.x = availableWidth;
    if (availableHeight > 0.0f)
        layout.size.y = availableHeight;
    element->SetLayout(layout);

    return element;
}

std::unique_ptr<UIElement> BuildTextBlock(
    const std::vector<TextSpec>& specs,
    const float availableWidth,
    std::string identity)
{
    auto block = std::make_unique<UIElement>(UIElementType::Panel, std::move(identity));

    UIStyle style = block->GetStyle();
    // A block is a container, not a surface: drawing a background here would put a rectangle behind every
    // group of text lines.
    style.backgroundColor = {0.0f, 0.0f, 0.0f, 0.0f};
    block->SetStyle(style);
    block->SetInteractive(false);

    UILayoutParams layout = block->GetLayout();
    layout.mode = UILayoutMode::Stack;
    layout.spacing = 2.0f;
    if (availableWidth > 0.0f)
        layout.size.x = availableWidth;
    block->SetLayout(layout);

    for (size_t index = 0u; index < specs.size(); ++index)
    {
        auto line = BuildTextElement(specs[index], availableWidth, 0.0f,
            "textBlockLine:" + std::to_string(index));
        block->AddChild(std::move(line));
    }

    return block;
}
} // namespace NLS::UI
