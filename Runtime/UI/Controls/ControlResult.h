#pragma once

#include "UI/UIDef.h"

#include <cstdint>

namespace NLS::UI
{
// What a control did this frame, in the six terms every control needs and no more.
//
// This lives in the core rather than beside the ImGui controls for one reason: both
// halves of the UI -- the retained core and the legacy ImGui carrier -- have to mean
// the same thing by "the user finished this interaction", and a second definition of
// it is how two input paths start disagreeing about whether a click happened.
//
// Values and interaction only. A control never owns an edited document, never pushes
// undo, and never writes to a model; it reports what happened and the host decides.
struct ControlResult
{
    // A gesture began on this control. The pointer went down over it, or a keyboard
    // activation started.
    bool started = false;
    // The gesture is ongoing -- the pointer is still held, or a drag is in progress.
    // A control that keeps an intermediate visual state reads this.
    bool active = false;
    // The value or selection changed and the change should be applied *now*.
    // Continuous controls report this every frame they move; a button reports it at
    // most once, on the frame it fires.
    bool changed = false;
    // The interaction finished successfully. A button's click, a text field's
    // commit, a drag's release on its target.
    bool completed = false;
    // The interaction ended without committing. Escape, a release outside the
    // control, a cancel from the opener.
    bool canceled = false;

    // Which sub-parts of a composite control reported. A host that only cares about
    // one component masks it; a host that treats a composite as a single control
    // ignores this. Bit meanings are defined by the control, not here.
    uint64_t components = 0u;

    // Combines another result into this one. Used when a composite control aggregates
    // its children: the flags are sticky, because "some part of me finished" is what
    // the host asked about.
    ControlResult& Merge(const ControlResult& other)
    {
        started |= other.started;
        active |= other.active;
        changed |= other.changed;
        completed |= other.completed;
        canceled |= other.canceled;
        components |= other.components;
        return *this;
    }

    [[nodiscard]] bool AnyInteraction() const
    {
        return started || active || changed || completed || canceled;
    }

    [[nodiscard]] bool IsSettled() const { return completed || canceled; }
};

// Options shared by every core control. The ImGui carrier used to pass these
// alongside its own state; keeping them here means a core control can be driven by a
// host that has no ImGui context.
struct ControlOptions
{
    // The control renders but does not act. A read-only field still takes focus so a
    // user can copy from it, so read-only is not the same as disabled -- `disabled`
    // below is that, and the two are separate flags on purpose.
    bool readOnly = false;
    // The control cannot be interacted with at all and does not take focus.
    bool disabled = false;
    // The control holds values that differ across a multi-selection, so it shows a
    // neutral state. Editing it applies the new value to all selected items.
    bool mixed = false;
    // Hover/active/focus feedback is suppressed. A host uses this for a control drawn
    // inside something that already owns the interaction state.
    bool suppressFeedback = false;
    // Physical pixels per logical unit, so a control can size its drag threshold and
    // its hit slop without the host converting for it.
    float scale = 1.0f;

    // Which components the control may report in `ControlResult::components`. The
    // default means "all of them"; a composite control narrows it.
    uint64_t mixedComponents = ~0ull;
};
} // namespace NLS::UI
