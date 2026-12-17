#include "UI/Controls/TextArea.h"

#include "UI/Text/UITextMeasure.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
TextArea::TextArea(std::string name, const NLS::Guid nodeGuid)
    : TextField(UIElementType::TextArea, std::move(name), nodeGuid)
{
    TextFieldOptions options;
    options.commitMode = ETextFieldCommitMode::MultiLine;
    options.tabMovesFocus = false;
    TextField::Synchronize({}, options);
}

void TextArea::Synchronize(std::string text, TextFieldOptions options)
{
    options.commitMode = ETextFieldCommitMode::MultiLine;
    options.tabMovesFocus = false;
    TextField::Synchronize(std::move(text), options);
}

NLS::Maths::Vector2 TextArea::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    const float fontSize = static_cast<float>(GetFontPixelSize());
    const float lineHeight = fontSize > 0.0f ? fontSize * 1.25f : 20.0f;
    const std::string& text = GetEditBuffer();
    if (text.empty())
        return { 0.0f, lineHeight };

    // Height follows the wrapped line count: explicit newlines always break, and a paragraph
    // wider than the space available wraps by its measured width. Width is the widest
    // paragraph, so a host that lets the area size itself gets no clipped lines.
    float width = 0.0f;
    uint32_t lines = 0u;
    size_t paragraphStart = 0u;
    const auto measureParagraph = [&](const std::string_view paragraph)
    {
        float paragraphWidth = MeasureTextWidth(paragraph, GetFontPixelSize());
        if (paragraphWidth <= 0.0f)
            paragraphWidth = static_cast<float>(paragraph.size()) * fontSize * 0.6f;
        width = (std::max)(width, paragraphWidth);
        if (availableContentSize.x > 0.0f && paragraphWidth > availableContentSize.x)
            lines += static_cast<uint32_t>(std::ceil(paragraphWidth / availableContentSize.x));
        else
            lines += 1u;
    };
    for (size_t index = 0u; index <= text.size(); ++index)
    {
        if (index == text.size() || text[index] == '\n')
        {
            measureParagraph(std::string_view(text).substr(paragraphStart, index - paragraphStart));
            paragraphStart = index + 1u;
        }
    }
    return { width, static_cast<float>((std::max)(lines, 1u)) * lineHeight };
}
}
