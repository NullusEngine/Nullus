#include "UI/Controls/Slider.h"

#include "UI/Controls/ControlGeometry.h"
#include "UI/Core/UIElement.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace NLS::UI
{
namespace
{
    // The proportions a slider is drawn from: a 5px track groove
    // ("slider horiz" is 17x5) and a 12px round thumb ("slider thumb" is 12x12 in both skins).
    inline constexpr float kTrackThickness = 5.0f;
    inline constexpr float kThumbDiameter = 12.0f;
    inline constexpr float kDefaultTrackLength = 120.0f;

    std::array<float, 4> PaintColor(const NLS::Maths::Color& color, const float opacity)
    {
        return { color.r, color.g, color.b, color.a * opacity };
    }

}

Slider::Slider(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Slider, std::move(name), nodeGuid)
{
    // A slider receives routed pointer events -- that is what dragging is -- so it states its own hit-testability
    // rather than being recognised as a slider by the base constructor's type list.
    SetAccessibilityRole(UIAccessibilityRole::Slider);
    SetInteractive(true);
    AddClass("ui-slider");
}

void Slider::Synchronize(const SliderOptions& options)
{
    const bool rangeChanged = options.range.minimum != m_options.range.minimum ||
        options.range.maximum != m_options.range.maximum ||
        options.range.step != m_options.range.step;
    const double previousValue = m_value;

    m_options = options;
    m_value = Normalise(options.value);

    // A colour or a range change is a repaint; a value change is also a repaint, and neither is a relayout. The
    // track's size comes from the layout, not from the range, so a slider whose range grew does not grow with it.
    if (rangeChanged || previousValue != m_value)
        MarkPaintDirtyForElement();

    // A drag in progress is not reset here. The host is saying what the model now holds, and a model that
    // changed under a drag means the user is still holding the handle -- cancelling would take the gesture away
    // mid-motion.
}

bool Slider::SetSliderValue(const double value)
{
    const double next = Normalise(value);
    if (next == m_value)
        return false;

    m_value = next;
    MarkPaintDirtyForElement();
    return true;
}

void Slider::SetValueProperty(const double value)
{
    // Deliberately ignores the changed report. A document write is not a gesture and has nobody to tell; what matters
    // is that it went through the same clamp-and-snap the drag does, which SetSliderValue guarantees.
    (void)SetSliderValue(value);
}

double Slider::Normalise(const double value) const
{
    // Clamped before snapped: a value outside the range would otherwise snap to the nearest step beyond it and
    // land outside again, and a caller reading the value would see one it never set.
    const auto& range = m_options.range;
    if (!range.IsValid())
        return range.minimum;

    const double clamped = (std::clamp)(value, range.minimum, range.maximum);
    return range.IsDiscrete() ? SnapToStep(clamped, range) : clamped;
}

NLS::Maths::Vector2 Slider::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
{
    (void)availableContentSize;

    // The thumb's height is what the slider needs to be tall enough for, and the track needs room along its axis.
    // A slider that took the whole available extent would stretch its thumb across the panel, which is not what a
    // slider dropped into a row with no size should do.
    const float handle = kThumbDiameter;

    if (m_options.orientation == ESliderOrientation::Vertical)
        return { handle, kDefaultTrackLength };

    return { kDefaultTrackLength, handle };
}

double Slider::TrackFractionForPosition(const NLS::Maths::Rect& trackRect, const NLS::Maths::Vector2 position) const
{
    // The mapping follows the slider's own orientation, which is the whole reason this function exists. The switch
    // it replaces divided by the width unconditionally, which is correct for a horizontal track and wrong for a
    // vertical one -- a vertical slider there would move the handle sideways.
    if (m_options.orientation == ESliderOrientation::Vertical)
    {
        // A vertical slider grows upward: the maximum is at the top, because that is how a numeric axis reads.
        if (trackRect.height <= 0.0f)
            return 0.0;

        const double fraction = 1.0 - static_cast<double>(position.y - trackRect.y) / trackRect.height;
        return (std::clamp)(fraction, 0.0, 1.0);
    }

    if (trackRect.width <= 0.0f)
        return 0.0;

    const double fraction = static_cast<double>(position.x - trackRect.x) / trackRect.width;
    return (std::clamp)(fraction, 0.0, 1.0);
}

void Slider::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::PointerUp)
    {
        event.consumed = OnPointerUp().completed;
        return;
    }
    if (event.type == UIEventType::PointerCancel || event.type == UIEventType::FocusLost)
    {
        (void)OnPointerCancel();
        return;
    }
    const bool pressed = event.type == UIEventType::PointerDown;
    if (!pressed && (event.type != UIEventType::PointerMove || !m_dragging))
        return;
    if (m_options.control.disabled || m_options.control.readOnly)
        return;

    auto track = GetLayoutRect();
    const auto origin = GetSurfaceOrigin(*this);
    track.x = origin.x;
    track.y = origin.y;
    const auto fraction = TrackFractionForPosition(track, event.position);
    const auto previous = m_value;
    if (pressed)
        event.requestPointerCapture = OnPointerDown(fraction).started;
    else
        m_value = Normalise(TrackPositionToValue(fraction, m_options.range));
    if (previous != m_value)
    {
        MarkPaintDirtyForElement();
        NotifyValueChanged(event);
    }

    event.consumed = true;
}

