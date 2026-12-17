#include "UI/Controls/ProgressBar.h"

#include "UI/Controls/ControlGeometry.h"
#include "UI/Rendering/UiPaintContext.h"
#include "UI/Controls/Label.h"

#include <algorithm>
#include <array>

namespace NLS::UI
{
ProgressBar::ProgressBar(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ProgressBar, std::move(name), nodeGuid)
{
    AddClass("progress-bar");
    SetInteractive(false);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    layout.align = UIAlign::Center;
    SetLayout(layout);
    auto label = std::make_unique<Label>("progress-title");
    label->AddClass("progress-bar__title");
    m_label = &static_cast<Label&>(AddChild(std::move(label)));
}

void ProgressBar::SetRange(const float minimum, const float maximum)
{
    m_minimum = (std::min)(minimum, maximum);
    m_maximum = (std::max)(minimum, maximum);
    SetProgressValue(m_value);
}

void ProgressBar::SetProgressValue(const float value)
{
    const float clamped = (std::clamp)(value, m_minimum, m_maximum);
    if (clamped == m_value)
        return;
    m_value = clamped;
    MarkPaintDirty();
    if (OnValueChanged)
        OnValueChanged(m_value);
    UIEvent event;
    event.type = UIEventType::ValueChanged;
    event.target = this;
    event.currentTarget = this;
    event.phase = UIEventPhase::Target;
    InvokeEventListeners(event, false);
}

void ProgressBar::SetValueWithoutNotify(const float value)
{
    m_value = (std::clamp)(value, m_minimum, m_maximum);
    MarkPaintDirty();
}

void ProgressBar::SetLowValue(const float value)
{
    m_minimum = value;
    if (m_maximum < m_minimum)
        m_maximum = m_minimum;
    SetValueWithoutNotify(m_value);
}

void ProgressBar::SetHighValue(const float value)
{
    m_maximum = value;
    if (m_minimum > m_maximum)
        m_minimum = m_maximum;
    SetValueWithoutNotify(m_value);
}

void ProgressBar::SetValueProperty(const float value)
{
    SetValueWithoutNotify(value);
}

void ProgressBar::SetTitle(std::string title)
{
    SetTitleProperty(std::move(title));
}

void ProgressBar::SetTitleProperty(std::string title)
{
    m_title = std::move(title);
    if (m_label)
        m_label->SetText(m_title);
    MarkLayoutDirty();
    MarkPaintDirty();
}

float ProgressBar::GetNormalizedValue() const
{
    if (m_maximum == m_minimum)
        return 0.0f;
    return (m_value - m_minimum) / (m_maximum - m_minimum);
}

void ProgressBar::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;
    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;
    const auto& style = GetStyle();
    const auto clip = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());
    const float opacity = (std::clamp)(style.opacity, 0.0f, 1.0f);
    // The track takes the authored background colour; with none authored it derives from the
    // fill colour toward black, so an unstyled bar still separates track from fill. Both parts
    // are rounded.
    const auto trackColor = style.backgroundColor.a > 0.0f
        ? style.backgroundColor
        : MixColor(style.color, NLS::Maths::Color{ 0.0f, 0.0f, 0.0f, style.color.a }, 0.80f);
    const std::array<float, 4> trackPaint{ trackColor.r, trackColor.g, trackColor.b, trackColor.a * opacity };
    const std::array<float, 4> fillPaint{ style.color.r, style.color.g, style.color.b, style.color.a * opacity };
    auto& snapshot = context.Snapshot();
    const float radius = (std::min)(4.0f, (std::min)(rect.width, rect.height) * 0.5f);
    AddRoundedRect(
        snapshot,
        rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
        radius, trackPaint, clip, depth);

    const float normalized = (std::clamp)(GetNormalizedValue(), 0.0f, 1.0f);
    if (normalized > 0.0f && rect.width > 4.0f && rect.height > 4.0f)
    {
        // The fill sits 2px inside the track, proportionally to the inner width, so its rounded
        // end never spills past the track's own corner.
        const float innerWidth = rect.width - 4.0f;
        const float fillWidth = innerWidth * normalized;
        if (fillWidth > 0.0f)
        {
            const float fillRadius = (std::min)(3.0f, (rect.height - 4.0f) * 0.5f);
            AddRoundedRect(
                snapshot,
                rect.x + 2.0f, rect.y + 2.0f, rect.x + 2.0f + fillWidth, rect.y + rect.height - 2.0f,
                fillRadius, fillPaint, clip, depth + 1u);
        }
    }
}
}
