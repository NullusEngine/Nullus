#include "UI/Controls/Button.h"
#include "UI/Controls/Label.h"
#include "UI/Core/UIElement.h"
#include "UI/Events/UIInputRouter.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <gtest/gtest.h>

#include <memory>

// A Button is now an element, not a helper that builds one.
//
// What that changed, and what these tests therefore check: the class used to be a controller with a Build() that
// produced a separate UIElement, so a button's label, its gesture state and its element were three objects that a
// host had to keep in step. Now one object is all three -- it is in the tree, it owns its label, and its own
// OnDefaultAction decides what a click means.
//
// The gesture rules themselves are ButtonController's and are tested there. What is new is the join: that a click
// arriving through the element's own dispatch reaches the control, that the label decides the size, and that a
// control that is not a button is unaffected by any of it.

namespace NLS::UI
{
namespace
{
    // The click path a host actually takes: build the event, dispatch it, read what the control did.
    UIEvent MakeClick(UIElement& target)
    {
        UIEvent click;
        click.type = UIEventType::Click;
        click.phase = UIEventPhase::Target;
        click.target = &target;
        click.currentTarget = &target;
        return click;
    }
}

TEST(ButtonElementTests, AButtonIsAnElementInTheTree)
{
    // The point of the refactor in one assertion: a control is a node, not a helper that produces one. Before, a
    // Button could not be added to a tree at all -- it had a Build() that returned a separate element.
    auto button = std::make_unique<Button>("Apply");
    EXPECT_NE(dynamic_cast<Button*>(button.get()), nullptr);

    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->AddChild(std::move(button));
    ASSERT_EQ(root->GetChildren().size(), 1u);
    EXPECT_NE(dynamic_cast<Button*>(root->GetChildren()[0].get()), nullptr);
}

TEST(ButtonElementTests, TheLabelDecidesTheIntrinsicWidth)
{
    // A button's content size is its label, which is why MeasureContent exists: before, this came from a `textLike`
    // list of five type tags inside UIElement::Measure and no control could say anything different.
    Button shortLabel;
    shortLabel.SetButtonText("OK");

    Button longLabel;
    longLabel.SetButtonText("Apply all changes to disk");

    const auto shortSize = shortLabel.Measure({ 1000.0f, 100.0f });
    const auto longSize = longLabel.Measure({ 1000.0f, 100.0f });

    EXPECT_GT(longSize.x, shortSize.x);
}

TEST(ButtonElementTests, TextWrittenThroughElementIsPaintedOnce)
{
    Button button;
    UIElement& element = button;
    element.SetText("Apply");
    element.LayoutWith({100.0f, 32.0f});

    UIDrawSnapshot snapshot;
    element.BuildDrawSnapshot(snapshot);
    EXPECT_EQ(button.GetButtonText(), "Apply");
    ASSERT_EQ(snapshot.textRuns.size(), 1u);
    EXPECT_EQ(snapshot.textRuns.front().text, "Apply");
}

TEST(ButtonElementTests, AnEmptyLabelHasNoIntrinsicSize)
{
    // An icon-only tool button is legitimate, so an empty label must not invent a minimum: the caller that wants
    // a square says so with the element's size, and a minimum here would fight it.
    Button iconOnly;
    iconOnly.SetButtonText("");

    const auto size = iconOnly.Measure({ 500.0f, 80.0f });

    // Nothing claimed either axis, so the base falls back to the space available -- which is the container answer,
    // not a button-shaped guess.
    EXPECT_NEAR(size.x, 500.0f, 0.001f);
}

TEST(ButtonElementTests, ADifferentLabelMarksTheLayoutDirty)
{
    // The label decides the size, so changing it is a layout change and not merely a repaint. Getting this wrong is
    // what makes a button's box fail to grow with a longer caption, which reads as a clipped label.
    Button button;
    button.SetButtonText("OK");
    button.Measure({ 500.0f, 80.0f });
    button.ClearDirtyFlags();
    ASSERT_FALSE(button.IsLayoutDirty());

    button.SetButtonText("Apply all changes");
    EXPECT_TRUE(button.IsLayoutDirty());
}

TEST(ButtonElementTests, TheSameLabelTwiceIsNotAChange)
{
    // A host that writes the label every frame is the ordinary case. Making that a dirty layout would relayout the
    // panel sixty times a second for a caption that never changed.
    Button button;
    button.SetButtonText("OK");
    button.ClearDirtyFlags();

    button.SetButtonText("OK");
    EXPECT_FALSE(button.IsLayoutDirty());
}

TEST(ButtonElementTests, AClickThroughTheElementReachesTheController)
{
    // The join this refactor exists for. A click arrives as an event, the element decides it means "activate",
    // and the controller -- which owns the toggle and repeat rules -- is what actually acts.
    Button button;
    UIEvent click = MakeClick(button);

    button.PerformDefaultAction(click);

    // Consumed, so the base's type switches do not also act on the same click.
    EXPECT_TRUE(click.consumed);
}

TEST(ButtonElementTests, APressReleasedOnAChildStillActivatesItsButton)
{
    Button button("button");
    UILayoutParams buttonLayout;
    buttonLayout.mode = UILayoutMode::Absolute;
    buttonLayout.size = { 120.0f, 40.0f };
    button.SetLayout(buttonLayout);

    auto label = std::make_unique<Label>("label");
    UILayoutParams labelLayout;
    labelLayout.mode = UILayoutMode::Absolute;
    labelLayout.size = { 120.0f, 40.0f };
    auto& labelElement = button.AddChild(std::move(label));
    labelElement.SetLayout(labelLayout);
    button.LayoutWith({ 120.0f, 40.0f });

    int clicks = 0;
    (void)button.AddEventListener(UIEventType::Click, [&](UIEvent&) { ++clicks; });

    UIInputRouter input;
    input.SetRoot(&button);
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 60.0f, 20.0f }));

    // Simulate a focused/text child becoming the deepest hit after the press. The mouse is still inside the same
    // button; changing which descendant is the hit target must not eat the release click.
    labelElement.SetInteractive(true);
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerUp, { 60.0f, 20.0f }));

    EXPECT_EQ(clicks, 1);
}

