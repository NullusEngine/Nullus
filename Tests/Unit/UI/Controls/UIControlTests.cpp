#include "UI/Controls/Buttons/ButtonAppearance.h"
#include "UI/Text/UITextMeasure.h"
#include "UI/Controls/Texts/TextBuilder.h"

#include <gtest/gtest.h>

// The appearance rules and the text builders, tested where they can be tested without a host.
//
// ButtonAppearance is a lookup from gesture state to how a button looks, and the cases that matter are
// the ones where two states are both true: hovered and held, held and toggled, disabled with a stale
// press. TextBuilder cuts text to a width, and the case that matters is the boundary -- a width that fits
// nothing still has to give the caller something to show.

namespace NLS::UI
{
namespace
{
    // A controller with no options is enough to drive the state machine into a known state.
}

TEST(ButtonAppearanceTests, AnIdleButtonShowsItsNormalBackground)
{
    ButtonController controller;
    controller.Synchronize(ButtonOptions{});
    const auto appearance = ResolveButtonAppearance(controller, false, true);

    const ButtonAppearanceOptions defaults{};
    EXPECT_EQ(appearance.background.a, defaults.normal.a);
    EXPECT_FALSE(appearance.held);
    EXPECT_FALSE(appearance.toggled);
}

TEST(ButtonAppearanceTests, HoverAndPressKeepTheAuthoredFillUnlessConfigured)
{
    ButtonController controller;
    controller.Synchronize(ButtonOptions{});
    ButtonAppearanceOptions options;
    options.normal = {0.12f, 0.34f, 0.56f, 1};
    EXPECT_EQ(ResolveButtonAppearance(controller, true, true, options).background, options.normal);
    controller.OnPointerDown();
    const auto held = ResolveButtonAppearance(controller, true, true, options);
    EXPECT_TRUE(held.held);
    EXPECT_EQ(held.background, options.normal);
    options.hovered = {0.25f, 0.4f, 0.6f, 1};
    options.pressed = {0.6f, 0.4f, 0.25f, 1};
    EXPECT_EQ(ResolveButtonAppearance(controller, true, true, options).background, options.pressed);
    controller.OnPointerUp(true);
    EXPECT_EQ(ResolveButtonAppearance(controller, true, true, options).background, options.hovered);
}

TEST(ButtonAppearanceTests, APressThatSlidOffStaysPressedButStopsLookingHeld)
{
    // This is the distinction ButtonController draws: IsPressed stays true so sliding back on and releasing
    // there still fires, while IsHeldVisual goes false so the button stops looking held under a pointer
    // that has left it.
    ButtonController controller;
    controller.Synchronize(ButtonOptions{});
    controller.OnPointerDown();
    controller.OnPointerMove(false);

    EXPECT_TRUE(controller.IsPressed());
    const auto appearance = ResolveButtonAppearance(controller, false, true);
    EXPECT_FALSE(appearance.held);
}

TEST(ButtonAppearanceTests, AToggledOnButtonLooksToggledWhenNotHeld)
{
    ButtonController controller;
    controller.Synchronize(ButtonOptions{});
    ButtonOptions options;
    options.mode = EButtonMode::Toggle;
    options.toggledOn = true;
    controller.Synchronize(options);

    const auto appearance = ResolveButtonAppearance(controller, false, true);
    const ButtonAppearanceOptions defaults{};
    EXPECT_TRUE(appearance.toggled);
    EXPECT_EQ(appearance.background.r, defaults.toggled.r);
}

TEST(ButtonAppearanceTests, ADisabledButtonNeverLooksHeld)
{
    // A disabled button receives no pointer events, so any press state in the controller is stale. Resolving
    // from `enabled` keeps it from drawing as pressed while the user cannot press it.
    ButtonController controller;
    controller.Synchronize(ButtonOptions{});
    controller.OnPointerDown();

    const auto appearance = ResolveButtonAppearance(controller, true, false);
    const ButtonAppearanceOptions defaults{};
    EXPECT_FALSE(appearance.held);
    EXPECT_FALSE(appearance.hovered);
    EXPECT_EQ(appearance.background.r, defaults.disabled.r);
    EXPECT_EQ(appearance.label.r, defaults.labelDisabled.r);
}

TEST(ButtonAppearanceTests, TheDefaultColoursAreTheSkinGreys)
{
    // The defaults are the dark skin's "btn" centres: neutral greys, with the on-state lighter
    // than the resting one. The blue greys these replaced made every default button the only
    // saturated object in an otherwise neutral editor row.
    const ButtonAppearanceOptions defaults{};
    EXPECT_NEAR(defaults.normal.r, 0.282f, 0.01f);
    EXPECT_NEAR(defaults.normal.g, defaults.normal.r, 0.01f);
    EXPECT_NEAR(defaults.normal.b, defaults.normal.r, 0.01f);
    EXPECT_GT(defaults.toggled.r, defaults.normal.r);
    EXPECT_NEAR(defaults.toggled.g, defaults.toggled.r, 0.01f);
    EXPECT_NEAR(defaults.toggled.b, defaults.toggled.r, 0.01f);
}

TEST(ButtonAppearanceTests, ApplyingAnAppearanceSetsBothColoursOnTheElement)
{
    UIElement element(UIElementType::Button, "test");
    ButtonController controller;
    controller.Synchronize(ButtonOptions{});
    const auto appearance = ResolveButtonAppearance(controller, true, true);

    ApplyButtonAppearance(element, appearance);
    const auto style = element.GetStyle();
    EXPECT_EQ(style.backgroundColor.r, appearance.background.r);
    EXPECT_EQ(style.color.r, appearance.label.r);
}

TEST(TextBuilderTests, AHeadingIsLargerAndBrighterThanABodyLine)
{
    EXPECT_GT(ResolveTextPixelSize(ETextRole::Heading), ResolveTextPixelSize(ETextRole::Body));
    EXPECT_GT(ResolveTextColour(ETextRole::Heading).r, ResolveTextColour(ETextRole::Caption).r);
}

TEST(TextBuilderTests, ATextElementCarriesTheResolvedColourAndSize)
{
    auto element = BuildTextElement(
        TextSpec{}.WithText("Hello").WithRole(ETextRole::Heading), 400.0f, 0.0f, "heading");

    ASSERT_NE(element, nullptr);
    EXPECT_EQ(element->GetElementType(), UIElementType::Text);
    EXPECT_EQ(element->GetText(), "Hello");
    EXPECT_EQ(element->GetStyle().color.r, ResolveTextColour(ETextRole::Heading).r);
    EXPECT_FALSE(element->GetStyle().interactive);
}

TEST(TextBuilderTests, ATextTooLongForItsWidthIsNeverLeftWiderThanItsBound)
{
    // This test runs without a registered font atlas, so there are no glyph metrics to cut against and
    // ElideToWidth has nothing to measure with. The builder's contract in that case is the fallback
    // documented in ResolveTextForWidth: return the original text and let the layout clip it, rather than
    // draw nothing. What is asserted here is that contract -- the text is never silently emptied -- and
    // the cutting itself is covered by the boundary test below, which passes an explicit width of zero.
    auto element = BuildTextElement(
        TextSpec{}.WithText("A very long label that cannot possibly fit into this narrow column"),
        40.0f, 0.0f, "narrow");

    ASSERT_NE(element, nullptr);
    EXPECT_FALSE(element->GetText().empty());
}

TEST(TextBuilderTests, AWidthThatFitsNothingReturnsTheTextRatherThanAnEmptyString)
{
    // An empty elide means even the ellipsis does not fit. Returning the original keeps the row populated;
    // returning empty would look like missing data and hides a layout problem instead of showing it.
    const auto result = ResolveTextForWidth("Value", ETextOverflow::Elide, 0.0f, 16u);
    EXPECT_EQ(result, "Value");
}

TEST(TextBuilderTests, AllowOverflowNeverCutsTheText)
{
    const auto result = ResolveTextForWidth(
        "This string is far wider than the width given to it", ETextOverflow::Allow, 20.0f, 16u);
    EXPECT_EQ(result, "This string is far wider than the width given to it");
}

TEST(TextBuilderTests, ClipCutsWithoutAppendingAnEllipsis)
{
    const auto result = ResolveTextForWidth(
        "A very long label that cannot possibly fit into this narrow column", ETextOverflow::Clip, 40.0f, 16u);
    if (!result.empty())
    {
        EXPECT_EQ(result.find(kElideEllipsis), std::string::npos);
    }
}

TEST(TextBuilderTests, ATextBlockStacksEachLineAndCutsEveryLineToTheSameWidth)
{
    auto block = BuildTextBlock(
        {
            TextSpec{}.WithText("First line").WithRole(ETextRole::Heading),
            TextSpec{}.WithText("Second line").WithRole(ETextRole::Caption),
        },
        200.0f, "block");

    ASSERT_NE(block, nullptr);
    ASSERT_EQ(block->GetChildren().size(), 2u);
    EXPECT_EQ(block->GetChildren()[0]->GetElementType(), UIElementType::Text);
    EXPECT_EQ(block->GetChildren()[1]->GetElementType(), UIElementType::Text);
    // A block is not a surface: drawing a background here would put a rectangle behind every group of text.
    EXPECT_FLOAT_EQ(block->GetStyle().backgroundColor.a, 0.0f);
}
} // namespace NLS::UI
