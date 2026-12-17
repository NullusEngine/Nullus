#pragma once

#include "UI/Controls/NumericField.h"
#include "UI/Controls/Sliders/SliderRange.h"
#include "UI/UIDef.h"

#include <optional>

namespace NLS::UI
{
// A drag that changes a value: press, move, release.
//
// This is not the drag-and-drop in DragDrop/, which moves a thing from one place to another. This moves
// a number, and the distinction matters because the states are different: a value drag has no payload,
// no accept policy and no drop target, and it must cancel cleanly when the pointer leaves the window
// rather than staying stuck at the last value it saw.
//
// The pixel-to-value arithmetic is SliderRange's; this owns the gesture around it.
struct ValueDragOptions
{
    SliderRange range;
    // Pixels of movement for one range of travel. Zero means the range is the travel, which is what a
    // slider track wants; a drag field with no track sets it to a fixed scale instead.
    float pixelsPerRange = 0.0f;
    // Applied when a modifier asks for precision. The caller decides which modifier; a control that
    // hard-coded Shift would disagree with every other control in the editor.
    bool fine = false;
};

enum class EValueDragState : uint8_t
{
    Idle,
    // The pointer is down and the value is following it.
    Dragging,
    // The drag ended this frame. The caller reads this once to commit an undo step, then it is Idle again.
    Completed,
    // The drag was abandoned: the pointer was cancelled, focus was lost, or the window closed. The value
    // is back where it started, which is why this is distinct from Completed.
    Cancelled
};

struct ValueDragResult
{
    EValueDragState state = EValueDragState::Idle;
    // The value the caller should show. On Cancelled it is the original; a caller that ignores this and
    // keeps its own copy will show the value the user dragged to before the cancel.
    double value = 0.0;
    // True when the value changed this frame, so a caller does not write an undo step for a frame where
    // the pointer did not move.
    bool changed = false;
};

// One value drag.
//
// The original value is remembered at Begin so Cancel can restore it, and so the drag is computed against
// a fixed origin rather than accumulating per-frame deltas -- accumulating drifts, because a pixel of
// rounding per frame becomes visible over a long drag.
class NLS_UI_API ValueDrag
{
public:
    ValueDrag();
    ~ValueDrag();

    ValueDrag(const ValueDrag&) = delete;
    ValueDrag& operator=(const ValueDrag&) = delete;

    // Starts a drag at `value`. A drag that is already running is left alone: a second pointer-down
    // arriving mid-gesture is a spurious event, and restarting would jump the value back.
    void Begin(double value, const ValueDragOptions& options = {});

    // Moves the drag by `pixels` since the last call, along the axis the control assigned it.
    ValueDragResult Update(double pixels);

    // Ends the drag, keeping the current value.
    ValueDragResult Complete();

    // Ends the drag and restores the value it started with.
    ValueDragResult Cancel();

    [[nodiscard]] bool IsActive() const { return m_state == EValueDragState::Dragging; }
    [[nodiscard]] EValueDragState GetState() const { return m_state; }
    // What the value was when the drag started, for a caller that needs to write an undo step restoring it.
    [[nodiscard]] double GetOriginalValue() const { return m_original; }
    [[nodiscard]] const ValueDragOptions& GetOptions() const { return m_options; }
    // Total movement since Begin, in pixels. A caller shows this in a readout, and clamping the value
    // mid-drag must not lose it -- otherwise dragging past the end and back moves the value differently
    // on the way back than it did on the way out.
    [[nodiscard]] double GetAccumulatedPixels() const { return m_accumulated; }

    // Changes how much a pixel moves while the drag runs -- a modifier pressed mid-drag. The accumulated
    // distance is kept, so the value does not jump when the factor changes.
    void SetFine(bool fine);

private:
    [[nodiscard]] ValueDragResult MakeResult(EValueDragState state, bool changed) const;
    [[nodiscard]] double ComputeValue() const;

    EValueDragState m_state = EValueDragState::Idle;
    ValueDragOptions m_options{};
    double m_original = 0.0;
    // Distance in pixels, positive to the right or up. Kept separate from the value because the value is
    // clamped by the range and the distance is not.
    double m_accumulated = 0.0;
    double m_current = 0.0;
    double m_lastReported = 0.0;
};
} // namespace NLS::UI