void Slider::OnPaint(UiPaintContext& context) const
{
    if (!context.IsValid())
        return;

    const auto rect = context.ToSurface(GetLayoutRect());
    if (rect.width <= 0.0f || rect.height <= 0.0f)
        return;

    const bool vertical = m_options.orientation == ESliderOrientation::Vertical;
    const float opacity = (std::clamp)(GetStyle().opacity, 0.0f, 1.0f);
    if (opacity <= 0.0f)
        return;

    const auto& style = GetStyle();
    // The style's background colour is the track groove and its text colour is the thumb, as they were
    // when the shared background block painted them: suppressing that block (PaintsBackground) only
    // stops the groove colour filling the whole element, it does not change what the colours mean.
    auto trackColor = style.backgroundColor;
    auto thumbColor = style.color;

    const bool disabled = !style.enabled || m_options.control.disabled || m_options.control.readOnly;
    if (disabled)
    {
        // A thumb the user cannot move takes the groove's colour partway, so it greys into the track
        // instead of keeping the saturated look of an enabled one.
        thumbColor = MixColor(thumbColor, trackColor, 0.55f);
    }
    else if (m_dragging || IsHovered())
    {
        thumbColor = MixColor(thumbColor, NLS::Maths::Color{ 1.0f, 1.0f, 1.0f, thumbColor.a }, 0.18f);
    }

    const float along = vertical ? rect.height : rect.width;
    const float across = vertical ? rect.width : rect.height;
    // thumb has a fixed size in its skin and the element it sits in is at least that tall
    // wherever a slider is placed; a shorter element keeps a thumb that fits it rather than one
    // clipped by the row.
    const float thumbSize = (std::min)(kThumbDiameter, across);
    const float trackThickness = (std::min)(kTrackThickness, across);
    const float thumbRadius = thumbSize * 0.5f;

    // The handle, placed by the same geometry a host would use to place its own. Its centre travels
    // between the track's ends inset by its own radius, so at either extreme the whole thumb is
    // still on the groove.
    const SliderGeometry geometry = GetGeometry(along, thumbSize);
    auto& snapshot = context.Snapshot();
    const auto clipIndex = context.GetClipIndex();
    const auto depth = static_cast<uint64_t>(context.GetDepth());

    // The groove, as a pill running between the thumb centre's two extremes and centred across the
    // element. A groove drawn edge to edge would show square ends past where the thumb can reach.
    const float grooveHalf = trackThickness * 0.5f;
    if (vertical)
    {
        const float centreX = rect.x + across * 0.5f;
        AddRoundedRect(
            snapshot,
            centreX - grooveHalf, rect.y + thumbRadius,
            centreX + grooveHalf, rect.y + along - thumbRadius,
            grooveHalf, PaintColor(trackColor, opacity), clipIndex, depth);
    }
    else
    {
        const float centreY = rect.y + across * 0.5f;
        AddRoundedRect(
            snapshot,
            rect.x + thumbRadius, centreY - grooveHalf,
            rect.x + along - thumbRadius, centreY + grooveHalf,
            grooveHalf, PaintColor(trackColor, opacity), clipIndex, depth);
    }

    float centreX = 0.0f;
    float centreY = 0.0f;
    if (vertical)
    {
        centreX = rect.x + across * 0.5f;
        centreY = rect.y + along - geometry.handleCentre;
    }
    else
    {
        centreX = rect.x + geometry.handleCentre;
        centreY = rect.y + across * 0.5f;
    }

    // The thumb, as skin draws it: a round knob with a dark rim and a soft shadow, not a bar
    // spanning the element. The rim is the thumb colour darkened toward black, so a pale thumb in
    // either skin keeps a readable edge against the groove and the panel behind it.
    const auto thumbBorder = MixColor(thumbColor, NLS::Maths::Color{ 0.0f, 0.0f, 0.0f, thumbColor.a }, 0.62f);
    snapshot.AddFilledCircle(
        { centreX, centreY + 1.0f }, thumbRadius,
        { 0.0f, 0.0f, 0.0f, 0.35f * opacity }, 24u, clipIndex, depth + 1u);
    snapshot.AddFilledCircle(
        { centreX, centreY }, thumbRadius,
        PaintColor(thumbBorder, opacity), 24u, clipIndex, depth + 2u);
    if (thumbRadius > 1.0f)
    {
        snapshot.AddFilledCircle(
            { centreX, centreY }, thumbRadius - 1.0f,
            PaintColor(thumbColor, opacity), 24u, clipIndex, depth + 3u);
        // A small pale patch toward the top-left stands in for the skin texture's gradient: flat
        // discs read as holes at this size, and the patch is what keeps the knob reading as raised.
        snapshot.AddFilledCircle(
            { centreX - thumbRadius * 0.28f, centreY - thumbRadius * 0.28f }, thumbRadius * 0.42f,
            { 1.0f, 1.0f, 1.0f, 0.30f * opacity }, 16u, clipIndex, depth + 4u);
    }
}

