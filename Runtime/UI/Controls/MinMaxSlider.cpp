#include "UI/Controls/MinMaxSlider.h"

#include "UI/Controls/ControlGeometry.h"
#include "UI/Rendering/UiPaintContext.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace NLS::UI
{
namespace
{
    // min-max geometry: the same 5px groove as a plain slider, a 12px range bar (its
    // "minmax slider thumb" texture is 16x12), and a travel inset of half that thumb width so
    // the bar's ends stay on the groove at the extremes.
    inline constexpr float kTrackThickness = 5.0f;
    inline constexpr float kBarHeight = 12.0f;
    inline constexpr float kTravelInset = 8.0f;
    inline constexpr float kGripLength = 4.0f;
    inline constexpr float kBarCornerRadius = 3.0f;

    float PositionForNormalized(const float normalized, const float start, const float length)
    {
        const float usable = (std::max)(0.0f, length - 2.0f * kTravelInset);
        return start + kTravelInset + (std::clamp)(normalized, 0.0f, 1.0f) * usable;
    }

    float NormalizedForPosition(const float position, const float start, const float length)
    {
        const float usable = length - 2.0f * kTravelInset;
        if (usable <= 0.0f)
            return 0.0f;
        return (std::clamp)((position - start - kTravelInset) / usable, 0.0f, 1.0f);
    }

    std::array<float, 4> PaintColor(const NLS::Maths::Color& color, const float alpha)
    {
        return { color.r, color.g, color.b, alpha };
    }
}

MinMaxSlider::MinMaxSlider(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::MinMaxSlider, std::move(name), nodeGuid)
{
    SetInteractive(true);
    SetAccessibilityRole(UIAccessibilityRole::Slider);
    AddClass("min-max-slider");
}

void MinMaxSlider::SetLowLimit(const float value)
{
    MarkPaintDirty();
    m_minimum = value;
    if (m_maximum < m_minimum)
        m_maximum = m_minimum;
    SetValues(m_low, m_high);
}

void MinMaxSlider::SetHighLimit(const float value)
{
    MarkPaintDirty();
    m_maximum = value;
    if (m_minimum > m_maximum)
        m_minimum = m_maximum;
    SetValues(m_low, m_high);
}

void MinMaxSlider::SetRange(const float minimum, const float maximum)
{
    MarkPaintDirty();
    m_minimum = (std::min)(minimum, maximum);
    m_maximum = (std::max)(minimum, maximum);
    SetValues(m_low, m_high);
}

void MinMaxSlider::SetValues(const float low, const float high)
{
    const float nextLow = (std::clamp)(low, m_minimum, m_maximum);
    const float nextHigh = (std::clamp)(high, nextLow, m_maximum);
    if (nextLow == m_low && nextHigh == m_high)
        return;
    m_low = nextLow;
    m_high = nextHigh;
    MarkPaintDirty();
    if (OnValueChanged)
        OnValueChanged(m_low, m_high);
}

float MinMaxSlider::Normalize(const float value) const
{
    if (m_maximum == m_minimum)
        return 0.0f;
    return (value - m_minimum) / (m_maximum - m_minimum);
}

float MinMaxSlider::ValueAt(const float normalized) const
{
    return m_minimum + (std::clamp)(normalized, 0.0f, 1.0f) * (m_maximum - m_minimum);
}

void MinMaxSlider::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;
    const auto& style = GetStyle();
    const auto clip = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const bool horizontal = m_direction == UISliderDirection::Horizontal;
    const float opacity = (std::clamp)(style.opacity, 0.0f, 1.0f);

    const float along = horizontal ? rect.width : rect.height;
    const float across = horizontal ? rect.height : rect.width;
    const float alongStart = horizontal ? rect.x : rect.y;
    const float lowPos = PositionForNormalized(Normalize(m_low), alongStart, along);
    const float highPos = PositionForNormalized(Normalize(m_high), alongStart, along);

    // Shades derived from the one authored colour, as the groove, bar and grips relate in
    // skin: groove darkest, bar mid-grey, grips dark again so they read at the ends.
    const auto black = NLS::Maths::Color{ 0.0f, 0.0f, 0.0f, style.color.a };
    const auto trackColor = PaintColor(MixColor(style.color, black, 0.78f), opacity);
    const auto barColor = PaintColor(MixColor(style.color, black, 0.55f), opacity);
    const auto gripColor = PaintColor(MixColor(style.color, black, 0.72f), opacity);
    const auto activeGripColor = PaintColor(
        MixColor(MixColor(style.color, black, 0.72f), NLS::Maths::Color{ 1.0f, 1.0f, 1.0f, style.color.a }, 0.25f),
        opacity);

    const float trackThickness = (std::min)(kTrackThickness, across);
    const float grooveHalf = trackThickness * 0.5f;
    const float centreAcross = (horizontal ? rect.y : rect.x) + across * 0.5f;
    const float travelStart = alongStart + kTravelInset;
    const float travelEnd = alongStart + along - kTravelInset;
    auto& snapshot = context.Snapshot();
    if (horizontal)
    {
        AddRoundedRect(
            snapshot,
            travelStart, centreAcross - grooveHalf, travelEnd, centreAcross + grooveHalf,
            grooveHalf, trackColor, clip, depth);
    }
    else
    {
        AddRoundedRect(
            snapshot,
            centreAcross - grooveHalf, travelStart, centreAcross + grooveHalf, travelEnd,
            grooveHalf, trackColor, clip, depth);
    }

    // The range bar, with an end grip triangle at each side. A collapsed range still draws a
    // thumb-wide bar, clamped to the travel ends.
    float barStart = (std::min)(lowPos, highPos);
    float barEnd = (std::max)(lowPos, highPos);
    if (barEnd - barStart < kBarHeight)
    {
        barEnd = barStart + kBarHeight;
        if (barEnd > travelEnd)
        {
            barEnd = travelEnd;
            barStart = (std::max)(travelStart, barEnd - kBarHeight);
        }
    }
    const float barCross = (std::min)(kBarHeight, across);
    const float barHalfCross = barCross * 0.5f;
    const auto lowGrip = m_activeHandle == 0 ? activeGripColor : gripColor;
    const auto highGrip = m_activeHandle == 1 ? activeGripColor : gripColor;
    if (horizontal)
    {
        snapshot.AddTriangle(
            { barStart, centreAcross - barHalfCross }, { barStart, centreAcross + barHalfCross },
            { barStart - kGripLength, centreAcross }, lowGrip, clip, depth + 1u);
        snapshot.AddTriangle(
            { barEnd, centreAcross - barHalfCross }, { barEnd, centreAcross + barHalfCross },
            { barEnd + kGripLength, centreAcross }, highGrip, clip, depth + 1u);
        AddRoundedRect(
            snapshot,
            barStart, centreAcross - barHalfCross, barEnd, centreAcross + barHalfCross,
            (std::min)(kBarCornerRadius, barHalfCross), barColor, clip, depth + 2u);
    }
    else
    {
        snapshot.AddTriangle(
            { centreAcross - barHalfCross, barStart }, { centreAcross + barHalfCross, barStart },
            { centreAcross, barStart - kGripLength }, lowGrip, clip, depth + 1u);
        snapshot.AddTriangle(
            { centreAcross - barHalfCross, barEnd }, { centreAcross + barHalfCross, barEnd },
            { centreAcross, barEnd + kGripLength }, highGrip, clip, depth + 1u);
        AddRoundedRect(
            snapshot,
            centreAcross - barHalfCross, barStart, centreAcross + barHalfCross, barEnd,
            (std::min)(kBarCornerRadius, barHalfCross), barColor, clip, depth + 2u);
    }
}

