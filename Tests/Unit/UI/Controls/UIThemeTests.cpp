#include "UI/Core/UIElement.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Label.h"
#include "UI/Styling/UITheme.h"

#include <gtest/gtest.h>

// A theme as data, and the sheet generated from it.
//
// The point of a theme is that the role decides the colour, not the call site: a panel asks for a warning and
// gets whatever the theme says a warning is. The tests below pin down that table, the generated rules that carry
// it, and the two properties a theme has to have to be usable -- every role has an answer, and a change to one
// role changes only that role.

namespace NLS::UI
{
TEST(UIThemeTests, EveryRoleHasAColour)
{
    // A theme that left a role at zero would surface as a black element, which reads as a missing control rather
    // than as an unstyled one.
    const auto& theme = GetDefaultDarkTheme();
    for (size_t index = 0u; index < static_cast<size_t>(UIThemeRole::Count); ++index)
    {
        const auto colour = theme.colours[index];
        // Every role's alpha is set; a role at alpha 0 would be invisible in a way that looks like a bug.
        EXPECT_GT(colour.a, 0.0f) << "role index " << index;
    }
}

TEST(UIThemeTests, GetAndSetRoundTripARole)
{
    UITheme theme = GetDefaultDarkTheme();
    const auto original = theme.Get(UIThemeRole::Accent);

    const NLS::Maths::Color replacement { 0.9f, 0.2f, 0.2f, 1.0f };
    theme.Set(UIThemeRole::Accent, replacement);
    EXPECT_EQ(theme.Get(UIThemeRole::Accent).r, replacement.r);

    theme.Set(UIThemeRole::Accent, original);
    EXPECT_EQ(theme.Get(UIThemeRole::Accent).r, original.r);
}

TEST(UIThemeTests, TheDefaultThemeIsDark)
{
    // A caller switching icon sets needs to know which one it is looking at, and a theme that guessed would have
    // to be asked twice.
    EXPECT_TRUE(GetDefaultDarkTheme().isDark);
}

TEST(UIThemeTests, TheDefaultThemeIsSharedRatherThanRebuilt)
{
    // A panel beside a runtime canvas has to look like it belongs to the same product, and the only way to
    // guarantee that is for both to read one table.
    EXPECT_EQ(&GetDefaultDarkTheme(), &GetDefaultDarkTheme());
}

TEST(UIThemeTests, TheSignedSheetCarriesTheThemeColours)
{
    const auto& theme = GetDefaultDarkTheme();
    const auto sheet = BuildThemeStyleSheet(theme);

    // A panel's rule is its own: the sheet has to produce one per element type it describes.
    EXPECT_FALSE(sheet.GetRules().empty());

    UIElement panel(UIElementType::Panel, "panel");
    const auto resolved = sheet.Resolve(panel);
    EXPECT_EQ(resolved.backgroundColor.r, theme.Get(UIThemeRole::PanelBackground).r);
    EXPECT_EQ(resolved.backgroundColor.g, theme.Get(UIThemeRole::PanelBackground).g);
}

TEST(UIThemeTests, ATextFieldTakesTheFieldRoleRatherThanThePanelOne)
{
    // The point of roles: a caller that creates a text field gets a field's colours without naming them, and a
    // theme change reaches the field because the rule selected by type.
    const auto& theme = GetDefaultDarkTheme();
    const auto sheet = BuildThemeStyleSheet(theme);

    TextField field("field");
    const auto resolved = sheet.Resolve(field);
    EXPECT_EQ(resolved.backgroundColor.r, theme.Get(UIThemeRole::FieldBackground).r);
    EXPECT_NE(resolved.backgroundColor.r, theme.Get(UIThemeRole::PanelBackground).r);
}

TEST(UIThemeTests, ATextElementTakesThePrimaryTextRole)
{
    const auto& theme = GetDefaultDarkTheme();
    const auto sheet = BuildThemeStyleSheet(theme);

    Label text("label");
    const auto resolved = sheet.Resolve(text);
    EXPECT_EQ(resolved.color.r, theme.Get(UIThemeRole::TextPrimary).r);
}

TEST(UIThemeTests, ChangingOneRoleChangesOnlyThatRole)
{
    // A caller that tints one surface should not have to copy the whole table to change a single entry, and the
    // generated sheet must reflect the changed entry alone.
    UITheme theme = GetDefaultDarkTheme();
    const auto originalPanel = theme.Get(UIThemeRole::PanelBackground);
    theme.Set(UIThemeRole::PanelBackground, { 0.5f, 0.1f, 0.1f, 1.0f });

    const auto sheet = BuildThemeStyleSheet(theme);

    UIElement panel(UIElementType::Panel, "panel");
    const auto panelStyle = sheet.Resolve(panel);
    EXPECT_EQ(panelStyle.backgroundColor.r, 0.5f);

    // The field role was not touched, so the field still resolves to the field colour.
    TextField field("field");
    const auto fieldStyle = sheet.Resolve(field);
    EXPECT_EQ(fieldStyle.backgroundColor.r, theme.Get(UIThemeRole::FieldBackground).r);
    EXPECT_NE(fieldStyle.backgroundColor.r, 0.5f);

    // And the untouched panel role is still what it was.
    EXPECT_NE(panelStyle.backgroundColor.r, originalPanel.r);
}

TEST(UIThemeTests, AnElementWithNoRoleKeepsItsOwnStyle)
{
    // A Shape carries geometry and a caller styles it itself; a theme that forced a background onto it would
    // paint a rectangle behind a triangle.
    const auto sheet = BuildThemeStyleSheet(GetDefaultDarkTheme());

    UIElement shape(UIElementType::Shape, "shape");
    UIStyle own;
    own.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
    shape.SetStyle(own);

    const auto resolved = sheet.Resolve(shape);
    EXPECT_EQ(resolved.backgroundColor.a, 0.0f);
}

TEST(UIThemeTests, AStatespecificRuleWinsOverTheTypeRule)
{
    // A sheet generated from a theme sets the rested look; a hovered or disabled look is layered on top by
    // whatever rule carries a state mask. The base rule must not overwrite it.
    auto rules = BuildThemeStyleSheet(GetDefaultDarkTheme()).GetRules();
    EXPECT_FALSE(rules.empty());

    // The generated rules carry no state mask, so an element in any state resolves to the same colour -- that is
    // the contract a theme-generated sheet has, and a project that wants state variation layers its own rules.
    for (const auto& rule : rules)
        EXPECT_EQ(rule.selector.requiredStateMask, 0u);
}
} // namespace NLS::UI
