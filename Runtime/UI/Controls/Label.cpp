#include "UI/Controls/Label.h"
#include "UI/Text/UITextPaint.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
size_t CountCodepoints(std::string_view text)
{
    return static_cast<size_t>(std::count_if(text.begin(), text.end(), [](unsigned char byte) {
        return (byte & 0xc0u) != 0x80u;
    }));
}
}

Label::Label(std::string name, NLS::Guid nodeGuid) : Label(UIElementType::Text, std::move(name), nodeGuid)
{
}

Label::Label(UIElementType type, std::string name, NLS::Guid nodeGuid)
    : UIElement(type, std::move(name), nodeGuid)
{
}

void Label::SetText(std::string text)
{
    if (m_text == text)
        return;
    m_text = std::move(text);
    MarkLayoutDirty();
    MarkPaintDirty();
}

void Label::SetMasked(bool masked)
{
    if (m_masked == masked)
        return;
    m_masked = masked;
    MarkPaintDirty();
}

NLS::Maths::Vector2 Label::MeasureContent(NLS::Maths::Vector2) const
{
    if (m_text.empty())
        return {};

    const float pixelSize = static_cast<float>(GetFontPixelSize());
    return {static_cast<float>(CountCodepoints(m_text)) * pixelSize * 0.6f, pixelSize * 1.25f};
}

void Label::OnPaint(UiPaintContext& context) const
{
    if (m_masked)
        PaintTextRun(context, *this, std::string(CountCodepoints(m_text), '*'));
    else
        PaintTextRun(context, *this, m_text);
}
} // namespace NLS::UI
