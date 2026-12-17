#include "UI/Controls/GradientField.h"

#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
namespace
{
    float LinearToGamma(const float linear)
    {
        return linear <= 0.0031308f
            ? linear * 12.92f
            : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    }
}

GradientField::GradientField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::GradientField, std::move(name), nodeGuid)
{
    AddClass("gradient-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
}

void GradientField::Synchronize(const GradientFieldOptions& options)
{
    m_options = options;
    SetEnabled(!options.control.disabled && !options.control.readOnly);
    MarkPaintDirtyForElement();
}

Maths::Vector2 GradientField::MeasureContent(const Maths::Vector2 availableContentSize) const
{
    (void)availableContentSize;
    return { 140.0f, 20.0f };
}

void GradientField::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto rect = context.ToSurface(GetLayoutRect());
    constexpr float kInset = 2.0f;
    if (rect.width <= kInset * 2.0f || rect.height <= kInset * 2.0f)
        return;

    const auto clipIndex = context.GetClipIndex();
    const auto sortKey = static_cast<uint64_t>(context.GetDepth());
    const float opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
    const float left = rect.x + kInset;
    const float top = rect.y + kInset;
    const float width = rect.width - kInset * 2.0f;
    const float height = rect.height - kInset * 2.0f;

    if (m_options.mixed)
    {
        context.Snapshot().AddQuad(left, top, left + width, top + height,
            { 0.40f, 0.40f, 0.40f, opacity }, clipIndex, 0u, sortKey);
        return;
    }

    // 64 samples: at the old 24 the banding was visible on a 300px field; the bar is continuous.
    constexpr size_t sampleCount = 64u;
    for (size_t index = 0u; index < sampleCount; ++index)
    {
        auto color = EvaluateGradient(m_options.gradient,
            static_cast<float>(index) / static_cast<float>(sampleCount - 1u));
        if (m_options.linearColorSpace)
            color = { LinearToGamma(color.r), LinearToGamma(color.g), LinearToGamma(color.b), color.a };
        const float segmentLeft = left + width * static_cast<float>(index) / static_cast<float>(sampleCount);
        const float segmentRight = left + width * static_cast<float>(index + 1u) / static_cast<float>(sampleCount);
        context.Snapshot().AddQuad(segmentLeft, top, segmentRight, top + height,
            { color.r, color.g, color.b, color.a * opacity }, clipIndex, 0u, sortKey);
    }
}

void GradientField::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::Click)
        return;
    if (OnOpenEditor && GetStyle().enabled)
    {
        OnOpenEditor(event.position);
        event.consumed = true;
    }
}
}
