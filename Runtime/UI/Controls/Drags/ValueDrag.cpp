#include "UI/Controls/Drags/ValueDrag.h"

#include <algorithm>

namespace NLS::UI
{
ValueDrag::ValueDrag() = default;
ValueDrag::~ValueDrag() = default;

namespace
{
    // The travel that maps to the full range. A caller that has a track passes its length; one that does
    // not gets this, which is a sensible amount to move a number by dragging in open space.
    constexpr double kDefaultPixelsPerRange = 200.0;
}

void ValueDrag::Begin(const double value, const ValueDragOptions& options)
{
    if (m_state == EValueDragState::Dragging)
        return;

    m_state = EValueDragState::Dragging;
    m_options = options;
    m_original = value;
    m_current = value;
    m_lastReported = value;
    m_accumulated = 0.0;
}

ValueDragResult ValueDrag::Update(const double pixels)
{
    if (m_state != EValueDragState::Dragging)
        return MakeResult(m_state, false);

    m_accumulated += pixels;

    const double previous = m_current;
    m_current = ComputeValue();
    m_lastReported = m_current;

    return MakeResult(EValueDragState::Dragging, m_current != previous);
}

ValueDragResult ValueDrag::Complete()
{
    if (m_state != EValueDragState::Dragging)
        return MakeResult(m_state, false);

    const double previous = m_current;
    m_current = ComputeValue();
    m_state = EValueDragState::Idle;

    // The state reports Completed for one call, so a caller can commit an undo step exactly once without
    // having to compare values itself. The next call reports Idle.
    auto result = MakeResult(EValueDragState::Completed, m_current != previous || m_accumulated != 0.0);
    m_lastReported = m_current;
    return result;
}

ValueDragResult ValueDrag::Cancel()
{
    if (m_state != EValueDragState::Dragging)
        return MakeResult(m_state, false);

    m_state = EValueDragState::Idle;
    m_current = m_original;
    m_accumulated = 0.0;
    m_lastReported = m_original;
    return MakeResult(EValueDragState::Cancelled, false);
}

void ValueDrag::SetFine(const bool fine)
{
    // Only the factor changes; m_accumulated stays. The value is recomputed from the accumulated distance,
    // so toggling precision mid-drag changes the rate from here on without the value jumping.
    if (m_options.fine == fine)
        return;

    m_options.fine = fine;
    m_current = ComputeValue();
    m_lastReported = m_current;
}

double ValueDrag::ComputeValue() const
{
    const double pixelsPerRange =
        m_options.pixelsPerRange > 0.0f ? m_options.pixelsPerRange : kDefaultPixelsPerRange;

    const double factor = m_options.fine ? kSliderFineDragFactor : 1.0;
    const double range = m_options.range.maximum - m_options.range.minimum;
    if (range <= 0.0)
        return m_options.range.minimum;

    // Computed from the origin plus the accumulated distance, not by accumulating value deltas. A pixel of
    // rounding per frame is invisible; a hundred of them are not.
    const double candidate =
        m_original + (m_accumulated * factor / pixelsPerRange) * range;

    return SnapToStep(std::clamp(candidate, m_options.range.minimum, m_options.range.maximum), m_options.range);
}

ValueDragResult ValueDrag::MakeResult(const EValueDragState state, const bool changed) const
{
    ValueDragResult result;
    result.state = state;
    result.value = state == EValueDragState::Cancelled ? m_original : m_current;
    result.changed = changed;
    return result;
}
} // namespace NLS::UI
