#include "UI/Core/UIElement.h"
#include "UI/Rendering/UiDrawCommand.h"
#include "UI/Styling/StyleResolver.h"
#include "UI/Styling/UIStyleSheet.h"

#include <gtest/gtest.h>

// The four types added to match the target specification: two renames, one record, and one split.
//
// UIPropertyBinding and UIAnimationSystem are renames -- the data and the behaviour already existed under names that
// said what they did rather than what they were. Nothing to test that the files themselves do not already cover; the
// tests in BindingTests and AnimationTests exercise them and keeping them passing is the check.
//
// UiDrawCommand and StyleResolver are new, and these are about them.

namespace NLS::UI
{
namespace
{
    NLS::Maths::Rect MakeRect(const float x, const float y, const float width, const float height)
    {
        NLS::Maths::Rect rect;
        rect.x = x;
        rect.y = y;
        rect.width = width;
        rect.height = height;
        return rect;
    }
}

// --- UiDrawCommand -------------------------------------------------------------------------------------------------

TEST(StyleDrawTests, PointerAndKeyboardStatesDoNotDecorateTheAuthoredFill)
{
    UIElement element(UIElementType::Button, "menu");
    UIStyle style;
    style.backgroundColor = {0.2f, 0.3f, 0.4f, 1.0f};
    element.SetStyle(style);
    element.SetInteractive(true);
    element.SetFocusable(true);
    UILayoutParams layout;
    layout.size = {60, 24};
    element.SetLayout(layout);
    element.LayoutWith({60, 24}, 1.0f);
    const auto paint = [&]
    {
        UIDrawSnapshot snapshot;
        element.BuildDrawSnapshot(snapshot);
        return snapshot;
    };
    const auto idle = paint();
    ASSERT_FALSE(idle.vertices.empty());
    element.SetHovered(true);
    element.SetPressed(true);
    element.SetFocused(true);
    const auto over = paint();
    ASSERT_EQ(over.vertices.size(), idle.vertices.size());
    EXPECT_FLOAT_EQ(over.vertices.front().color[0], 0.2f);
    EXPECT_FLOAT_EQ(over.vertices.front().color[1], 0.3f);
    EXPECT_FLOAT_EQ(over.vertices.front().color[2], 0.4f);
    style.focusRingVisible = true;
    element.SetStyle(style);
    element.SetInteractive(true);
    element.SetFocusable(true);
    EXPECT_GT(paint().vertices.size(), idle.vertices.size());
}

TEST(UiDrawCommandTests, AFillVerifiesAsDrawableAndEmitsOneBatch)
{
    auto command = UiDrawCommand::MakeFill(
        MakeRect(10.0f, 20.0f, 30.0f, 40.0f), { 1.0f, 0.0f, 0.0f, 1.0f });

    EXPECT_TRUE(command.IsDrawable());

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(command.ApplyTo(snapshot));
    EXPECT_EQ(snapshot.batches.size(), 1u);
    // A fill names no texture: a batch that bound one would be binding for nothing.
    EXPECT_EQ(snapshot.batches.front().textureId, 0u);
}

TEST(UiDrawCommandTests, AZeroSizedRectDrawsNothing)
{
    // A rect with no area is not a draw. Reporting it rather than emitting an empty batch is what lets a recorded
    // list drop such commands instead of carrying them every frame.
    auto command = UiDrawCommand::MakeFill(MakeRect(0.0f, 0.0f, 0.0f, 0.0f), { 1.0f, 1.0f, 1.0f, 1.0f });
    EXPECT_FALSE(command.IsDrawable());

    UIDrawSnapshot snapshot;
    EXPECT_FALSE(command.ApplyTo(snapshot));
    EXPECT_TRUE(snapshot.batches.empty());
}

TEST(UiDrawCommandTests, ATexturedCommandWithNoTextureDrawsNothing)
{
    // The snapshot would record the batch and the renderer would skip it. Refusing it here is what makes the
    // difference visible to a caller rather than to whoever looks at the frame.
    auto command = UiDrawCommand::MakeTextured(
        MakeRect(0.0f, 0.0f, 10.0f, 10.0f), 0u, 0u);
    EXPECT_FALSE(command.IsDrawable());
}

TEST(UiDrawCommandTests, ATexturedCommandCarriesTheTextureAndItsGeneration)
{
    auto command = UiDrawCommand::MakeTextured(
        MakeRect(0.0f, 0.0f, 10.0f, 10.0f), 7u, 2u);

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(command.ApplyTo(snapshot));
    ASSERT_EQ(snapshot.batches.size(), 1u);
    EXPECT_EQ(snapshot.batches.front().textureId, 7u);
    EXPECT_EQ(snapshot.batches.front().textureGeneration, 2u);
}

TEST(UiDrawCommandTests, TheSortKeyAndClipArePartOfTheCommand)
{
    // A quad with the same geometry and a different clip is a different command. Carrying both on the command rather
    // than passing them beside it is what stops a caller forgetting one and drawing outside its element.
    auto command = UiDrawCommand::MakeFill(
        MakeRect(0.0f, 0.0f, 10.0f, 10.0f), { 1.0f, 1.0f, 1.0f, 1.0f }, 42u, 3u);
    EXPECT_EQ(command.sortKey, 42u);
    EXPECT_EQ(command.clipIndex, 3u);

    auto other = command;
    other.sortKey = 43u;
    EXPECT_NE(command, other);
}

TEST(UiDrawCommandTests, EqualityIsWhatLetsAListBeDiffed)
{
    // A command is a value type so a recorded list can be compared against the previous frame's; that comparison
    // resting on the defaulted equality is why the operator is defaulted rather than written out.
    const auto first = UiDrawCommand::MakeFill(
        MakeRect(1.0f, 2.0f, 3.0f, 4.0f), { 0.5f, 0.5f, 0.5f, 1.0f }, 7u, 0u);
    const auto second = UiDrawCommand::MakeFill(
        MakeRect(1.0f, 2.0f, 3.0f, 4.0f), { 0.5f, 0.5f, 0.5f, 1.0f }, 7u, 0u);
    EXPECT_EQ(first, second);
}

TEST(UiDrawCommandTests, ACircleIsInscribedInItsRect)
{
    // A caller positions a circle the same way it positions a quad, and the result stays a circle: a rect that is not
    // square would otherwise silently become an ellipse, which is a different draw.
    auto command = UiDrawCommand::MakeCircle(MakeRect(0.0f, 0.0f, 40.0f, 20.0f), { 1.0f, 1.0f, 1.0f, 1.0f });

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(command.ApplyTo(snapshot));
    for (const auto& vertex : snapshot.vertices)
        EXPECT_LE(std::abs(vertex.position[0] - 20.0f), 10.001f);
}

TEST(UiDrawCommandTests, ARingWithNoBandDrawsNothing)
{
    // ringThickness is the fraction of the outer radius that the band occupies, so 0 leaves no band and the snapshot
    // refuses it. A thickness of exactly 1 is the opposite extreme -- a solid disc -- which is a circle rather than a
    // degenerate ring, so it is drawable.
    auto empty = UiDrawCommand::MakeRing(
        MakeRect(0.0f, 0.0f, 10.0f, 10.0f), 0.0f, { 1.0f, 1.0f, 1.0f, 1.0f });
    EXPECT_FALSE(empty.IsDrawable());

    // A zero-sized rect has no radius to inset into, so no ring either.
    auto tiny = UiDrawCommand::MakeRing(
        MakeRect(0.0f, 0.0f, 0.0f, 0.0f), 0.5f, { 1.0f, 1.0f, 1.0f, 1.0f });
    EXPECT_FALSE(tiny.IsDrawable());

    // A real band is drawable, and it emits a ring rather than a fill.
    auto band = UiDrawCommand::MakeRing(
        MakeRect(0.0f, 0.0f, 10.0f, 10.0f), 0.5f, { 1.0f, 1.0f, 1.0f, 1.0f });
    EXPECT_TRUE(band.IsDrawable());

    UIDrawSnapshot snapshot;
    EXPECT_TRUE(band.ApplyTo(snapshot));
    EXPECT_EQ(snapshot.batches.size(), 1u);
}

TEST(UiDrawCommandTests, ARecordedListReplaysInOrder)
{
    // The reason a command exists at all: a list can be recorded once and replayed. Order is the list's, and the
    // snapshot's batch order is what a caller reads back to check it.
    std::vector<UiDrawCommand> list;
    list.push_back(UiDrawCommand::MakeFill(MakeRect(0.0f, 0.0f, 10.0f, 10.0f), { 1.0f, 0.0f, 0.0f, 1.0f }, 1u));
    list.push_back(UiDrawCommand::MakeFill(MakeRect(0.0f, 0.0f, 10.0f, 10.0f), { 0.0f, 1.0f, 0.0f, 1.0f }, 2u));
    // A command that draws nothing is dropped rather than carried.
    list.push_back(UiDrawCommand::MakeFill(MakeRect(0.0f, 0.0f, 0.0f, 0.0f), { 0.0f, 0.0f, 1.0f, 1.0f }, 3u));

    UIDrawSnapshot snapshot;
    for (const auto& command : list)
        command.ApplyTo(snapshot);

    ASSERT_EQ(snapshot.batches.size(), 2u);
    EXPECT_EQ(snapshot.batches[0].sortKey, 1u);
    EXPECT_EQ(snapshot.batches[1].sortKey, 2u);
}

// --- StyleResolver ------------------------------------------------------------------------------------------------

namespace
{
    UIStyleRule MakeRule(const UIElementType type, const uint32_t sourceOrder, const float opacity)
    {
        UIStyleRule rule;
        rule.selector.type = type;
        rule.sourceOrder = sourceOrder;
        rule.patch.opacity = opacity;
        return rule;
    }
}

TEST(StyleResolverTests, TheMoreSpecificRuleWins)
{
    // A type selector is less specific than a class selector, so a class rule is what a theme author uses to override
    // one. Getting the comparison backwards is invisible until a theme stops applying.
    std::vector<UIStyleRule> rules;
    rules.push_back(MakeRule(UIElementType::Button, 0u, 0.5f));

    UIStyleRule classRule;
    classRule.selector.type = UIElementType::Button;
    classRule.selector.className = "primary";
    classRule.sourceOrder = 1u;
    classRule.patch.opacity = 1.0f;
    rules.push_back(classRule);

    StyleResolver resolver(rules);
    UIElement button(UIElementType::Button, "b");
    button.SetClassName("primary");

    const auto style = resolver.Resolve(button);
    EXPECT_FLOAT_EQ(style.opacity, 1.0f);
}

TEST(StyleResolverTests, EqualSpecificityResolvesBySourceOrder)
{
    // The later rule of equal specificity is the one the author wrote to override an earlier one.
    std::vector<UIStyleRule> rules;
    rules.push_back(MakeRule(UIElementType::Panel, 0u, 0.25f));
    rules.push_back(MakeRule(UIElementType::Panel, 1u, 0.75f));

    StyleResolver resolver(rules);
    UIElement panel(UIElementType::Panel, "p");

    const auto style = resolver.Resolve(panel);
    EXPECT_FLOAT_EQ(style.opacity, 0.75f);
}

TEST(StyleResolverTests, ANonMatchingRuleChangesNothing)
{
    std::vector<UIStyleRule> rules;
    rules.push_back(MakeRule(UIElementType::Button, 0u, 0.5f));

    StyleResolver resolver(rules);
    UIElement panel(UIElementType::Panel, "p");

    const auto style = resolver.Resolve(panel);
    EXPECT_FLOAT_EQ(style.opacity, 1.0f);
}

TEST(StyleResolverTests, TheBaseStyleIsPatchedRatherThanReplaced)
{
    // The cascade patches what it was given, which is what lets a resolver answer for a hypothetical element with no
    // tree around it.
    std::vector<UIStyleRule> rules;
    rules.push_back(MakeRule(UIElementType::Button, 0u, 0.5f));

    StyleResolver resolver(rules);
    UIElement button(UIElementType::Button, "b");

    UIStyle base;
    base.backgroundColor = { 1.0f, 0.0f, 0.0f, 1.0f };
    const auto style = resolver.Resolve(button, base);

    EXPECT_FLOAT_EQ(style.opacity, 0.5f);
    EXPECT_FLOAT_EQ(style.backgroundColor.r, 1.0f);
}

TEST(StyleResolverTests, TheCascadeOrderIsReportedForThemeAuthors)
{
    // "Why is this element styled this way" is answered by the order, not by the style it produced.
    std::vector<UIStyleRule> rules;
    rules.push_back(MakeRule(UIElementType::Panel, 0u, 0.25f));
    rules.push_back(MakeRule(UIElementType::Panel, 1u, 0.75f));

    StyleResolver resolver(rules);
    UIElement panel(UIElementType::Panel, "p");

    const auto order = resolver.CascadeOrder(panel);
    ASSERT_EQ(order.size(), 2u);
    EXPECT_LT(order[0]->sourceOrder, order[1]->sourceOrder);
}

TEST(StyleResolverTests, ASheetResolvesTheSameWayItDidBeforeTheSplit)
{
    // The split has to be invisible to the sheet's callers: Resolve is forwarded, so the two answers must agree.
    std::vector<UIStyleRule> rules;
    rules.push_back(MakeRule(UIElementType::Button, 0u, 0.5f));

    const auto sheet = UIStyleSheet::FromRules(rules);
    UIElement button(UIElementType::Button, "b");

    const auto viaSheet = sheet.Resolve(button);
    const StyleResolver resolver(sheet.GetRules());
    const auto viaResolver = resolver.Resolve(button);

    EXPECT_FLOAT_EQ(viaSheet.opacity, viaResolver.opacity);
}

TEST(StyleResolverTests, AnEmptyRuleSetLeavesTheStyleAlone)
{
    // A sheet with no rules must not change anything, which is what makes an unstyled document draw with its defaults.
    StyleResolver resolver(std::vector<UIStyleRule>{});
    UIElement panel(UIElementType::Panel, "p");

    const auto style = resolver.Resolve(panel);
    EXPECT_FLOAT_EQ(style.opacity, 1.0f);
    EXPECT_TRUE(style.visible);
}
} // namespace NLS::UI
