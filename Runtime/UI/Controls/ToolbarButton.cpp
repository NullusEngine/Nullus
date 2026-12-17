#include "UI/Controls/ToolbarButton.h"

#include "UI/Text/UITextMeasure.h"

#include <algorithm>

namespace NLS::UI
{
ToolbarButton::ToolbarButton(std::string name, const NLS::Guid nodeGuid)
    : Button(std::move(name), nodeGuid)
{
}

void ToolbarButton::SetIcon(const uint64_t textureId, const uint32_t generation, const NLS::Maths::Vector2 size)
{
    if (m_iconTextureId == textureId && m_iconGeneration == generation && m_iconSize.x == size.x && m_iconSize.y == size.y)
        return;
    m_iconTextureId = textureId;
    m_iconGeneration = generation;
    m_iconSize = size;
    MarkLayoutDirty();
    MarkPaintDirtyForElement();
}

void ToolbarButton::SetIconTextureId(const uint64_t textureId)
{
    SetIcon(textureId, 0u, m_iconSize);
}

NLS::Maths::Vector2 ToolbarButton::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    const float fontSize = static_cast<float>(GetFontPixelSize());
    const float lineHeight = fontSize > 0.0f ? fontSize * 1.25f : 20.0f;

    float width = 12.0f;
    float height = lineHeight + 4.0f;
    const bool hasText = !GetButtonText().empty();
    const bool hasIcon = m_iconTextureId != 0u;
    if (hasIcon)
    {
        width += m_iconSize.x;
        height = (std::max)(height, m_iconSize.y + 4.0f);
        if (hasText)
            width += 4.0f;
    }
    if (hasText)
    {
        float textWidth = MeasureTextWidth(GetButtonText(), GetFontPixelSize());
        if (textWidth <= 0.0f)
            textWidth = static_cast<float>(GetButtonText().size()) * fontSize * 0.6f;
        width += textWidth;
    }
    if (availableContentSize.x > 0.0f && width > availableContentSize.x && !hasIcon)
        width = availableContentSize.x;
    return { width, height };
}

NLS::Maths::Rect ToolbarButton::IconRect(const NLS::Maths::Rect& rect) const
{
    const float x = GetButtonText().empty()
        ? rect.x + (rect.width - m_iconSize.x) * 0.5f
        : rect.x + 6.0f;
    const float y = rect.y + (rect.height - m_iconSize.y) * 0.5f;
    return { x, y, m_iconSize.x, m_iconSize.y };
}

void ToolbarButton::OnPaint(UiPaintContext& context) const
{
    Button::OnPaint(context);
    if (m_iconTextureId == 0u || !context.IsValid())
        return;

    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;
    const auto icon = IconRect(rect);
    const float opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
    context.Snapshot().AddTexturedQuad(
        icon.x, icon.y, icon.x + icon.width, icon.y + icon.height,
        { 0.0f, 0.0f }, { 1.0f, 1.0f },
        { 1.0f, 1.0f, 1.0f, opacity },
        context.GetClipIndex(), m_iconTextureId,
        static_cast<uint64_t>(context.GetDepth()) + 1u,
        m_iconGeneration);
}
}