void MinMaxSlider::OnDefaultAction(UIEvent& event)
{
    if (!GetStyle().enabled || event.type == UIEventType::FocusLost || event.type == UIEventType::PointerCancel)
    {
        m_activeHandle = -1;
        return;
    }
    if (event.type == UIEventType::KeyDown)
    {
        const bool forward = event.keyCode == 39u || event.keyCode == 40u;
        const bool backward = event.keyCode == 37u || event.keyCode == 38u;
        if (forward || backward)
        {
            const float delta = forward ? m_step : -m_step;
            if (m_focusHandle == 0)
                SetValues((std::min)(m_high, m_low + delta), m_high);
            else
                SetValues(m_low, (std::max)(m_low, m_high + delta));
            event.consumed = true;
        }
        else if (event.keyCode == 36u)
        {
            SetValues(m_minimum, m_high);
            event.consumed = true;
        }
        else if (event.keyCode == 35u)
        {
            SetValues(m_low, m_maximum);
            event.consumed = true;
        }
        return;
    }
    const auto rect = GetLayoutRect();
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;
    const auto origin = GetSurfaceOrigin(*this);
    // The same inset mapping the paint uses, so a press lands on the handle it visually hits.
    const float normalized = m_direction == UISliderDirection::Horizontal
        ? NormalizedForPosition(event.position.x - origin.x, 0.0f, rect.width)
        : NormalizedForPosition(event.position.y - origin.y, 0.0f, rect.height);
    const float lowDistance = std::abs(normalized - Normalize(m_low));
    const float highDistance = std::abs(normalized - Normalize(m_high));
    if (event.type == UIEventType::PointerDown)
    {
        m_focusHandle = lowDistance <= highDistance ? 0 : 1;
        m_activeHandle = m_focusHandle;
        event.requestPointerCapture = true;
    }
    if (m_activeHandle < 0)
        return;
    if (event.type == UIEventType::PointerDown || event.type == UIEventType::PointerMove)
    {
        const float value = ValueAt(normalized);
        if (m_activeHandle == 0)
            SetValues((std::min)(value, m_high), m_high);
        else
            SetValues(m_low, (std::max)(value, m_low));
        event.consumed = true;
    }
    if (event.type == UIEventType::PointerUp)
    {
        m_activeHandle = -1;
        event.consumed = true;
    }
}
}
