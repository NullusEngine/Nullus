#include "UI/Controls/RichText.h"

namespace NLS::UI
{
RichText::RichText(std::string name, NLS::Guid nodeGuid)
    : Label(UIElementType::RichText, std::move(name), nodeGuid)
{
}

void RichText::SetText(std::string text)
{
    if (!m_spans.empty())
    {
        m_spans.clear();
        MarkPaintDirty();
    }
    Label::SetText(std::move(text));
}

void RichText::SetTextSpans(std::vector<UITextSpan> spans)
{
    if (spans.empty())
    {
        SetText({});
        return;
    }
    if (m_spans == spans)
        return;
    std::string flattened;
    for (const auto& span : spans)
        flattened += span.text;
    Label::SetText(std::move(flattened));
    m_spans = std::move(spans);
    MarkPaintDirty();
}

void RichText::OnPaint(UiPaintContext& context) const
{
    if (IsMasked())
        Label::OnPaint(context);
    else
        PaintTextRun(context, *this, GetText(), m_spans);
}
} // namespace NLS::UI