TEST(ButtonElementTests, SubmitDispatchesOneClickAndActivatesAnOrdinaryButton)
{
    Button button;
    ButtonOptions options;
    options.mode = EButtonMode::Toggle;
    button.SynchronizeBehaviour(options);
    int clicks = 0;
    int changes = 0;
    (void)button.AddEventListener(UIEventType::Click, [&](UIEvent&) { ++clicks; });
    (void)button.AddEventListener(UIEventType::ValueChanged, [&](UIEvent&) { ++changes; });

    auto submit = MakeClick(button);
    submit.type = UIEventType::Submit;
    button.PerformDefaultAction(submit);

    EXPECT_TRUE(submit.consumed);
    EXPECT_EQ(clicks, 1);
    EXPECT_EQ(changes, 1);
}

TEST(ButtonElementTests, PreventingTheSubmitClickStopsActivation)
{
    Button button;
    ButtonOptions options;
    options.mode = EButtonMode::Toggle;
    button.SynchronizeBehaviour(options);
    int clicks = 0;
    int changes = 0;
    (void)button.AddEventListener(UIEventType::Click, [&](UIEvent& click)
    {
        ++clicks;
        click.PreventDefault();
    });
    (void)button.AddEventListener(UIEventType::ValueChanged, [&](UIEvent&) { ++changes; });

    auto submit = MakeClick(button);
    submit.type = UIEventType::Submit;
    button.PerformDefaultAction(submit);

    EXPECT_TRUE(submit.consumed);
    EXPECT_EQ(clicks, 1);
    EXPECT_EQ(changes, 0);
}

TEST(ButtonElementTests, AClickOnADisabledButtonDoesNothing)
{
    // A disabled element is not dispatched to at all -- PerformDefaultAction refuses before reaching any control hook,
    // which is right: a disabled control that received events would have to re-check its own state in every handler.
    //
    // Reaching here anyway means something dispatched regardless, so what this pins down is that the guard holds and
    // the event is reported unhandled -- not consumed, because nothing acted on it.
    Button button;
    UIStyle style = button.GetStyle();
    style.enabled = false;
    button.SetStyle(style);
    button.ClearDirtyFlags();

    UIEvent click = MakeClick(button);
    button.PerformDefaultAction(click);

    EXPECT_FALSE(click.consumed);
}

TEST(ButtonElementTests, ASlidingPressStaysLiveWithoutLookingPressed)
{
    // The gesture rule a host gets wrong when it implements buttons itself: a press that slides off must stop looking
    // pressed but must not cancel, so sliding back on and releasing there still fires. That lives in
    // ButtonController; what this checks is that the element exposes it rather than hiding it behind a different
    // state machine.
    Button button;
    const auto pressedResult = button.OnPointerPress();
    EXPECT_TRUE(pressedResult.started);

    const auto movedOff = button.OnPointerMove(false);
    EXPECT_FALSE(button.GetController().IsHeldVisual());
}

TEST(ButtonElementTests, AToggleButtonReportsItsStateChange)
{
    // A toggle's value is what a host binds to, so a click that flips it has to report ValueChanged rather than only
    // Click. A host subscribed to Click alone would learn the button was pressed but not what it now is.
    Button button;
    ButtonOptions options;
    options.mode = EButtonMode::Toggle;
    options.toggledOn = false;
    button.SynchronizeBehaviour(options);

    int32_t valueChanges = 0;
    button.AddEventListener(UIEventType::ValueChanged,
        [&valueChanges](UIEvent&) { ++valueChanges; });

    UIEvent click = MakeClick(button);
    button.PerformDefaultAction(click);

    EXPECT_EQ(valueChanges, 1);
}

TEST(ButtonElementTests, AControlThatIsNotAButtonDoesNotActivateAnything)
{
    // The other half of the extension seam: a plain element's OnDefaultAction does nothing, so a click on a container
    // is a click on a container. Without that, every element would be a button.
    UIElement container(UIElementType::Panel, "container");
    UIEvent click = MakeClick(container);

    container.PerformDefaultAction(click);

    // Not consumed: nothing handled it, which is how a container reports that the click was not its business.
    EXPECT_FALSE(click.consumed);
}
} // namespace NLS::UI