void Slider::NotifyValueChanged(UIEvent& source)
{
    UIEvent changed = source;
    changed.type = UIEventType::ValueChanged;
    changed.target = this;
    changed.currentTarget = this;
    changed.phase = UIEventPhase::Target;
    changed.consumed = false;
    changed.defaultPrevented = false;
    changed.propagationStopped = false;
    InvokeEventListeners(changed, true);
    InvokeEventListeners(changed, false);
}

ControlResult Slider::OnPointerDown(const double position)
{
    ControlResult result{};

    // A slider that cannot be interacted with still answers the gesture truthfully -- nothing started -- rather
    // than silently swallowing it, so the router can decide what else should see the press.
    if (m_options.control.disabled || m_options.control.readOnly)
        return result;

    // A press on the track jumps the handle there. Every slider does this, and without it a track longer than a
    // handle is unusable at the far ends.
    m_value = Normalise(TrackPositionToValue(position, m_options.range));
    m_dragPixels = 0.0;
    m_dragging = true;

    result.started = true;
    result.active = true;
    result.changed = true;
    return result;
}

ControlResult Slider::OnPointerMove(const double delta, const float trackLength)
{
    ControlResult result{};

    if (!m_dragging)
        return result;

    // The delta accumulates rather than being applied step by step: each frame's rounding would otherwise stack
    // up over a long drag, and the handle would end up a few steps away from where the pointer went.
    m_dragPixels += delta;

    const double candidate = DragSliderValue(m_options.value, m_dragPixels, trackLength, m_options.range,
        m_options.fineDrag);
    const double next = Normalise(candidate);

    if (next != m_value)
    {
        m_value = next;
        result.changed = true;
    }

    result.active = true;
    return result;
}

ControlResult Slider::OnPointerUp()
{
    ControlResult result{};

    if (!m_dragging)
        return result;

    m_dragging = false;
    m_dragPixels = 0.0;

    result.active = true;
    result.changed = true;
    result.completed = true;
    return result;
}

ControlResult Slider::OnPointerCancel()
{
    ControlResult result{};

    if (!m_dragging)
        return result;

    m_dragging = false;
    m_dragPixels = 0.0;

    result.active = true;
    result.canceled = true;
    return result;
}

ControlResult Slider::Step(const int32_t steps)
{
    ControlResult result{};

    if (m_options.control.disabled || m_options.control.readOnly)
        return result;
    if (steps == 0)
        return result;

    const auto& range = m_options.range;
    if (!range.IsValid())
        return result;

    // A slider with a step moves by that step; one without moves by a tenth of the range. Moving by the whole
    // range per arrow press would make a continuous slider unusable from the keyboard.
    const double increment = range.IsDiscrete()
        ? range.step * static_cast<double>(steps)
        : (range.maximum - range.minimum) * kSliderFineDragFactor * static_cast<double>(steps);

    const double next = Normalise(m_value + increment);
    if (next == m_value)
        return result;

    m_value = next;
    result.changed = true;
    result.active = true;
    return result;
}

SliderGeometry Slider::GetGeometry(const float trackLength, const float handleWidth) const
{
    return BuildSliderGeometry(m_value, m_options.range, trackLength, handleWidth);
}
} // namespace NLS::UI
