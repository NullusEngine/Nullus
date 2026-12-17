#include "UI/Controls/ButtonController.h"
#include "UI/Controls/ControlResult.h"

#include <gtest/gtest.h>

// A button's state machine, tested without an ImGui context and without a pointer.
//
// The rules here are the ones users notice when they are wrong, and none of them are
// visible in a screenshot:
//
//   - sliding off a button stops the held look but does not cancel, so sliding back on
//     and releasing still fires,
//   - releasing outside cancels,
//   - a disabled button takes no gesture at all,
//   - a repeat button fires once immediately, then after a delay, then on intervals,
//   - a toggle reports its new state rather than keeping one.
//
// The press-slide-release sequence is the one worth explaining: it is the reason
// `IsPressed` and `IsHeldVisual` are separate. A single "pressed" flag would have to be
// either wrong about the visual (staying lit after the pointer left) or wrong about the
// gesture (cancelling a press the user is still making).

namespace NLS::UI
{
namespace
{
    ButtonOptions MakeOptions(EButtonMode mode = EButtonMode::Push)
    {
        ButtonOptions options{};
        options.mode = mode;
        return options;
    }

    ButtonOptions MakeDisabledOptions()
    {
        ButtonOptions options{};
        options.control.disabled = true;
        return options;
    }
} // namespace

// ---- Press and release -----------------------------------------------------

TEST(ButtonTests, PressInsideThenReleaseInsideFires)
{
    ButtonController button;
    button.Synchronize(MakeOptions());

    const auto down = button.OnPointerDown();
    EXPECT_TRUE(down.started);
    EXPECT_TRUE(down.active);
    EXPECT_TRUE(button.IsPressed());
    EXPECT_TRUE(button.IsHeldVisual());

    const auto up = button.OnPointerUp(true);
    EXPECT_TRUE(up.completed);
    EXPECT_TRUE(up.changed);
    EXPECT_FALSE(button.IsPressed());
}

TEST(ButtonTests, ReleaseOutsideCancelsWithoutFiring)
{
    ButtonController button;
    button.Synchronize(MakeOptions());
    button.OnPointerDown();

    const auto up = button.OnPointerUp(false);
    EXPECT_TRUE(up.canceled);
    EXPECT_FALSE(up.completed);
    EXPECT_FALSE(up.changed);
    EXPECT_FALSE(button.IsPressed());
}

TEST(ButtonTests, SlidingOffStopsTheHeldLookButDoesNotCancelAndSlidingBackFires)
{
    ButtonController button;
    button.Synchronize(MakeOptions());
    button.OnPointerDown();
    ASSERT_TRUE(button.IsHeldVisual());

    // Off the button: the held visual goes away, but the press is still live.
    button.OnPointerMove(false);
    EXPECT_TRUE(button.IsPressed());
    EXPECT_FALSE(button.IsHeldVisual());

    // Back on: the held visual returns, and releasing here fires.
    button.OnPointerMove(true);
    EXPECT_TRUE(button.IsHeldVisual());
    const auto up = button.OnPointerUp(true);
    EXPECT_TRUE(up.completed);
}

TEST(ButtonTests, MovingWhileNotPressedReportsNothing)
{
    ButtonController button;
    button.Synchronize(MakeOptions());

    // A hover with no press is not the button's business: the router owns hover, and a
    // control that reported `active` here would look pressed on every mouse move.
    const auto move = button.OnPointerMove(true);
    EXPECT_FALSE(move.active);
    EXPECT_FALSE(move.AnyInteraction());
}

TEST(ButtonTests, ReleasingWithoutAPressReportsNothing)
{
    ButtonController button;
    button.Synchronize(MakeOptions());

    // The router can deliver a release whose press landed elsewhere. It must not look
    // like a click on this button.
    const auto up = button.OnPointerUp(true);
    EXPECT_FALSE(up.completed);
    EXPECT_FALSE(up.canceled);
    EXPECT_FALSE(up.AnyInteraction());
}

TEST(ButtonTests, CancelEndsThePressAsCancelled)
{
    ButtonController button;
    button.Synchronize(MakeOptions());
    button.OnPointerDown();
    ASSERT_TRUE(button.IsPressed());

    const auto cancel = button.OnPointerCancel();
    EXPECT_TRUE(cancel.canceled);
    EXPECT_FALSE(cancel.completed);
    EXPECT_FALSE(button.IsPressed());
}

TEST(ButtonTests, CancelWithoutAPressReportsNothing)
{
    ButtonController button;
    button.Synchronize(MakeOptions());
    const auto cancel = button.OnPointerCancel();
    EXPECT_FALSE(cancel.AnyInteraction());
}

// ---- Disabled -------------------------------------------------------------

TEST(ButtonTests, ADisabledButtonTakesNoGesture)
{
    ButtonController button;
    button.Synchronize(MakeDisabledOptions());

    EXPECT_FALSE(button.OnPointerDown().AnyInteraction());
    EXPECT_FALSE(button.IsPressed());

    // A release on a disabled button must not fire: the press never started.
    EXPECT_FALSE(button.OnPointerUp(true).AnyInteraction());

    // Nor does keyboard activation get through.
    EXPECT_FALSE(button.Activate().AnyInteraction());
}

TEST(ButtonTests, DisablingDuringAPressMakesTheReleaseFailToFire)
{
    ButtonController button;
    button.Synchronize(MakeOptions());
    button.OnPointerDown();
    ASSERT_TRUE(button.IsPressed());

    // A host that disables a button while the user holds it: the release must not fire
    // an action on a control that is no longer enabled.
    button.Synchronize(MakeDisabledOptions());
    // Synchronize keeps the press alive on purpose, so the gesture ends in a cancel.
    EXPECT_TRUE(button.IsPressed());
    const auto up = button.OnPointerUp(true);
    EXPECT_TRUE(up.canceled);
    EXPECT_FALSE(up.completed);
}

// ---- Keyboard activation ---------------------------------------------------

TEST(ButtonTests, ActivateReportsACompleteGestureInOneStep)
{
    ButtonController button;
    button.Synchronize(MakeOptions());

    // There is no pointer position to slide off, so a keyboard activation cannot be
    // cancelled part-way.
    const auto result = button.Activate();
    EXPECT_TRUE(result.completed);
    EXPECT_TRUE(result.changed);
    EXPECT_FALSE(result.canceled);
    EXPECT_FALSE(button.IsPressed());
}

// ---- Toggle ---------------------------------------------------------------

TEST(ButtonTests, AToggleReportsTheNewStateAndTheHostKeepsIt)
{
    ButtonController button;
    ButtonOptions options = MakeOptions(EButtonMode::Toggle);
    options.toggledOn = false;
    button.Synchronize(options);
    EXPECT_FALSE(button.IsToggledOn());

    button.Activate();
    // The controller flips its own copy so a host that reads it this frame sees the
    // state the user just chose.
    EXPECT_TRUE(button.IsToggledOn());

    // The host hands the value back on synchronise, which is what keeps the host the
    // owner of the value rather than having two copies drift.
    options.toggledOn = true;
    button.Synchronize(options);
    EXPECT_TRUE(button.IsToggledOn());

    button.Activate();
    EXPECT_FALSE(button.IsToggledOn());
}

TEST(ButtonTests, SynchronizeDoesNotCancelAPressInProgress)
{
    ButtonController button;
    button.Synchronize(MakeOptions());
    button.OnPointerDown();
    ASSERT_TRUE(button.IsPressed());

    // An undo or a model reload arriving mid-press: the press the user is making must
    // survive, or the button would drop gestures whenever a value changed under it.
    button.Synchronize(MakeOptions());
    EXPECT_TRUE(button.IsPressed());

    const auto up = button.OnPointerUp(true);
    EXPECT_TRUE(up.completed);
}

// ---- Repeat ---------------------------------------------------------------

TEST(ButtonTests, RepeatDoesNotFireBeforeTheInitialDelay)
{
    ButtonController button;
    ButtonOptions options = MakeOptions(EButtonMode::Repeat);
    options.repeat.initialDelaySeconds = 0.5f;
    options.repeat.intervalSeconds = 0.1f;
    button.Synchronize(options);
    button.OnPointerDown();

    // Below the delay: still held, nothing fired yet.
    const auto tick = button.Tick(0.3f);
    EXPECT_FALSE(tick.changed);
}

TEST(ButtonTests, RepeatFiresOncePerIntervalAfterTheDelay)
{
    ButtonController button;
    ButtonOptions options = MakeOptions(EButtonMode::Repeat);
    options.repeat.initialDelaySeconds = 0.5f;
    options.repeat.intervalSeconds = 0.1f;
    button.Synchronize(options);
    button.OnPointerDown();

    button.Tick(0.5f);
    const auto first = button.Tick(0.1f);
    EXPECT_TRUE(first.changed);
    EXPECT_TRUE(first.completed);

    // The next tick within the same interval must not fire again: a button that fired
    // on every frame after the delay would repeat at the frame rate.
    const auto tooSoon = button.Tick(0.05f);
    EXPECT_FALSE(tooSoon.changed);
}

TEST(ButtonTests, ALongFrameFiresTheRightNumberOfTimesNotJustOnce)
{
    ButtonController button;
    ButtonOptions options = MakeOptions(EButtonMode::Repeat);
    options.repeat.initialDelaySeconds = 0.0f;
    options.repeat.intervalSeconds = 0.1f;
    button.Synchronize(options);
    button.OnPointerDown();

    // One 0.35s frame covers three intervals. Computing the due index rather than
    // accumulating a timer is what makes a long frame catch up instead of lagging.
    const auto tick = button.Tick(0.35f);
    EXPECT_TRUE(tick.changed);

    // A second 0.35s frame fires again, at the next interval boundary.
    const auto second = button.Tick(0.35f);
    EXPECT_TRUE(second.changed);
}

TEST(ButtonTests, RepeatStopsAtMaxRepeats)
{
    ButtonController button;
    ButtonOptions options = MakeOptions(EButtonMode::Repeat);
    options.repeat.initialDelaySeconds = 0.0f;
    options.repeat.intervalSeconds = 0.1f;
    options.repeat.maxRepeats = 2u;
    button.Synchronize(options);
    button.OnPointerDown();

    // Fire 1 and 2 inside the first call, then stop.
    EXPECT_TRUE(button.Tick(0.1f).changed);

    const auto beyond = button.Tick(0.5f);
    EXPECT_FALSE(beyond.changed);
}

TEST(ButtonTests, RepeatOnlyAppliesToTheRepeatMode)
{
    ButtonController button;
    button.Synchronize(MakeOptions(EButtonMode::Push));
    button.OnPointerDown();

    // A push button held down does not fire repeatedly, however long the frame.
    EXPECT_FALSE(button.Tick(5.0f).changed);
}

TEST(ButtonTests, TickWithoutAPressReportsNothing)
{
    ButtonController button;
    ButtonOptions options = MakeOptions(EButtonMode::Repeat);
    options.repeat.initialDelaySeconds = 0.0f;
    options.repeat.intervalSeconds = 0.1f;
    button.Synchronize(options);

    // A host that ticks unconditionally must not see fires from a button nobody holds.
    EXPECT_FALSE(button.Tick(1.0f).changed);
}

// ---- Default and cancel roles ---------------------------------------------

TEST(ButtonTests, DefaultAndCancelRolesAreReadableByTheHost)
{
    ButtonOptions confirm = MakeOptions();
    confirm.isDefault = true;
    ButtonController confirmButton;
    confirmButton.Synchronize(confirm);
    // The host forwards Enter and needs to know which button owns it without keeping
    // its own table of roles.
    EXPECT_TRUE(confirmButton.ShouldActivateOnConfirm());
    EXPECT_FALSE(confirmButton.ShouldActivateOnCancel());

    ButtonOptions dismiss = MakeOptions();
    dismiss.isCancel = true;
    ButtonController cancelButton;
    cancelButton.Synchronize(dismiss);
    EXPECT_TRUE(cancelButton.ShouldActivateOnCancel());
    EXPECT_FALSE(cancelButton.ShouldActivateOnConfirm());
}

// ---- ControlResult ------------------------------------------------------

TEST(UiControlResultTests, MergeIsStickyAcrossComponents)
{
    ControlResult a{};
    a.started = true;
    a.components = 0x1u;

    ControlResult b{};
    b.completed = true;
    b.changed = true;
    b.components = 0x2u;

    a.Merge(b);
    // "Some part of me started and some part finished" is what a host asks about, so
    // the flags accumulate rather than replacing.
    EXPECT_TRUE(a.started);
    EXPECT_TRUE(a.completed);
    EXPECT_TRUE(a.changed);
    EXPECT_EQ(a.components, 0x3u);
}

TEST(UiControlResultTests, SettledCoversBothEndStatesAndNeitherStart)
{
    ControlResult result{};
    EXPECT_FALSE(result.IsSettled());

    result.active = true;
    // Still in progress is not settled: a host that treated it as settled would commit
    // a value the user is still dragging.
    EXPECT_FALSE(result.IsSettled());

    result.completed = true;
    EXPECT_TRUE(result.IsSettled());

    ControlResult canceled{};
    canceled.canceled = true;
    EXPECT_TRUE(canceled.IsSettled());
}
} // namespace NLS::UI
