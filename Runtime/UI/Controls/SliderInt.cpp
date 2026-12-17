#include "UI/Controls/SliderInt.h"

#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
SliderInt::SliderInt(std::string name, const NLS::Guid nodeGuid)
    : BaseField<int>(std::move(name), nodeGuid)
{
    SetInteractive(true);
}

void SliderInt::SetRange(const int minimum, const int maximum)
{
    m_minimum = (std::min)(minimum, maximum);
    m_maximum = (std::max)(minimum, maximum);
    SetSliderValue(GetValue());
}

void SliderInt::SetSliderValue(const int value)
{
    SetFieldValue((std::clamp)(value, m_minimum, m_maximum));
}

float SliderInt::GetNormalizedValue() const
{
    if (m_maximum == m_minimum)
        return 0.0f;
    return static_cast<float>(GetValue() - m_minimum) / static_cast<float>(m_maximum - m_minimum);
}

void SliderInt::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const auto& style = GetStyle();
    const float trackHeight = 4.0f;
    const float trackY = rect.y + (rect.height - trackHeight) * 0.5f;
    context.Snapshot().AddQuad(rect.x, trackY, rect.x + rect.width, trackY + trackHeight,
        { style.color.r, style.color.g, style.color.b, style.opacity }, clipIndex, 0u, depth);

    const float handleWidth = 10.0f;
    const float handleX = rect.x + (rect.width - handleWidth) * GetNormalizedValue();
    context.Snapshot().AddQuad(handleX, rect.y + 2.0f, handleX + handleWidth, rect.y + rect.height - 2.0f,
        { style.color.r, style.color.g, style.color.b, style.opacity }, clipIndex, 0u, depth + 1u);
}

void SliderInt::OnDefaultAction(UIEvent& event)
{
    if (event.type != UIEventType::PointerDown && event.type != UIEventType::Click)
        return;
    const auto rect = GetLayoutRect();
    if (rect.width <= 0.0f)
        return;
    const float normalized = (std::clamp)((event.position.x - rect.x) / rect.width, 0.0f, 1.0f);
    const int value = m_minimum + static_cast<int>(std::lround(normalized * static_cast<float>(m_maximum - m_minimum)));
    SetSliderValue(value);
    event.consumed = true;
}
}
