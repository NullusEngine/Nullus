#include "IMGUI/GUI.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/StyleCatalog.h"
#include "IMGUI/GUIUtility.h"
#include "UI/Core/UIElement.h"
#include "UI/Styling/StyleValue.h"
#include "UI/Styling/NSSParser.h"
#include "UI/Styling/NSSWriter.h"
#include "UI/Styling/UIStyleSheet.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/Scroller.h"
#include "UI/Controls/Foldout.h"
#include "UI/Controls/RepeatButton.h"
#include "UI/Controls/ProgressBar.h"
#include "UI/Controls/MinMaxSlider.h"
#include "UI/Controls/TemplateContainer.h"
#include "UI/Controls/HelpBox.h"
#include "UI/Controls/TabView.h"
#include "UI/Controls/IdFields.h"
#include "UI/Controls/SelectionControls.h"
#include "UI/Controls/ValueFields.h"
#include "UI/Controls/RemainingControls.h"
#include "UI/Controls/TreeView.h"
#include "UI/Controls/TableView.h"
#include "UI/Documents/UIElementFactory.h"
#include "UI/Controls/ScrollView.h"
#include "UI/Panels/Panel.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Events/InputEventQueue.h"
#include "UI/Layout/LayoutNode.h"
#include "UI/Layout/YogaLayoutEngine.h"

#include <gtest/gtest.h>

#include <memory>

namespace
{
using namespace NLS::UI;

TEST(StyleValueTests, UnsetInheritedAndExplicitAreDistinct)
{
    StyleValue<float> value;
    EXPECT_FALSE(value.IsSet());
    EXPECT_FALSE(value.IsInherited());

    value.SetInherited();
    EXPECT_FALSE(value.IsSet());
    EXPECT_TRUE(value.IsInherited());

    value.Set(4.0f);
    EXPECT_TRUE(value.IsSet());
    EXPECT_FALSE(value.IsInherited());
    EXPECT_FLOAT_EQ(value.Get(), 4.0f);

    value.Unset();
    EXPECT_FALSE(value.IsSet());
    EXPECT_FALSE(value.IsInherited());
}

TEST(NSSParserTests, ParsesTypeClassStateAndStylePatch)
{
    std::vector<UIStyleDiagnostic> diagnostics;
    auto sheet = NSSParser::Parse(
        ".primary { background-color: #336699; color: #ffffff; corner-radius: 4; }\n"
        "Button:hover { background-color: #4477aa; }\n",
        &diagnostics);
    ASSERT_TRUE(sheet.has_value());
    EXPECT_TRUE(diagnostics.empty());

    UIElement element(UIElementType::Button, "action");
    element.AddClass("primary");
    const auto resolved = sheet->Resolve(element, {}, static_cast<uint32_t>(UIStyleState::Hovered));
    EXPECT_FLOAT_EQ(resolved.cornerRadius, 4.0f);
    EXPECT_NEAR(resolved.backgroundColor.r, 0x44 / 255.0f, 0.01f);
    EXPECT_FLOAT_EQ(resolved.color.r, 1.0f);
}

TEST(NSSParserTests, ReportsUnsupportedPropertiesAndSelectors)
{
    std::vector<UIStyleDiagnostic> diagnostics;
    auto sheet = NSSParser::Parse("Unknown { opacity: 1; } .x { border-width: 2; }", &diagnostics);
    EXPECT_FALSE(diagnostics.empty());
    EXPECT_TRUE(sheet.has_value()); // a sheet with the valid rules is still usable
}

TEST(StyleCatalogTests, NamedStylesRoundTrip)
{
    NLS::IMGUI::StyleCatalog catalog;
    NLS::IMGUI::GUIStyle style;
    style.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    catalog.Register("button", style);
    ASSERT_NE(catalog.Find("button"), nullptr);
    EXPECT_FLOAT_EQ(catalog.GetOrDefault("button").normal.background.r, 0.2f);
    EXPECT_TRUE(catalog.Remove("button"));
    EXPECT_EQ(catalog.Find("button"), nullptr);
}

TEST(StyleHookTests, StyleHookCanReplaceBuiltInDrawing)
{
    NLS::IMGUI::Event event;
    event.type = NLS::IMGUI::EventType::Repaint;
    NLS::IMGUI::Event::SetCurrent(&event);
    NLS::IMGUI::GUIUtility::BeginGUI(NLS::IMGUI::EventType::Repaint);

    bool hookCalled = false;
    NLS::IMGUI::GUI::SetStyleDrawHook([&hookCalled](const NLS::IMGUI::GUIStyle&, const NLS::Maths::Rect& rect,
        const NLS::IMGUI::GUIContent&, bool, bool, bool, bool, UIDrawSnapshot& snapshot)
    {
        hookCalled = true;
        snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
            { 1.0f, 0.0f, 0.0f, 1.0f });
        return true;
    });

    NLS::IMGUI::GUIStyle style;
    style.normal.background = { 0.2f, 0.2f, 0.2f, 1.0f };
    NLS::IMGUI::GUIContent content;
    UIDrawSnapshot snapshot;
    NLS::IMGUI::GUI::Box({ 0.0f, 0.0f, 50.0f, 20.0f }, content, style, snapshot);
    EXPECT_TRUE(hookCalled);
    ASSERT_EQ(snapshot.vertices.size(), 4u);
    EXPECT_FLOAT_EQ(snapshot.vertices.front().color[0], 1.0f);

    NLS::IMGUI::GUI::SetStyleDrawHook({});
    NLS::IMGUI::Event::SetCurrent(nullptr);
}

TEST(StyleTests, UssLayoutPropertiesResolveIntoTheLayout)
{
    const auto sheet = NSSParser::Parse(R"css(
.flex {
    flex-grow: 1;
    flex-shrink: 0;
    flex-basis: 100px;
    justify-content: center;
    align-self: end;
    display: none;
    overflow: hidden;
    position: absolute;
}
)css");
    ASSERT_TRUE(sheet.has_value());
    ASSERT_FALSE(sheet->GetRules().empty());
    EXPECT_TRUE(sheet->GetRules()[0].patch.flexGrow.has_value());
    UIElement element(UIElementType::Panel, "flex");
    element.AddClass("flex");
    UILayoutParams direct;
    sheet->GetRules()[0].patch.ApplyTo(direct);
    EXPECT_FLOAT_EQ(direct.flexGrow, 1.0f);
    UILayoutParams layout;
    layout = sheet->ResolveLayout(element, layout);
    EXPECT_FLOAT_EQ(layout.flexGrow, 1.0f);
    EXPECT_FLOAT_EQ(layout.flexShrink, 0.0f);
    EXPECT_FLOAT_EQ(layout.flexBasis, 100.0f);
    EXPECT_EQ(layout.justify, UIJustify::Center);
    EXPECT_EQ(layout.alignSelf, UIAlignSelf::End);
    EXPECT_EQ(layout.display, UIDisplay::None);
    EXPECT_EQ(layout.overflow, UIOverflow::Hidden);
    EXPECT_EQ(layout.positionType, UIPositionType::Absolute);
}

TEST(StyleTests, UssVariablesSubstituteIntoDeclarations)
{
    const auto sheet = NSSParser::Parse(R"css(
.theme { --accent: #ff0000; }
.button { background-color: var(--accent); }
)css");
    ASSERT_TRUE(sheet.has_value());
    ASSERT_EQ(sheet->GetRules().size(), 2u);
    const auto& patch = sheet->GetRules()[1].patch;
    ASSERT_TRUE(patch.backgroundColor.has_value());
    EXPECT_FLOAT_EQ(patch.backgroundColor->r, 1.0f);
    EXPECT_FLOAT_EQ(patch.backgroundColor->g, 0.0f);
}

TEST(StyleTests, TextColorInheritsWhenTheChildHasNoSpecifiedColor)
{
    const auto sheet = NSSParser::Parse(R"css(
.parent { color: #ff0000; }
.child { background-color: #00ff00; }
)css");
    ASSERT_TRUE(sheet.has_value());
    UIElement root(UIElementType::Panel, "root");
    root.AddClass("parent");
    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    child->AddClass("child");
    root.AddChild(std::move(child));
    sheet->Apply(root);
    EXPECT_FLOAT_EQ(root.GetStyle().color.r, 1.0f);
    EXPECT_FLOAT_EQ(root.GetChildren()[0]->GetStyle().color.r, 1.0f);
    EXPECT_FLOAT_EQ(root.GetChildren()[0]->GetStyle().backgroundColor.r, 0.0f);
    EXPECT_FLOAT_EQ(root.GetChildren()[0]->GetStyle().backgroundColor.g, 1.0f);
}

TEST(StyleTests, DescendantAndChildSelectorsMatchTheTree)
{
    const auto sheet = NSSParser::Parse(R"css(
.parent .child { color: #ff0000; }
.parent > .direct { color: #0000ff; }
)css");
    ASSERT_TRUE(sheet.has_value());
    UIElement root(UIElementType::Panel, "root");
    root.AddClass("parent");
    auto descendant = std::make_unique<UIElement>(UIElementType::Panel, "descendant");
    descendant->AddClass("child");
    auto* descendantRaw = descendant.get();
    auto direct = std::make_unique<UIElement>(UIElementType::Panel, "direct");
    direct->AddClass("direct");
    auto* directRaw = direct.get();
    auto nested = std::make_unique<UIElement>(UIElementType::Panel, "nested");
    nested->AddClass("direct");
    auto* nestedRaw = nested.get();
    descendant->AddChild(std::move(nested));
    root.AddChild(std::move(descendant));
    root.AddChild(std::move(direct));

    sheet->Apply(root);
    EXPECT_FLOAT_EQ(descendantRaw->GetStyle().color.r, 1.0f);
    EXPECT_FLOAT_EQ(directRaw->GetStyle().color.b, 1.0f);
    EXPECT_FLOAT_EQ(nestedRaw->GetStyle().color.r, 1.0f);
    EXPECT_FLOAT_EQ(nestedRaw->GetStyle().color.b, 0.0f);
}

TEST(StyleTests, AncestorHoverSelectorsMatchDescendantSubjects)
{
    const auto sheet = NSSParser::Parse(R"css(
Button.row { color: #ff0000; }
Button.row:hover Text.label { color: #00ff00; }
)css");
    ASSERT_TRUE(sheet.has_value());
    UIElement row(UIElementType::Button, "row");
    row.AddClass("row");
    auto label = std::make_unique<UIElement>(UIElementType::Text, "label");
    label->AddClass("label");
    auto* labelRaw = label.get();
    row.AddChild(std::move(label));

    sheet->Apply(row);
    EXPECT_FLOAT_EQ(labelRaw->GetStyle().color.r, 1.0f);
    EXPECT_FLOAT_EQ(labelRaw->GetStyle().color.g, 0.0f);

    row.SetHovered(true);
    sheet->Apply(row);
    EXPECT_FLOAT_EQ(labelRaw->GetStyle().color.r, 0.0f);
    EXPECT_FLOAT_EQ(labelRaw->GetStyle().color.g, 1.0f);
}

TEST(UIStyleSheetTests, TreeAppliesTheSameCascadeToStyleAndLayoutAcrossStateChanges)
{
    const auto sheet = NSSParser::Parse(R"css(
Button.row:hover > Text.label { opacity: 0.4; width: 80; }
Button.row:hover > Text.label { opacity: 0.6; width: 90; }
.label { opacity: 0.8; width: 60; }
)css");
    ASSERT_TRUE(sheet.has_value());
    UIElement row(UIElementType::Button, "row");
    row.AddClass("row");
    auto label = std::make_unique<UIElement>(UIElementType::Text, "title");
    label->AddClass("label");
    auto* child = label.get();
    row.AddChild(std::move(label));

    for (const bool hovered : {false, true, false})
    {
        row.SetHovered(hovered);
        sheet->Apply(row);
        EXPECT_FLOAT_EQ(child->GetStyle().opacity, hovered ? 0.6f : 0.8f);
        EXPECT_FLOAT_EQ(child->GetLayout().size.x, hovered ? 90.0f : 60.0f);
        EXPECT_FLOAT_EQ(child->GetStyle().opacity, sheet->Resolve(*child).opacity);
        EXPECT_FLOAT_EQ(child->GetLayout().size.x, sheet->ResolveLayout(*child).size.x);
    }
}

TEST(UIStyleSheetTests, SiblingSubtreesInheritOnlyTheirOwnParentStyle)
{
    const auto sheet = NSSParser::Parse(".base { color: #0000ff; } .accent { color: #ff0000; opacity: 0.4; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement root(UIElementType::Panel, "root");
    root.AddClass("base");
    for (const auto* name : {"left", "right"})
    {
        auto branch = std::make_unique<UIElement>(UIElementType::Panel, name);
        branch->AddChild(std::make_unique<UIElement>(UIElementType::Text, "leaf"));
        root.AddChild(std::move(branch));
    }
    auto& left = *root.GetChildren()[0];
    auto& right = *root.GetChildren()[1];
    left.AddClass("accent");
    sheet->Apply(root);
    EXPECT_FLOAT_EQ(left.GetChildren()[0]->GetStyle().color.r, 1.0f);
    EXPECT_FLOAT_EQ(right.GetChildren()[0]->GetStyle().color.r, 0.0f);
    EXPECT_FLOAT_EQ(right.GetChildren()[0]->GetStyle().color.b, 1.0f);
    EXPECT_FLOAT_EQ(right.GetStyle().opacity, 1.0f);

    left.RemoveClass("accent");
    right.AddClass("accent");
    sheet->Apply(root);
    EXPECT_FLOAT_EQ(left.GetChildren()[0]->GetStyle().color.b, 1.0f);
    EXPECT_FLOAT_EQ(left.GetStyle().opacity, 1.0f);
    EXPECT_FLOAT_EQ(right.GetChildren()[0]->GetStyle().color.r, 1.0f);
    EXPECT_FLOAT_EQ(right.GetStyle().opacity, 0.4f);
}

TEST(UIStyleSheetTests, TreeMatchesIndividualResolutionWithMoreClassesThanMaskBits)
{
    UIElement root(UIElementType::Panel, "root");
    std::vector<UIStyleRule> rules;
    for (uint32_t index = 0; index < 65u; ++index)
    {
        auto& rule = rules.emplace_back();
        rule.selector.type = UIElementType::Button;
        rule.selector.className = "item-" + std::to_string(index);
        rule.selector.classNames = {"active"};
        rule.sourceOrder = index;
        rule.patch.width = 10.0f + index;

        auto item = std::make_unique<UIElement>(UIElementType::Button, "item");
        item->AddClass(rule.selector.className);
        item->AddClass("active");
        root.AddChild(std::move(item));
    }
    auto& wildcard = rules.emplace_back();
    auto& subject = wildcard.selector.parts.emplace_back();
    subject.wildcard = true;
    subject.type = UIElementType::Text;
    subject.classes = {"active"};
    wildcard.patch.height = 25.0f;

    const auto sheet = UIStyleSheet::FromRules(std::move(rules));
    sheet.Apply(root);
    for (const auto& item : root.GetChildren())
    {
        EXPECT_FLOAT_EQ(item->GetLayout().size.x, sheet.ResolveLayout(*item).size.x);
        EXPECT_FLOAT_EQ(item->GetLayout().size.y, 25.0f);
    }
}

TEST(UIStyleSheetTests, NamedSelectorFieldsMatchTheEquivalentCompound)
{
    UIStyleSelector selector;
    selector.type = UIElementType::Button;
    selector.id = "action";
    selector.className = "button";
    selector.classNames = {"primary"};
    selector.requiredStateMask = static_cast<uint32_t>(UIStyleState::Hovered);
    selector.negatedStateMask = static_cast<uint32_t>(UIStyleState::Disabled);
    selector.rootOnly = true;
    UIStyleSelectorPart part;
    part.type = selector.type;
    part.id = selector.id;
    part.classes = {"button", "primary"};
    part.requiredStateMask = selector.requiredStateMask;
    part.negatedStateMask = selector.negatedStateMask;
    part.rootOnly = true;
    EXPECT_EQ(selector.Specificity(), part.Specificity());

    UIElement button(UIElementType::Button, "action");
    button.AddClass("button");
    EXPECT_FALSE(selector.Matches(button, selector.requiredStateMask));
    button.AddClass("primary");
    EXPECT_TRUE(selector.Matches(button, selector.requiredStateMask));
    EXPECT_FALSE(selector.Matches(button, 0u));
    EXPECT_FALSE(selector.Matches(button, selector.requiredStateMask | selector.negatedStateMask));
}

TEST(NSSParserTests, ScopedVariablesCascadeAcrossSheetsAndRoundTrip)
{
    const auto tokens = NSSParser::Parse(R"(
        :root { --spacing: 3px; }
        #first { --spacing: 5px; }
        .pane { --spacing: 8px; }
        .pane:hover { --spacing: 12px; }
    )");
    const auto canonical = UIStyleSheet::CanonicalizeSource(R"(
        .field { gap: var(--missing, var(--spacing)); opacity: var(--fade, 0.6); }
        .pane { --fade: 0.4; }
    )");
    ASSERT_TRUE(tokens);
    ASSERT_TRUE(canonical);
    EXPECT_NE(canonical->find("--fade: 0.4"), std::string::npos);
    EXPECT_NE(canonical->find("var(--missing, var(--spacing))"), std::string::npos);
    EXPECT_EQ(UIStyleSheet::CanonicalizeSource(*canonical), canonical);
    const auto sheet = NSSParser::Parse(*canonical);
    ASSERT_TRUE(sheet);
    UIElement root(UIElementType::Panel, "root");
    auto addField = [](UIElement& parent)
    {
        auto field = std::make_unique<UIElement>(UIElementType::Button, "control");
        auto* raw = field.get();
        raw->AddClass("field");
        parent.AddChild(std::move(field));
        return raw;
    };
    auto pane = std::make_unique<UIElement>(UIElementType::Panel, "first");
    pane->AddClass("pane");
    auto* first = addField(*pane);
    root.AddChild(std::move(pane));
    auto* second = addField(root);
    ApplyStyleSheets(root, {std::make_shared<UIStyleSheet>(*tokens), std::make_shared<UIStyleSheet>(*sheet)});
    EXPECT_FLOAT_EQ(first->GetLayout().spacing, 5.0f);
    EXPECT_FLOAT_EQ(second->GetLayout().spacing, 3.0f);
    EXPECT_FLOAT_EQ(first->GetStyle().opacity, 0.4f);
    EXPECT_FLOAT_EQ(second->GetStyle().opacity, 0.6f);
    EXPECT_FLOAT_EQ(sheet->Resolve(*first).opacity, 0.4f);
}

TEST(NSSParserTests, CyclesAndMissingValuesRespectFallbackAndDeclarationOrder)
{
    auto sheet = NSSParser::Parse(R"(
        :root { --a: var(--b); --b: var(--a); }
        Button { opacity: var(--a, var(--fallback, 0.3)); gap: 9px; gap: var(--absent); }
        Button:hover { --fallback: 0.8; }
    )");
    ASSERT_TRUE(sheet);
    UIElement element(UIElementType::Button, "control");
    EXPECT_FLOAT_EQ(sheet->Resolve(element).opacity, 0.3f);
    EXPECT_FLOAT_EQ(sheet->Resolve(element, {}, static_cast<uint32_t>(UIStyleState::Hovered)).opacity, 0.8f);
    EXPECT_FLOAT_EQ(sheet->ResolveLayout(element).spacing, 9.0f);
}

TEST(NSSParserTests, InheritsCustomPropertiesAcrossSheets)
{
    auto variablesSheet = NSSParser::Parse(".theme { --accent: #ff0000; }");
    ASSERT_TRUE(variablesSheet.has_value());

    auto rulesSheet = NSSParser::Parse(
        ".accent { color: var(--accent); }",
        nullptr,
        &variablesSheet->GetVariables());
    ASSERT_TRUE(rulesSheet.has_value());

    UIElement element(UIElementType::Button, "accented");
    element.AddClass("accent");
    const auto resolved = rulesSheet->Resolve(element);
    EXPECT_NEAR(resolved.color.r, 1.0f, 0.01f);
    EXPECT_NEAR(resolved.color.g, 0.0f, 0.01f);
    EXPECT_NEAR(resolved.color.b, 0.0f, 0.01f);
}

TEST(UIStyleSheetTests, InheritedColorRefreshesWhenTheAncestorChanges)
{
    UIElement root(UIElementType::Panel, "root");
    root.AddClass("theme");
    auto child = std::make_unique<UIElement>(UIElementType::Button, "child");
    auto* childRaw = child.get();
    root.AddChild(std::move(child));

    UIStyleSelector selector;
    selector.className = "theme";
    UIStylePatch redPatch;
    redPatch.color = NLS::Maths::Color{ 1.0f, 0.0f, 0.0f, 1.0f };
    auto redSheet = UIStyleSheet::FromRules({ UIStyleRule{ selector, redPatch, 0u } });
    redSheet.Apply(root);
    EXPECT_NEAR(childRaw->GetStyle().color.r, 1.0f, 0.01f);

    UIStylePatch bluePatch;
    bluePatch.color = NLS::Maths::Color{ 0.0f, 0.0f, 1.0f, 1.0f };
    auto blueSheet = UIStyleSheet::FromRules({ UIStyleRule{ selector, bluePatch, 0u } });
    blueSheet.Apply(root);
    EXPECT_NEAR(childRaw->GetStyle().color.b, 1.0f, 0.01f);
}

TEST(NSSParserTests, ParsesLayoutEdgeProperties)
{
    auto sheet = NSSParser::Parse(
        ".box { width: 120; height: 40; min-width: 30; margin-left: 6; padding-top: 8; "
        "gap: 5; flex-direction: row; left: 3; top: 4; }");
    ASSERT_TRUE(sheet.has_value());

    UIElement element(UIElementType::Panel, "box");
    element.AddClass("box");
    const auto layout = sheet->ResolveLayout(element);
    EXPECT_FLOAT_EQ(layout.size.x, 120.0f);
    EXPECT_FLOAT_EQ(layout.size.y, 40.0f);
    EXPECT_FLOAT_EQ(layout.minSize.x, 30.0f);
    EXPECT_EQ(layout.marginEdgeMask & 1u, 1u);
    EXPECT_FLOAT_EQ(layout.marginEdges.x, 6.0f);
    EXPECT_EQ(layout.paddingEdgeMask & 2u, 2u);
    EXPECT_FLOAT_EQ(layout.paddingEdges.y, 8.0f);
    EXPECT_FLOAT_EQ(layout.spacing, 5.0f);
    EXPECT_EQ(layout.direction, UIStackDirection::Horizontal);
    EXPECT_EQ(layout.positionEdgeMask, 3u);
    EXPECT_FLOAT_EQ(layout.positionEdges.x, 3.0f);
    EXPECT_FLOAT_EQ(layout.positionEdges.y, 4.0f);
}

TEST(StyleLayoutTests, PerSidePaddingAndMarginReachYoga)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "edge-root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    rootLayout.size = { 100.0f, 100.0f };
    rootLayout.paddingEdgeMask = 1u | (1u << 1u);
    rootLayout.paddingEdges = { 10.0f, 5.0f, 0.0f, 0.0f };
    root->SetLayout(rootLayout);

    auto child = std::make_unique<UIElement>(UIElementType::Panel, "edge-child");
    UILayoutParams childLayout;
    childLayout.size = { 20.0f, 20.0f };
    childLayout.marginEdgeMask = 1u;
    childLayout.marginEdges = { 4.0f, 0.0f, 0.0f, 0.0f };
    child->SetLayout(childLayout);
    auto* childRaw = child.get();
    root->AddChild(std::move(child));

    YogaLayoutEngine engine;
    engine.Attach(*root);
    ASSERT_TRUE(engine.Calculate(100.0f, 100.0f, 1.0f));
    const auto* node = childRaw->GetLayoutNode();
    ASSERT_NE(node, nullptr);
    EXPECT_FLOAT_EQ(node->GetLeft(), 14.0f);
    EXPECT_FLOAT_EQ(node->GetTop(), 5.0f);
}

TEST(NSSParserTests, ResolvesBorderAndPerCornerRadii)
{
    auto sheet = NSSParser::Parse(
        ".card { border-width: 2; border-color: #ff0000; "
        "border-top-left-radius: 8; border-bottom-right-radius: 12; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "card");
    element.AddClass("card");
    const auto style = sheet->Resolve(element);
    EXPECT_FLOAT_EQ(style.borderWidth, 2.0f);
    EXPECT_NEAR(style.borderColor.r, 1.0f, 0.01f);
    EXPECT_FLOAT_EQ(style.cornerRadii.x, 8.0f);
    EXPECT_FLOAT_EQ(style.cornerRadii.z, 12.0f);
}

TEST(StyleDrawTests, BorderProducesFourExtraQuads)
{
    UIElement element(UIElementType::Panel, "bordered");
    UIStyle style;
    style.backgroundColor = { 0.2f, 0.2f, 0.2f, 1.0f };
    style.borderWidth = 2.0f;
    style.borderColor = { 1.0f, 0.0f, 0.0f, 1.0f };
    element.SetStyle(style);
    UILayoutParams layout;
    layout.size = { 50.0f, 20.0f };
    element.SetLayout(layout);
    element.LayoutWith({ 50.0f, 20.0f }, 1.0f);

    UIDrawSnapshot snapshot;
    element.BuildDrawSnapshot(snapshot);
    EXPECT_GE(snapshot.batches.size(), 5u);
}

TEST(NSSParserTests, ParsesBackgroundImageProperties)
{
    auto sheet = NSSParser::Parse(
        ".image { background-image: 7; background-image-uv: 0 0 1 1; "
        "background-image-tint: #ffffff; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "image");
    element.AddClass("image");
    const auto style = sheet->Resolve(element);
    EXPECT_EQ(style.backgroundImageTextureId, 7u);
    EXPECT_FLOAT_EQ(style.backgroundImageUv.z, 1.0f);
    EXPECT_FLOAT_EQ(style.backgroundImageTint.r, 1.0f);
}

TEST(StyleDrawTests, BackgroundImageBecomesATexturedBatch)
{
    UIElement element(UIElementType::Panel, "image");
    UIStyle style;
    style.backgroundImageTextureId = 7u;
    style.backgroundImageGeneration = 1u;
    style.backgroundImageTint = { 1.0f, 1.0f, 1.0f, 1.0f };
    element.SetStyle(style);
    UILayoutParams layout;
    layout.size = { 40.0f, 30.0f };
    element.SetLayout(layout);
    element.LayoutWith({ 40.0f, 30.0f }, 1.0f);

    UIDrawSnapshot snapshot;
    element.BuildDrawSnapshot(snapshot);
    ASSERT_FALSE(snapshot.batches.empty());
    EXPECT_EQ(snapshot.batches.back().textureId, 7u);
}

TEST(NSSParserTests, ParsesCursorStyle)
{
    auto sheet = NSSParser::Parse(".editable { cursor: text; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::TextField, "editable");
    element.AddClass("editable");
    const auto style = sheet->Resolve(element);
    EXPECT_EQ(style.cursor, UICursor::Text);
}

TEST(NSSParserTests, ParsesFontStyle)
{
    auto sheet = NSSParser::Parse(".text { font-size: 22; font-asset: 5; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Text, "text");
    element.AddClass("text");
    const auto style = sheet->Resolve(element);
    EXPECT_EQ(style.fontSize, 22u);
    EXPECT_EQ(style.fontAssetId, 5u);
    EXPECT_TRUE(style.fontSizeSpecified);
}

TEST(UIStyleSheetTests, FontStyleInheritsToChildren)
{
    UIElement root(UIElementType::Panel, "root");
    root.AddClass("theme");
    auto child = std::make_unique<UIElement>(UIElementType::Text, "child");
    auto* childRaw = child.get();
    root.AddChild(std::move(child));

    UIStyleSelector selector;
    selector.className = "theme";
    UIStylePatch patch;
    patch.fontSize = 22u;
    patch.fontAssetId = 5u;
    auto sheet = UIStyleSheet::FromRules({ UIStyleRule{ selector, patch, 0u } });
    sheet.Apply(root);

    EXPECT_EQ(root.GetFontPixelSize(), 22u);
    EXPECT_EQ(root.GetFontAssetId(), 5u);
    EXPECT_EQ(childRaw->GetFontPixelSize(), 22u);
}

TEST(NSSParserTests, ParsesTextAlignment)
{
    auto sheet = NSSParser::Parse(".centered { text-align: center; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Text, "centered");
    element.AddClass("centered");
    EXPECT_EQ(sheet->Resolve(element).textAlign, UITextAlign::Center);
}

TEST(StyleDrawTests, CenteredTextOffsetsTheRun)
{
    Label element("centered-text");
    UIStyle style;
    style.textAlign = UITextAlign::Center;
    element.SetStyle(style);
    element.SetText("A");
    UILayoutParams layout;
    layout.size = { 100.0f, 20.0f };
    element.SetLayout(layout);
    element.LayoutWith({ 100.0f, 20.0f }, 1.0f);

    UIDrawSnapshot snapshot;
    element.BuildDrawSnapshot(snapshot);
    ASSERT_FALSE(snapshot.textRuns.empty());
    EXPECT_GT(snapshot.textRuns.front().x, 0.0f);
}

TEST(NSSParserTests, ParsesTextSpacingAndNoWrap)
{
    auto sheet = NSSParser::Parse(
        ".text { letter-spacing: 2; word-spacing: 3; white-space: nowrap; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Text, "text");
    element.AddClass("text");
    const auto style = sheet->Resolve(element);
    EXPECT_FLOAT_EQ(style.letterSpacing, 2.0f);
    EXPECT_FLOAT_EQ(style.wordSpacing, 3.0f);
    EXPECT_EQ(style.whiteSpace, UITextWhiteSpace::NoWrap);
}

TEST(StyleDrawTests, TextRunCarriesSpacingAndNoWrap)
{
    Label label("spaced-text");
    UIStyle style;
    style.letterSpacing = 2.0f;
    style.wordSpacing = 3.0f;
    style.whiteSpace = UITextWhiteSpace::NoWrap;
    label.SetStyle(style);
    label.SetText("hello world");
    UILayoutParams layout;
    layout.size = { 40.0f, 20.0f };
    label.SetLayout(layout);
    label.LayoutWith({ 40.0f, 20.0f }, 1.0f);

    UIDrawSnapshot snapshot;
    label.BuildDrawSnapshot(snapshot);
    ASSERT_FALSE(snapshot.textRuns.empty());
    EXPECT_FLOAT_EQ(snapshot.textRuns.front().letterSpacing, 2.0f);
    EXPECT_FLOAT_EQ(snapshot.textRuns.front().wordSpacing, 3.0f);
    EXPECT_TRUE(snapshot.textRuns.front().noWrap);
    EXPECT_FLOAT_EQ(snapshot.textRuns.front().width, 0.0f);
}

TEST(NSSParserTests, ParsesTransformProperties)
{
    auto sheet = NSSParser::Parse(
        ".moved { translate: 10 5; scale: 2; rotate: 45; transform-origin: 0.5 0.5; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "moved");
    element.AddClass("moved");
    const auto style = sheet->Resolve(element);
    EXPECT_FLOAT_EQ(style.translate.x, 10.0f);
    EXPECT_FLOAT_EQ(style.translate.y, 5.0f);
    EXPECT_FLOAT_EQ(style.scale.x, 2.0f);
    EXPECT_FLOAT_EQ(style.scale.y, 2.0f);
    EXPECT_FLOAT_EQ(style.rotate, 45.0f);
}

TEST(StyleDrawTests, TranslateMovesElementGeometry)
{
    UIElement element(UIElementType::Panel, "translated");
    UIStyle style;
    style.backgroundColor = { 1.0f, 0.0f, 0.0f, 1.0f };
    style.translate = { 10.0f, 5.0f };
    element.SetStyle(style);
    UILayoutParams layout;
    layout.size = { 40.0f, 30.0f };
    element.SetLayout(layout);
    element.LayoutWith({ 40.0f, 30.0f }, 1.0f);

    UIDrawSnapshot snapshot;
    element.BuildDrawSnapshot(snapshot);
    ASSERT_FALSE(snapshot.vertices.empty());
    EXPECT_NEAR(snapshot.vertices.front().position[0], 10.0f, 0.01f);
    EXPECT_NEAR(snapshot.vertices.front().position[1], 5.0f, 0.01f);
}

TEST(NSSParserTests, ParsesTransitionProperties)
{
    auto sheet = NSSParser::Parse(
        ".fade { transition-property: opacity, background-color; "
        "transition-duration: 200ms; transition-delay: 50ms; "
        "transition-timing-function: ease-out; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "fade");
    element.AddClass("fade");
    const auto style = sheet->Resolve(element);
    EXPECT_EQ(style.transitionProperties & TransitionOpacity, TransitionOpacity);
    EXPECT_EQ(style.transitionProperties & TransitionBackgroundColor, TransitionBackgroundColor);
    EXPECT_FLOAT_EQ(style.transitionDuration, 0.2f);
    EXPECT_FLOAT_EQ(style.transitionDelay, 0.05f);
    EXPECT_EQ(style.transitionEasing, UIEasing::EaseOut);
}

TEST(StyleTransitionTests, BackgroundColorInterpolatesOverTime)
{
    UIElement element(UIElementType::Panel, "fade");
    UIStyle startStyle;
    startStyle.backgroundColor = { 1.0f, 0.0f, 0.0f, 1.0f };
    element.SetStyle(startStyle);

    UIStyle target = startStyle;
    target.backgroundColor = { 0.0f, 0.0f, 1.0f, 1.0f };
    target.transitionProperties = TransitionBackgroundColor;
    target.transitionDuration = 1.0f;
    target.transitionEasing = UIEasing::Linear;

    element.ApplyStyleTarget(target, 0.0);
    element.ApplyStyleTarget(target, 0.5);
    EXPECT_NEAR(element.GetStyle().backgroundColor.r, 0.5f, 0.05f);
    EXPECT_NEAR(element.GetStyle().backgroundColor.b, 0.5f, 0.05f);
    element.ApplyStyleTarget(target, 1.1);
    EXPECT_NEAR(element.GetStyle().backgroundColor.b, 1.0f, 0.01f);
}

TEST(NSSParserTests, ParsesTextOutlineStyle)
{
    auto sheet = NSSParser::Parse(
        ".outlined { text-outline-width: 2; text-outline-color: #000000; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Text, "outlined");
    element.AddClass("outlined");
    const auto style = sheet->Resolve(element);
    EXPECT_FLOAT_EQ(style.textOutlineWidth, 2.0f);
    EXPECT_NEAR(style.textOutlineColor.a, 1.0f, 0.01f);
}

TEST(StyleDrawTests, OutlineStyleReachesTheTextRun)
{
    Label label("outlined-text");
    UIStyle style;
    style.textOutlineWidth = 2.0f;
    style.textOutlineColor = { 0.0f, 0.0f, 0.0f, 1.0f };
    label.SetStyle(style);
    label.SetText("A");
    UILayoutParams layout;
    layout.size = { 30.0f, 20.0f };
    label.SetLayout(layout);
    label.LayoutWith({ 30.0f, 20.0f }, 1.0f);
    UIDrawSnapshot snapshot;
    label.BuildDrawSnapshot(snapshot);
    ASSERT_FALSE(snapshot.textRuns.empty());
    EXPECT_FLOAT_EQ(snapshot.textRuns.front().outlineWidth, 2.0f);
}

TEST(NSSParserTests, ParsesOverflowBorderSidesAndBackgroundTiling)
{
    auto sheet = NSSParser::Parse(
        ".tile { text-overflow: ellipsis; border-top-color: #ff0000; "
        "background-repeat: repeat; background-size: 10 10; background-position: 4 4; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "tile");
    element.AddClass("tile");
    const auto style = sheet->Resolve(element);
    EXPECT_EQ(style.textOverflow, UITextOverflow::Ellipsis);
    EXPECT_TRUE(style.borderTopColorSpecified);
    EXPECT_NEAR(style.borderTopColor.r, 1.0f, 0.01f);
    EXPECT_TRUE(style.backgroundRepeatX);
    EXPECT_TRUE(style.backgroundRepeatY);
    EXPECT_FLOAT_EQ(style.backgroundSize.x, 10.0f);
    EXPECT_FLOAT_EQ(style.backgroundPosition.y, 4.0f);
}

TEST(StyleDrawTests, TiledBackgroundEmitsMultipleBatches)
{
    UIElement element(UIElementType::Panel, "tiled");
    UIStyle style;
    style.backgroundImageTextureId = 7u;
    style.backgroundImageGeneration = 1u;
    style.backgroundSize = { 10.0f, 10.0f };
    style.backgroundRepeatX = true;
    style.backgroundRepeatY = true;
    element.SetStyle(style);
    UILayoutParams layout;
    layout.size = { 40.0f, 30.0f };
    element.SetLayout(layout);
    element.LayoutWith({ 40.0f, 30.0f }, 1.0f);

    UIDrawSnapshot snapshot;
    element.BuildDrawSnapshot(snapshot);
    EXPECT_GE(snapshot.batches.size(), 10u);
}

TEST(NSSParserTests, ParsesPerSideWidthsAndCoverMode)
{
    auto sheet = NSSParser::Parse(
        ".card { border-top-width: 3; border-right-width: 1; "
        "background-size: contain; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "card");
    element.AddClass("card");
    const auto style = sheet->Resolve(element);
    EXPECT_FLOAT_EQ(style.borderTopWidth, 3.0f);
    EXPECT_FLOAT_EQ(style.borderRightWidth, 1.0f);
    EXPECT_TRUE(style.borderTopWidthSpecified);
    EXPECT_EQ(style.backgroundSizeMode, UIBackgroundSizeMode::Contain);
}

TEST(StyleDrawTests, PerSideWidthsProduceOnlySpecifiedEdges)
{
    UIElement element(UIElementType::Panel, "border-sides");
    UIStyle style;
    style.backgroundColor = { 0.2f, 0.2f, 0.2f, 1.0f };
    style.borderTopWidth = 4.0f;
    style.borderTopWidthSpecified = true;
    style.borderColor = { 1.0f, 0.0f, 0.0f, 1.0f };
    element.SetStyle(style);
    UILayoutParams layout;
    layout.size = { 40.0f, 30.0f };
    element.SetLayout(layout);
    element.LayoutWith({ 40.0f, 30.0f }, 1.0f);

    UIDrawSnapshot snapshot;
    element.BuildDrawSnapshot(snapshot);
    EXPECT_EQ(snapshot.batches.size(), 2u);
}

TEST(NSSParserTests, ParsesPerPropertyTransitionLists)
{
    auto sheet = NSSParser::Parse(
        ".fade { transition-property: opacity, translate; "
        "transition-duration: 1s, 2s; transition-timing-function: linear, ease-in; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "fade");
    element.AddClass("fade");
    const auto style = sheet->Resolve(element);
    ASSERT_EQ(style.transitionSpecs.size(), 2u);
    EXPECT_EQ(style.transitionSpecs[0].properties, static_cast<uint32_t>(TransitionOpacity));
    EXPECT_FLOAT_EQ(style.transitionSpecs[0].duration, 1.0f);
    EXPECT_EQ(style.transitionSpecs[1].properties, static_cast<uint32_t>(TransitionTranslate));
    EXPECT_FLOAT_EQ(style.transitionSpecs[1].duration, 2.0f);
    EXPECT_EQ(style.transitionSpecs[1].easing, UIEasing::EaseIn);
}

TEST(StyleTransitionTests, ImmediateStyleClearsPreviousValuesAndRestartsTheNextTransition)
{
    UIElement element(UIElementType::Panel, "fade");
    UIStyle initial;
    initial.opacity = 1.0f;
    initial.fontAssetPath = "fonts/previous-font-face.ttf";
    element.SetStyle(initial);

    UIStyle fade;
    fade.opacity = 0.0f;
    fade.transitionProperties = TransitionOpacity;
    fade.transitionDuration = 1.0f;
    element.ApplyStyleTarget(fade, 0.0);
    element.ApplyStyleTarget(fade, 0.5);
    EXPECT_NEAR(element.GetStyle().opacity, 0.5f, 0.01f);

    UIStyle immediate;
    immediate.opacity = 0.8f;
    element.ApplyStyleTarget(immediate, 0.6);
    EXPECT_FLOAT_EQ(element.GetStyle().opacity, 0.8f);
    EXPECT_EQ(element.GetAuthoredStyle().fontAssetPath, initial.fontAssetPath);
    element.SetStyle(immediate);
    EXPECT_TRUE(element.GetAuthoredStyle().fontAssetPath.empty());
    EXPECT_TRUE(element.GetStyle().fontAssetPath.empty());
    element.ApplyStyleTarget(fade, 1.0);
    element.ApplyStyleTarget(fade, 1.5);
    EXPECT_NEAR(element.GetStyle().opacity, 0.4f, 0.01f);
}

TEST(StyleTransitionTests, EachPropertyUsesItsOwnDuration)
{
    UIElement element(UIElementType::Panel, "multi-fade");
    UIStyle startStyle;
    startStyle.opacity = 1.0f;
    startStyle.translate = { 0.0f, 0.0f };
    element.SetStyle(startStyle);

    UIStyle target = startStyle;
    target.opacity = 0.0f;
    target.translate = { 10.0f, 0.0f };
    UIStyleTransitionSpec opacitySpec;
    opacitySpec.properties = TransitionOpacity;
    opacitySpec.duration = 1.0f;
    UIStyleTransitionSpec translateSpec;
    translateSpec.properties = TransitionTranslate;
    translateSpec.duration = 2.0f;
    target.transitionSpecs = { opacitySpec, translateSpec };

    element.ApplyStyleTarget(target, 0.0);
    element.ApplyStyleTarget(target, 0.5);
    EXPECT_NEAR(element.GetStyle().opacity, 0.5f, 0.02f);
    EXPECT_NEAR(element.GetStyle().translate.x, 2.5f, 0.05f);
    element.ApplyStyleTarget(target, 2.1);
    EXPECT_NEAR(element.GetStyle().translate.x, 10.0f, 0.01f);
}

TEST(NSSParserTests, BoxShadowCascadesAndClearsAfterSerialization)
{
    const auto sheet = NSSParser::Parse(R"css(
        .container { --shade: rgba(20, 40, 80, 0.4); }
        .card { box-shadow: -2px 3px 4 -1px var(--shade); }
        .card:hover { box-shadow: none; }
        .fixed { box-shadow: 1 2 #abcdef80; }
    )css");
    ASSERT_TRUE(sheet);
    const auto saved = NSSParser::Parse(NSSWriter::Write(*sheet));
    ASSERT_TRUE(saved);
    UIElement root;
    root.AddClass("container");
    auto& card = root.AddChild(std::make_unique<UIElement>());
    card.AddClass("card");
    auto& plain = card.AddChild(std::make_unique<UIElement>());
    auto& fixed = root.AddChild(std::make_unique<UIElement>());
    fixed.AddClass("fixed");
    saved->Apply(root);
    const auto shadow = card.GetStyle().boxShadow;
    EXPECT_FLOAT_EQ(shadow.offset.x, -2.0f);
    EXPECT_FLOAT_EQ(shadow.offset.y, 3.0f);
    EXPECT_FLOAT_EQ(shadow.blur, 4.0f);
    EXPECT_FLOAT_EQ(shadow.spread, -1.0f);
    EXPECT_FLOAT_EQ(shadow.color.a, 0.4f);
    EXPECT_FLOAT_EQ(plain.GetStyle().boxShadow.color.a, 0.0f);
    EXPECT_FLOAT_EQ(fixed.GetStyle().boxShadow.color.a, 128.0f / 255.0f);
    card.SetHovered(true);
    saved->Apply(root);
    EXPECT_FLOAT_EQ(card.GetStyle().boxShadow.color.a, 0.0f);
    card.SetHovered(false);
    saved->Apply(root);
    EXPECT_EQ(card.GetStyle().boxShadow, shadow);
}

TEST(NSSParserTests, RejectsInvalidBoxShadowLengthsAndColors)
{
    for (const char* value : {"1 2 -1 red", "1em 2 black", "1 2 3 4 5 red", "1 2", "1px red", "0 0 nan black", "0 0 1 #xyz"})
    {
        SCOPED_TRACE(value);
        EXPECT_FALSE(NSSParser::ParseInline(std::string("box-shadow: ") + value));
    }
}

TEST(StyleDrawTests, BoxShadowUsesAncestorClipAndSurvivesPaintCache)
{
    UIElement root;
    UILayoutParams parentLayout;
    parentLayout.size = {120.0f, 80.0f};
    parentLayout.clipChildren = true;
    root.SetLayout(parentLayout);
    auto& child = root.AddChild(std::make_unique<UIElement>());
    UILayoutParams layout;
    layout.positionType = UIPositionType::Absolute;
    layout.size = {40.0f, 24.0f};
    layout.offsetMin = {15.0f, 12.0f};
    layout.clipChildren = true;
    child.SetLayout(layout);
    UIStyle style;
    style.backgroundColor = {1.0f, 1.0f, 1.0f, 1.0f};
    style.cornerRadius = 4.0f;
    style.boxShadow = {{0.0f, 3.0f}, 2.0f, 0.0f, {0.0f, 0.0f, 0.0f, 0.4f}};
    child.SetStyle(style);
    child.SetInteractive(true);
    root.LayoutWith({120.0f, 80.0f}, 1.0f);
    const auto rect = child.GetLayoutRect();
    const auto paint = [&]
    {
        UIDrawSnapshot frame;
        root.BuildDrawSnapshot(frame);
        return frame;
    };
    const auto first = paint();
    const auto cached = paint();
    ASSERT_GT(cached.batches.size(), 1u);
    EXPECT_EQ(first.batches.size(), cached.batches.size());
    EXPECT_GT(cached.diagnostics.paintBlockHitCount, 0u);
    const auto& outer = cached.batches.front();
    const auto& fill = cached.batches.back();
    ASSERT_LT(outer.clipIndex, cached.clips.size());
    ASSERT_LT(fill.clipIndex, cached.clips.size());
    EXPECT_FLOAT_EQ(cached.clips[outer.clipIndex].right, 120.0f);
    EXPECT_FLOAT_EQ(cached.clips[fill.clipIndex].right, rect.x + rect.width);
    EXPECT_GT(outer.vertexCount, 4u);
    float bottom = 0.0f;
    for (uint32_t i = 0; i < outer.vertexCount; ++i)
        bottom = (std::max)(bottom, cached.vertices[outer.firstVertex + i].position[1]);
    EXPECT_FLOAT_EQ(bottom, rect.y + rect.height + 5.0f);
    EXPECT_NE(root.HitTest({rect.x + 10.0f, bottom - 1.0f}), &child);
    style.boxShadow = {};
    child.SetStyle(style);
    EXPECT_EQ(paint().batches.size(), 1u);
}

TEST(NSSParserTests, ParsesTextShadowStyle)
{
    auto sheet = NSSParser::Parse(".shadow { text-shadow: 2 3 4 #000000; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Text, "shadow");
    element.AddClass("shadow");
    const auto style = sheet->Resolve(element);
    EXPECT_FLOAT_EQ(style.textShadowOffset.x, 2.0f);
    EXPECT_FLOAT_EQ(style.textShadowOffset.y, 3.0f);
    EXPECT_FLOAT_EQ(style.textShadowBlur, 4.0f);
}

TEST(StyleDrawTests, ShadowStyleReachesTheTextRun)
{
    Label label("shadow-text");
    UIStyle style;
    style.textShadowOffset = { 2.0f, 3.0f };
    style.textShadowColor = { 0.0f, 0.0f, 0.0f, 1.0f };
    label.SetStyle(style);
    label.SetText("A");
    UILayoutParams layout;
    layout.size = { 30.0f, 20.0f };
    label.SetLayout(layout);
    label.LayoutWith({ 30.0f, 20.0f }, 1.0f);
    UIDrawSnapshot snapshot;
    label.BuildDrawSnapshot(snapshot);
    ASSERT_FALSE(snapshot.textRuns.empty());
    EXPECT_FLOAT_EQ(snapshot.textRuns.front().shadowOffset.x, 2.0f);
}

TEST(NSSParserTests, ParsesImageSlice)
{
    auto sheet = NSSParser::Parse(".frame { image-slice: 8 8 8 8; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "frame");
    element.AddClass("frame");
    const auto style = sheet->Resolve(element);
    EXPECT_FLOAT_EQ(style.sliceInsets.x, 8.0f);
    EXPECT_FLOAT_EQ(style.sliceInsets.w, 8.0f);
}

TEST(StyleDrawTests, NineSliceEmitsNineBatches)
{
    UIElement element(UIElementType::Panel, "frame");
    UIStyle style;
    style.backgroundImageTextureId = 7u;
    style.backgroundImageGeneration = 1u;
    style.backgroundImageWidth = 64.0f;
    style.backgroundImageHeight = 64.0f;
    style.sliceInsets = { 8.0f, 8.0f, 8.0f, 8.0f };
    element.SetStyle(style);
    UILayoutParams layout;
    layout.size = { 100.0f, 100.0f };
    element.SetLayout(layout);
    element.LayoutWith({ 100.0f, 100.0f }, 1.0f);

    UIDrawSnapshot snapshot;
    element.BuildDrawSnapshot(snapshot);
    EXPECT_EQ(snapshot.batches.size(), 9u);
}

TEST(NSSParserTests, ParsesStyleAliasesAndParagraphSpacing)
{
    auto sheet = NSSParser::Parse(
        ".alias { visibility: hidden; paragraph-spacing: 4; "
        "slice-left: 6; background-scale-mode: scale-to-fit; "
        "text-align: center; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Text, "alias");
    element.AddClass("alias");
    const auto style = sheet->Resolve(element);
    EXPECT_FALSE(style.visible);
    EXPECT_FLOAT_EQ(style.paragraphSpacing, 4.0f);
    EXPECT_FLOAT_EQ(style.sliceInsets.x, 6.0f);
    EXPECT_EQ(style.backgroundSizeMode, UIBackgroundSizeMode::Contain);
    EXPECT_EQ(style.textAlign, UITextAlign::Center);
}

TEST(NSSParserTests, ParsesFontStyleAndWeight)
{
    auto sheet = NSSParser::Parse(".bold { font-style: bold-italic; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Text, "bold");
    element.AddClass("bold");
    EXPECT_EQ(sheet->Resolve(element).fontStyle, UIFontStyle::BoldItalic);
}

TEST(StyleDrawTests, FontStyleReachesTheTextRun)
{
    Label label("bold-text");
    UIStyle style;
    style.fontStyle = UIFontStyle::Italic;
    label.SetStyle(style);
    label.SetText("A");
    UILayoutParams layout;
    layout.size = { 30.0f, 20.0f };
    label.SetLayout(layout);
    label.LayoutWith({ 30.0f, 20.0f }, 1.0f);
    UIDrawSnapshot snapshot;
    label.BuildDrawSnapshot(snapshot);
    ASSERT_FALSE(snapshot.textRuns.empty());
    EXPECT_EQ(snapshot.textRuns.front().fontStyle, UIFontStyle::Italic);
}

TEST(NSSParserTests, ParsesTextOverflowPosition)
{
    auto sheet = NSSParser::Parse(
        ".elide { text-overflow: ellipsis; text-overflow-position: start; }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Text, "elide");
    element.AddClass("elide");
    const auto style = sheet->Resolve(element);
    EXPECT_EQ(style.textOverflow, UITextOverflow::Ellipsis);
    EXPECT_EQ(style.textOverflowPosition, UITextOverflowPosition::Start);
}

TEST(UIStyleSheetTests, AssetPathsResolveThroughHostHook)
{
    UIStyleAssetResolver resolver;
    resolver.texture = [](const std::string& path) -> std::optional<UIStyleResolvedTexture>
    {
        if (path != "textures/frame.png")
            return std::nullopt;
        return UIStyleResolvedTexture{ 9u, 2u, 64u, 64u };
    };
    resolver.font = [](const std::string& path) -> std::optional<uint64_t>
    {
        return path == "fonts/main.ttf" ? std::optional<uint64_t>(7u) : std::nullopt;
    };
    SetUIStyleAssetResolver(resolver);

    auto sheet = NSSParser::Parse(
        ".asset { background-image: url(\"textures/frame.png\"); "
        "font-asset: url(\"fonts/main.ttf\"); }");
    ASSERT_TRUE(sheet.has_value());
    UIElement element(UIElementType::Panel, "asset");
    element.AddClass("asset");
    sheet->Apply(element);

    EXPECT_EQ(element.GetStyle().backgroundImageTextureId, 9u);
    EXPECT_EQ(element.GetStyle().backgroundImageGeneration, 2u);
    EXPECT_FLOAT_EQ(element.GetStyle().backgroundImageWidth, 64.0f);
    EXPECT_EQ(element.GetFontAssetId(), 7u);
    ClearUIStyleAssetResolver();
}

TEST(PanelCursorTests, HoveredCursorReachesTheHostCallback)
{
    class CursorPanel final : public Panel
    {
    public:
        CursorPanel()
            : Panel({ .name = "Cursor", .identity = "cursor", .dock = EPanelDock::Center, .opened = true })
        {
        }

    protected:
        std::unique_ptr<UIElement> BuildContent(float, float) override
        {
            auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
            UIStyle style;
            style.cursor = UICursor::Text;
            root->SetStyle(style);
            root->SetInteractive(true);
            UILayoutParams layout;
            layout.size = { 100.0f, 100.0f };
            root->SetLayout(layout);
            return root;
        }
    };

    CursorPanel panel;
    UICursor reported = UICursor::Default;
    panel.SetCursorChangedCallback([&reported](const UICursor cursor) { reported = cursor; });
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrameAt(100.0f, 100.0f, 1u, snapshot));
    UIInputEvent move;
    move.type = UIEventType::PointerMove;
    move.position = { 10.0f, 10.0f };
    panel.DispatchAt(move);
    EXPECT_EQ(reported, UICursor::Text);
}

TEST(ScrollerTests, DragMovesTheThumbAndTheBoundScrollView)
{
    ScrollView view("scroll");
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    view.Synchronize(options);
    view.SetContentExtent({ 0.0f, 300.0f });
    EXPECT_FLOAT_EQ(view.GetViewExtent().y, 100.0f);
    EXPECT_FLOAT_EQ(view.GetMaxOffset().y, 200.0f);

    Scroller scroller("scroller");
    UILayoutParams layout;
    layout.size = { 16.0f, 100.0f };
    scroller.SetLayout(layout);
    scroller.LayoutWith({ 16.0f, 100.0f }, 1.0f);
    scroller.SetPageSize(0.3f);
    scroller.BindScrollView(&view);

    UIEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 8.0f, 24.0f };
    scroller.OnDefaultAction(down);
    EXPECT_FLOAT_EQ(scroller.GetValue(), 0.0f);

    UIEvent move;
    move.type = UIEventType::PointerMove;
    move.position = { 8.0f, 60.0f };
    scroller.OnDefaultAction(move);
    EXPECT_GT(view.GetScrollOffset().y, 50.0f);

    UIEvent up;
    up.type = UIEventType::PointerUp;
    up.position = { 8.0f, 60.0f };
    scroller.OnDefaultAction(up);
    EXPECT_FALSE(scroller.GetValue() < 0.0f || scroller.GetValue() > 1.0f);
}

TEST(ScrollerTests, ScrollViewOffsetUpdatesTheThumb)
{
    ScrollView view("scroll");
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    view.Synchronize(options);
    view.SetContentExtent({ 0.0f, 300.0f });

    Scroller scroller("scroller");
    UILayoutParams layout;
    layout.size = { 16.0f, 100.0f };
    scroller.SetLayout(layout);
    scroller.LayoutWith({ 16.0f, 100.0f }, 1.0f);
    scroller.BindScrollView(&view);

    view.SetOffset({ 0.0f, 150.0f });
    EXPECT_NEAR(scroller.GetValue(), 0.75f, 0.05f);
}

TEST(ScrollViewTests, WheelChangesTheOffsetAndNotifies)
{
    ScrollView view("scroll");
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    options.region.scrollVertical = true;
    view.Synchronize(options);
    view.SetContentExtent({ 0.0f, 300.0f });

    float notified = -1.0f;
    view.SetScrollChangedCallback([&notified](const NLS::Maths::Vector2 offset) { notified = offset.y; });
    EXPECT_TRUE(view.ApplyWheel(1.0));
    EXPECT_GT(view.GetScrollOffset().y, 0.0f);
    EXPECT_EQ(notified, view.GetScrollOffset().y);
}

TEST(ControlFactoryTests, CreatesFoldoutAndScrollerClasses)
{
    auto foldout = CreateElementByName("Foldout", "settings");
    ASSERT_NE(foldout, nullptr);
    const auto* foldoutControl = dynamic_cast<Foldout*>(foldout.get());
    ASSERT_NE(foldoutControl, nullptr);
    EXPECT_TRUE(foldout->HasClass("foldout"));
    ASSERT_NE(foldoutControl->GetContent(), nullptr);
    EXPECT_TRUE(foldoutControl->GetContent()->HasClass("foldout__content"));

    auto scroller = CreateElementByName("Scrollbar", "vertical");
    ASSERT_NE(scroller, nullptr);
    EXPECT_TRUE(dynamic_cast<Scroller*>(scroller.get()) != nullptr);
    EXPECT_TRUE(scroller->HasClass("scroller"));

    EXPECT_TRUE(HasControlClass(UIElementType::Foldout));
    EXPECT_TRUE(HasControlClass(UIElementType::Scrollbar));

    auto documentFoldout = CreateDocumentElement(UIElementType::Foldout, "document-foldout", NLS::Guid::Empty());
    ASSERT_NE(documentFoldout, nullptr);
    EXPECT_NE(dynamic_cast<Foldout*>(documentFoldout.get()), nullptr);

    auto sheet = NSSParser::Parse(".foldout { opacity: 0.5; }");
    ASSERT_TRUE(sheet.has_value());
    auto styled = CreateElementByName("Foldout", "styled");
    ASSERT_NE(styled, nullptr);
    sheet->Apply(*styled);
    EXPECT_FLOAT_EQ(styled->GetStyle().opacity, 0.5f);
}

TEST(ControlFactoryTests, CreatesTheRemainingWalletControls)
{
    auto repeat = CreateElementByName("RepeatButton", "repeat");
    ASSERT_NE(repeat, nullptr);
    const auto* repeatButton = dynamic_cast<RepeatButton*>(repeat.get());
    ASSERT_NE(repeatButton, nullptr);
    EXPECT_EQ(repeatButton->GetBehaviour().mode, EButtonMode::Repeat);
    EXPECT_TRUE(repeatButton->HasClass("repeat-button"));

    auto progress = CreateElementByName("ProgressBar", "progress");
    ASSERT_NE(progress, nullptr);
    auto* progressBar = dynamic_cast<ProgressBar*>(progress.get());
    ASSERT_NE(progressBar, nullptr);
    progressBar->SetRange(0.0f, 100.0f);
    progressBar->SetProgressValue(50.0f);
    EXPECT_NEAR(progressBar->GetNormalizedValue(), 0.5f, 0.001f);
    EXPECT_TRUE(progressBar->HasClass("progress-bar"));

    auto templateContainer = CreateElementByName("TemplateContainer", "template");
    ASSERT_NE(templateContainer, nullptr);
    auto* container = dynamic_cast<TemplateContainer*>(templateContainer.get());
    ASSERT_NE(container, nullptr);
    container->SetTemplateFactory([]()
    {
        return std::make_unique<UIElement>(UIElementType::Text, "template-child");
    });
    ASSERT_NE(container->GetTemplateRoot(), nullptr);
    EXPECT_TRUE(container->HasClass("template-container"));
}

TEST(MinMaxSliderTests, DragMovesTheClosestHandle)
{
    MinMaxSlider slider("range");
    UILayoutParams layout;
    layout.size = { 200.0f, 20.0f };
    slider.SetLayout(layout);
    slider.LayoutWith({ 200.0f, 20.0f }, 1.0f);
    slider.SetRange(0.0f, 100.0f);
    slider.SetValues(25.0f, 75.0f);

    UIEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 50.0f, 10.0f };
    slider.OnDefaultAction(down);
    down.type = UIEventType::PointerMove;
    down.position = { 60.0f, 10.0f };
    slider.OnDefaultAction(down);
    EXPECT_GT(slider.GetLowValue(), 25.0f);
    EXPECT_FLOAT_EQ(slider.GetHighValue(), 75.0f);

    slider.SetStep(5.0f);
    UIEvent key;
    key.type = UIEventType::KeyDown;
    key.keyCode = 39u;
    slider.OnDefaultAction(key);
    EXPECT_GT(slider.GetLowValue(), 30.0f);

    slider.SetDirection(UISliderDirection::Vertical);
    slider.SetLowLimit(0.0f);
    slider.SetHighLimit(100.0f);
    slider.SetValues(40.0f, 60.0f);
    key = UIEvent{};
    key.type = UIEventType::KeyDown;
    key.keyCode = 40u;
    slider.OnDefaultAction(key);
    EXPECT_GT(slider.GetLowValue(), 40.0f);
}

TEST(ControlFactoryTests, CreatesHelpBoxAndTabView)
{
    auto help = CreateElementByName("HelpBox", "help");
    ASSERT_NE(help, nullptr);
    auto* helpBox = dynamic_cast<HelpBox*>(help.get());
    ASSERT_NE(helpBox, nullptr);
    helpBox->SetMessage("A message");
    EXPECT_EQ(helpBox->GetMessage(), "A message");
    EXPECT_TRUE(helpBox->HasClass("help-box"));

    auto tabs = CreateElementByName("TabView", "tabs");
    ASSERT_NE(tabs, nullptr);
    auto* tabView = dynamic_cast<TabView*>(tabs.get());
    ASSERT_NE(tabView, nullptr);
    const uint32_t first = tabView->AddTab("First", std::make_unique<UIElement>(UIElementType::Text, "first-page"));
    tabView->AddTab("Second", std::make_unique<UIElement>(UIElementType::Text, "second-page"));
    EXPECT_EQ(tabView->GetTabCount(), 2u);
    EXPECT_EQ(tabView->GetSelectedTab(), first);
    tabView->SelectTab(1u);
    EXPECT_EQ(tabView->GetSelectedTab(), 1u);
}

TEST(ControlFactoryTests, CreatesIdentityFields)
{
    auto hash = CreateElementByName("Hash128Field", "hash");
    ASSERT_NE(hash, nullptr);
    auto* hashField = dynamic_cast<Hash128Field*>(hash.get());
    ASSERT_NE(hashField, nullptr);
    hashField->SetHashValue("00112233445566778899aabbccddeeff");
    EXPECT_EQ(hashField->GetHashValue(), "00112233445566778899aabbccddeeff");
    EXPECT_TRUE(hashField->HasClass("hash128-field"));

    auto guid = CreateElementByName("GUIDField", "guid");
    ASSERT_NE(guid, nullptr);
    auto* guidField = dynamic_cast<GUIDField*>(guid.get());
    ASSERT_NE(guidField, nullptr);
    guidField->SetGuidValue("11111111-1111-4111-8111-111111111111");
    EXPECT_EQ(guidField->GetGuidValue(), "11111111-1111-4111-8111-111111111111");

    auto entity = CreateElementByName("EntityIdField", "entity");
    ASSERT_NE(entity, nullptr);
    auto* entityField = dynamic_cast<EntityIdField*>(entity.get());
    ASSERT_NE(entityField, nullptr);
    entityField->SetEntityValue("42");
    EXPECT_EQ(entityField->GetEntityValue(), "42");
}

TEST(ControlFactoryTests, CreatesSelectionControls)
{
    auto radioElement = CreateElementByName("RadioButtonGroup", "radio");
    ASSERT_NE(radioElement, nullptr);
    auto* radio = dynamic_cast<RadioButtonGroup*>(radioElement.get());
    ASSERT_NE(radio, nullptr);
    radio->AddOption("One");
    radio->AddOption("Two");
    EXPECT_EQ(radio->GetOptionCount(), 2u);
    radio->SetSelected(1u);
    EXPECT_EQ(radio->GetSelected(), 1u);
    EXPECT_TRUE(radio->HasClass("radio-button-group"));

    auto stripElement = CreateElementByName("ButtonStripField", "strip");
    ASSERT_NE(stripElement, nullptr);
    auto* strip = dynamic_cast<ButtonStripField*>(stripElement.get());
    ASSERT_NE(strip, nullptr);
    strip->AddOption("A");
    strip->AddOption("B");
    EXPECT_EQ(strip->GetOptionCount(), 2u);
    strip->SetSelected(1u);
    EXPECT_EQ(strip->GetSelected(), 1u);
    EXPECT_TRUE(strip->HasClass("button-strip-field"));
}

TEST(ControlFactoryTests, CreatesNumericCompoundFields)
{
    auto quaternion = CreateElementByName("QuaternionEulerField", "quaternion");
    ASSERT_NE(quaternion, nullptr);
    auto* quaternionField = dynamic_cast<QuaternionEulerField*>(quaternion.get());
    ASSERT_NE(quaternionField, nullptr);
    quaternionField->SetQuaternionValue({ 1.0f, 2.0f, 3.0f, 4.0f });
    EXPECT_FLOAT_EQ(quaternionField->GetQuaternionValue().w, 4.0f);
    EXPECT_EQ(quaternionField->GetChildren().size(), 4u);
    EXPECT_NE(dynamic_cast<TextField*>(quaternionField->GetChildren().front().get()), nullptr);

    auto bounds = CreateElementByName("BoundsField", "bounds");
    ASSERT_NE(bounds, nullptr);
    auto* boundsField = dynamic_cast<BoundsField*>(bounds.get());
    ASSERT_NE(boundsField, nullptr);
    UIBounds value;
    value.center = { 1.0f, 2.0f, 3.0f };
    value.extents = { 4.0f, 5.0f, 6.0f };
    boundsField->SetBoundsValue(value);
    EXPECT_FLOAT_EQ(boundsField->GetBoundsValue().extents.z, 6.0f);
    EXPECT_EQ(boundsField->GetChildren().size(), 6u);

    auto boundsInt = CreateElementByName("BoundsIntField", "bounds-int");
    ASSERT_NE(boundsInt, nullptr);
    auto* boundsIntField = dynamic_cast<BoundsIntField*>(boundsInt.get());
    ASSERT_NE(boundsIntField, nullptr);
    UIBoundsInt intValue;
    intValue.center = { 1, 2, 3 };
    intValue.extents = { 4, 5, 6 };
    boundsIntField->SetBoundsIntValue(intValue);
    EXPECT_EQ(boundsIntField->GetBoundsIntValue().extents[2], 6);

    auto mask = CreateElementByName("MaskField", "mask");
    ASSERT_NE(mask, nullptr);
    auto* maskField = dynamic_cast<MaskField*>(mask.get());
    ASSERT_NE(maskField, nullptr);
    maskField->SetMaskValue(3);
    EXPECT_EQ(maskField->GetMaskValue(), 3);

    auto mask64 = CreateElementByName("Mask64Field", "mask64");
    ASSERT_NE(mask64, nullptr);
    auto* mask64Field = dynamic_cast<Mask64Field*>(mask64.get());
    ASSERT_NE(mask64Field, nullptr);
    mask64Field->SetMask64Value(7u);
    EXPECT_EQ(mask64Field->GetMask64Value(), 7u);
}

TEST(ControlFactoryTests, CreatesCompositeContainers)
{
    auto toolbarElement = CreateElementByName("Toolbar", "toolbar");
    ASSERT_NE(toolbarElement, nullptr);
    auto* toolbar = dynamic_cast<Toolbar*>(toolbarElement.get());
    ASSERT_NE(toolbar, nullptr);
    toolbar->AddItem("Play");
    toolbar->AddItem("Stop");
    EXPECT_EQ(toolbar->GetItemCount(), 2u);

    auto menuElement = CreateElementByName("GenericDropdownMenu", "menu");
    ASSERT_NE(menuElement, nullptr);
    auto* menu = dynamic_cast<GenericDropdownMenu*>(menuElement.get());
    ASSERT_NE(menu, nullptr);
    menu->AddItem("First");
    EXPECT_EQ(menu->GetItemCount(), 1u);
    menu->SetOpen(true);
    EXPECT_TRUE(menu->IsOpen());

    auto splitElement = CreateElementByName("TwoPaneSplitView", "split");
    ASSERT_NE(splitElement, nullptr);
    auto* split = dynamic_cast<TwoPaneSplitView*>(splitElement.get());
    ASSERT_NE(split, nullptr);
    split->SetSplitRatio(0.25f);
    EXPECT_FLOAT_EQ(split->GetSplitRatio(), 0.25f);

    auto draggerElement = CreateElementByName("TabDragger", "dragger");
    ASSERT_NE(draggerElement, nullptr);
    auto* dragger = dynamic_cast<TabDragger*>(draggerElement.get());
    ASSERT_NE(dragger, nullptr);
    dragger->SetAttachedTab(2u);
    EXPECT_EQ(dragger->GetAttachedTab(), 2u);

    auto treeElement = CreateElementByName("TreeView", "tree");
    ASSERT_NE(treeElement, nullptr);
    auto* tree = dynamic_cast<TreeViewElement*>(treeElement.get());
    ASSERT_NE(tree, nullptr);

    class OneNodeModel final : public TreeModel
    {
    public:
        uint32_t GetRootCount() const override { return 1u; }
        void GetRoot(uint32_t, TreeModelNode& out) const override
        {
            out.nodeId = 1u;
            out.text = "Root";
        }
        void GetChild(uint64_t, uint32_t, TreeModelNode& out) const override { out = {}; }
        uint32_t GetChildCount(uint64_t) const override { return 0u; }
    } model;
    TreeViewSettings treeSettings;
    treeSettings.width = 200.0f;
    treeSettings.height = 100.0f;
    tree->SetModel(&model);
    tree->SetSettings(treeSettings);
    EXPECT_GT(tree->GetBuiltRowCount(), 0u);
    EXPECT_GT(tree->GetVisibleRowCount(), 0u);

    auto gridElement = CreateElementByName("GridViewControl", "grid");
    ASSERT_NE(gridElement, nullptr);
    auto* grid = dynamic_cast<GridViewControl*>(gridElement.get());
    ASSERT_NE(grid, nullptr);

    class FiveRowModel final : public TableModel
    {
    public:
        uint32_t GetRowCount() const override { return 5u; }
        void GetRow(uint32_t index, TableRow& out) const override
        {
            out.rowId = index + 1u;
            TableCell cell;
            cell.text = "Row " + std::to_string(index);
            out.cells.push_back(cell);
        }
    } rowModel;
    grid->SetModel(&rowModel);
    EXPECT_EQ(grid->GetRowCount(), 5u);
}

TEST(FoldoutBehaviorTests, ValueTextAndLabelClickMatchTheControlContract)
{
    Foldout foldout("settings");
    foldout.SetText("Settings");
    EXPECT_EQ(foldout.GetText(), "Settings");
    EXPECT_TRUE(foldout.GetContent()->GetStyle().visible);
    ASSERT_NE(foldout.GetHeader(), nullptr);

    bool reported = true;
    foldout.OnValueChanged = [&reported](bool value) { reported = value; };
    foldout.SetValue(false);
    EXPECT_FALSE(foldout.IsExpanded());
    EXPECT_FALSE(foldout.GetContent()->GetStyle().visible);
    EXPECT_FALSE(reported);

    foldout.SetValueWithoutNotify(true);
    EXPECT_TRUE(foldout.IsExpanded());
    EXPECT_TRUE(foldout.GetContent()->GetStyle().visible);
    EXPECT_FALSE(reported);

    foldout.SetToggleOnLabelClick(false);
    UIEvent click;
    click.type = UIEventType::Click;
    click.position = { 80.0f, 4.0f };
    foldout.OnDefaultAction(click);
    EXPECT_TRUE(foldout.IsExpanded());

    foldout.SetToggleOnLabelClick(true);
    click.position = { 80.0f, 4.0f };
    foldout.OnDefaultAction(click);
    EXPECT_FALSE(foldout.IsExpanded());

    click.position = { 4.0f, 4.0f };
    foldout.OnDefaultAction(click);
    EXPECT_TRUE(foldout.IsExpanded());
}

TEST(TreeViewNavigationTests, SelectionAndKeyboardFollowTheVisibleProjection)
{
    class RowsModel final : public TreeModel
    {
    public:
        uint32_t GetRootCount() const override { return 3u; }
        void GetRoot(uint32_t index, TreeModelNode& out) const override
        {
            out.nodeId = index + 1u;
            out.text = "Node " + std::to_string(index);
        }
        void GetChild(uint64_t, uint32_t, TreeModelNode& out) const override { out = {}; }
        uint32_t GetChildCount(uint64_t) const override { return 0u; }
    } model;

    TreeView view;
    TreeViewSettings settings;
    settings.width = 300.0f;
    settings.height = 100.0f;
    settings.allowMultiSelection = true;
    view.SetModel(&model);
    view.SetSettings(settings);
    ASSERT_NE(view.BuildFrame(), nullptr);
    ASSERT_EQ(view.GetVisibleRowCount(), 3u);

    EXPECT_TRUE(view.SelectNode(2u, false));
    EXPECT_EQ(view.GetSelectedNode(), 2u);
    EXPECT_TRUE(view.SelectNode(3u, true));
    EXPECT_EQ(view.GetSelectedNodes().size(), 2u);
    EXPECT_EQ(view.GetSelectedNodes().back(), 3u);

    view.ClearSelection();
    ASSERT_TRUE(view.SelectNode(1u, false));
    EXPECT_TRUE(view.HandleKeyNavigation(40u, 0u));
    EXPECT_EQ(view.GetSelectedNode(), 2u);
    EXPECT_TRUE(view.HandleKeyNavigation(38u, 0u));
    EXPECT_EQ(view.GetSelectedNode(), 1u);
    EXPECT_TRUE(view.HandleKeyNavigation(35u, 0u));
    EXPECT_EQ(view.GetSelectedNode(), 3u);
    EXPECT_TRUE(view.HandleKeyNavigation(36u, 0u));
    EXPECT_EQ(view.GetSelectedNode(), 1u);

    EXPECT_TRUE(view.HandleKeyNavigation(40u, UIInputModifierShift));
    EXPECT_EQ(view.GetSelectedNode(), 2u);
    EXPECT_EQ(view.GetSelectedNodes().size(), 2u);

    uint64_t renameId = 0u;
    std::string renameText;
    view.OnRenameRequest = [&renameId, &renameText](uint64_t nodeId, const std::string& text)
    {
        renameId = nodeId;
        renameText = text;
    };
    view.SetSelectedNode(1u);
    EXPECT_TRUE(view.HandleKeyNavigation(113u, 0u));
    EXPECT_EQ(renameId, 1u);
    EXPECT_EQ(renameText, "Node 0");
}

TEST(ProgressBarBehaviorTests, TitleRangeAndValueFollowTheControlContract)
{
    auto progressElement = CreateElementByName("ProgressBar", "progress");
    ASSERT_NE(progressElement, nullptr);
    auto* progress = dynamic_cast<ProgressBar*>(progressElement.get());
    ASSERT_NE(progress, nullptr);

    progress->SetTitle("Loading");
    EXPECT_EQ(progress->GetTitle(), "Loading");
    EXPECT_EQ(progress->GetText(), "Loading");

    progress->SetLowValue(10.0f);
    progress->SetHighValue(20.0f);
    EXPECT_FLOAT_EQ(progress->GetLowValue(), 10.0f);
    EXPECT_FLOAT_EQ(progress->GetHighValue(), 20.0f);

    int changes = 0;
    progress->OnValueChanged = [&changes](float) { ++changes; };
    progress->SetProgressValue(15.0f);
    EXPECT_NEAR(progress->GetNormalizedValue(), 0.5f, 0.001f);
    EXPECT_EQ(changes, 1);

    progress->SetValueWithoutNotify(25.0f);
    EXPECT_FLOAT_EQ(progress->GetProgressValue(), 20.0f);
    EXPECT_EQ(changes, 1);

    progress->SetValueProperty(12.0f);
    EXPECT_FLOAT_EQ(progress->GetProgressValue(), 12.0f);
    EXPECT_EQ(changes, 1);
}

TEST(GridViewBehaviorTests, RowsSortAndKeyboardSelectThroughTheTableView)
{
    class Rows final : public TableModel
    {
    public:
        uint32_t GetRowCount() const override { return 3u; }
        void GetRow(uint32_t index, TableRow& out) const override
        {
            out.rowId = index + 1u;
            TableCell cell;
            cell.text = std::to_string(index + 1u);
            cell.number = static_cast<double>(index + 1u);
            out.cells.push_back(cell);
        }
    } model;

    auto gridElement = CreateElementByName("GridViewControl", "grid");
    ASSERT_NE(gridElement, nullptr);
    auto* grid = dynamic_cast<GridViewControl*>(gridElement.get());
    ASSERT_NE(grid, nullptr);

    TableColumn column;
    column.id = "value";
    column.header = "Value";
    column.sortable = true;
    column.widthMode = ETableColumnWidth::Fixed;
    column.width = 120.0f;
    grid->SetColumns({ column });
    grid->SetColumnWidth("value", 160.0f);
    EXPECT_FLOAT_EQ(grid->GetColumnWidth("value"), 160.0f);
    TableSettings settings;
    settings.width = 200.0f;
    settings.height = 80.0f;
    settings.allowMultiSelection = true;
    grid->SetSettings(settings);
    grid->SetModel(&model);
    ASSERT_GT(grid->GetBuiltRowCount(), 0u);

    grid->SetSelectedRow(2u);
    EXPECT_EQ(grid->GetSelectedRow(), std::optional<uint64_t>(2u));
    EXPECT_TRUE(grid->SelectRow(1u, true));
    EXPECT_EQ(grid->GetSelectedRows().size(), 2u);
    grid->SetSelectedRow(2u);
    UIEvent key;
    key.type = UIEventType::KeyDown;
    key.keyCode = 40u;
    grid->OnDefaultAction(key);
    EXPECT_EQ(grid->GetSelectedRow(), std::optional<uint64_t>(3u));

    EXPECT_TRUE(grid->SortBy("value", false));
    EXPECT_EQ(grid->GetSortColumn(), "value");
    EXPECT_FALSE(grid->IsSortAscending());
}

TEST(TabViewBehaviorTests, TabsCanBeClosedAndSelected)
{
    auto tabsElement = CreateElementByName("TabView", "tabs");
    ASSERT_NE(tabsElement, nullptr);
    auto* tabs = dynamic_cast<TabView*>(tabsElement.get());
    ASSERT_NE(tabs, nullptr);
    tabs->SetTabsCloseable(true);
    tabs->AddTab("First", std::make_unique<UIElement>(UIElementType::Text, "first"));
    tabs->AddTab("Second", std::make_unique<UIElement>(UIElementType::Text, "second"));
    tabs->AddTab("Third", std::make_unique<UIElement>(UIElementType::Text, "third"));
    EXPECT_EQ(tabs->GetTabCount(), 3u);
    EXPECT_EQ(tabs->GetActiveTab(), 0u);

    tabs->SetActiveTab(1u);
    EXPECT_EQ(tabs->GetActiveTab(), 1u);
    tabs->MoveTab(2u, 0u);
    EXPECT_EQ(tabs->GetTabCount(), 3u);
    EXPECT_EQ(tabs->GetActiveTab(), 2u);
    tabs->MoveTab(2u, 1u);
    EXPECT_EQ(tabs->GetActiveTab(), 1u);

    ASSERT_GE(tabs->GetChildren().size(), 2u);
    ASSERT_FALSE(tabs->GetChildren()[0]->GetChildren().empty());
    auto* firstTab = tabs->GetChildren()[0]->GetChildren().front().get();
    ASSERT_NE(firstTab, nullptr);
    UIEvent down;
    down.type = UIEventType::PointerDown;
    down.position = { 10.0f, 10.0f };
    firstTab->InvokeEventListeners(down, false);
    UIEvent move;
    move.type = UIEventType::PointerMove;
    move.position = { 120.0f, 10.0f };
    firstTab->InvokeEventListeners(move, false);
    UIEvent up;
    up.type = UIEventType::PointerUp;
    up.position = { 120.0f, 10.0f };
    firstTab->InvokeEventListeners(up, false);
    EXPECT_EQ(tabs->GetActiveTab(), 1u);

    tabs->RemoveTab(0u);
    EXPECT_EQ(tabs->GetTabCount(), 2u);
    EXPECT_EQ(tabs->GetActiveTab(), 0u);
    tabs->RemoveTab(1u);
    EXPECT_EQ(tabs->GetTabCount(), 1u);
    tabs->RemoveTab(0u);
    EXPECT_EQ(tabs->GetTabCount(), 0u);

    tabs->AddTab("A", std::make_unique<UIElement>(UIElementType::Text, "a"));
    tabs->AddTab("B", std::make_unique<UIElement>(UIElementType::Text, "b"));
    tabs->AddTab("C", std::make_unique<UIElement>(UIElementType::Text, "c"));
    tabs->AddTab("D", std::make_unique<UIElement>(UIElementType::Text, "d"));
    tabs->SetTabBarOverflow(true);
    tabs->SetMaxVisibleTabs(2u);
    EXPECT_EQ(tabs->GetOverflowTabCount(), 2u);
}

TEST(ToolbarBehaviorTests, SeparatorsAndClearItems)
{
    auto toolbarElement = CreateElementByName("Toolbar", "toolbar");
    ASSERT_NE(toolbarElement, nullptr);
    auto* toolbar = dynamic_cast<Toolbar*>(toolbarElement.get());
    ASSERT_NE(toolbar, nullptr);
    toolbar->AddItem("One");
    toolbar->AddSeparator();
    toolbar->AddItem("Two");
    EXPECT_EQ(toolbar->GetItemCount(), 2u);
    EXPECT_EQ(toolbar->GetSeparatorCount(), 1u);
    toolbar->ClearItems();
    EXPECT_EQ(toolbar->GetItemCount(), 0u);
    EXPECT_EQ(toolbar->GetSeparatorCount(), 0u);

    toolbar->AddItem("A");
    toolbar->AddItem("B");
    toolbar->AddItem("C");
    toolbar->AddItem("D");
    toolbar->SetOverflowEnabled(true);
    toolbar->SetMaxVisibleItems(2u);
    EXPECT_EQ(toolbar->GetOverflowItemCount(), 2u);
    ASSERT_GE(toolbar->GetChildren().size(), 2u);
    EXPECT_TRUE(toolbar->GetChildren()[toolbar->GetChildren().size() - 2]->GetStyle().visible);
}

TEST(DropdownMenuBehaviorTests, ItemsCheckStateAndEscapeCloseThePopup)
{
    auto menuElement = CreateElementByName("GenericDropdownMenu", "menu");
    ASSERT_NE(menuElement, nullptr);
    auto* menu = dynamic_cast<GenericDropdownMenu*>(menuElement.get());
    ASSERT_NE(menu, nullptr);
    menu->AddItem("Plain");
    menu->AddItem("Checked", true, {});
    menu->AddDisabledItem("Disabled");
    menu->AddSeparator();
    EXPECT_EQ(menu->GetItemCount(), 3u);
    EXPECT_EQ(menu->GetSeparatorCount(), 1u);
    EXPECT_FALSE(menu->IsOpen());

    menu->ShowAt({ 40.0f, 20.0f });
    EXPECT_TRUE(menu->IsOpen());

    UIEvent escape;
    escape.type = UIEventType::KeyDown;
    escape.keyCode = 27u;
    menu->OnDefaultAction(escape);
    EXPECT_FALSE(menu->IsOpen());
}

TEST(MaskFieldBehaviorTests, OptionsBuildThePopupAndMaskSummary)
{
    auto maskElement = CreateElementByName("MaskField", "mask");
    ASSERT_NE(maskElement, nullptr);
    auto* mask = dynamic_cast<MaskField*>(maskElement.get());
    ASSERT_NE(mask, nullptr);
    mask->SetOptions({ "A", "B", "C" });
    mask->SetMaskValue(3);
    EXPECT_EQ(mask->GetMaskValue(), 3);
    EXPECT_EQ(mask->GetText(), "A | B");
    ASSERT_FALSE(mask->GetChildren().empty());
    const auto* menu = mask->GetChildren().front().get();
    ASSERT_NE(menu, nullptr);
    EXPECT_EQ(menu->GetChildren().size(), 3u);
    mask->SetMenuOpen(true);
    EXPECT_TRUE(menu->GetStyle().visible);
    mask->SetMenuOpen(false);
    EXPECT_FALSE(menu->GetStyle().visible);

    auto mask64Element = CreateElementByName("Mask64Field", "mask64");
    ASSERT_NE(mask64Element, nullptr);
    auto* mask64 = dynamic_cast<Mask64Field*>(mask64Element.get());
    ASSERT_NE(mask64, nullptr);
    mask64->SetOptions({ "X", "Y" });
    mask64->SetMask64Value(2u);
    EXPECT_EQ(mask64->GetMask64Value(), 2u);
    EXPECT_EQ(mask64->GetText(), "Y");
}

TEST(NSSParserTests, ParsesMarginPaddingAndBorderColorShorthands)
{
    std::vector<UIStyleDiagnostic> diagnostics;
    auto sheet = NSSParser::Parse(R"css(
.card {
    margin: 4px 8px 12px 16px;
    padding: 2px 6px;
    border-color: #111111 #222222 #333333 #444444;
}
)css", &diagnostics);
    ASSERT_TRUE(sheet.has_value());
    ASSERT_FALSE(sheet->GetRules().empty());
    const auto& patch = sheet->GetRules()[0].patch;
    ASSERT_TRUE(patch.marginTop.has_value());
    ASSERT_TRUE(patch.marginRight.has_value());
    ASSERT_TRUE(patch.marginBottom.has_value());
    ASSERT_TRUE(patch.marginLeft.has_value());
    EXPECT_FLOAT_EQ(*patch.marginTop, 4.0f);
    EXPECT_FLOAT_EQ(*patch.marginRight, 8.0f);
    EXPECT_FLOAT_EQ(*patch.marginBottom, 12.0f);
    EXPECT_FLOAT_EQ(*patch.marginLeft, 16.0f);
    ASSERT_TRUE(patch.paddingTop.has_value());
    EXPECT_FLOAT_EQ(*patch.paddingTop, 2.0f);
    EXPECT_FLOAT_EQ(*patch.paddingLeft, 6.0f);
    ASSERT_TRUE(patch.borderTopColor.has_value());
    ASSERT_TRUE(patch.borderLeftColor.has_value());
    EXPECT_NEAR(patch.borderTopColor->r, 0x11 / 255.0f, 0.001f);
    EXPECT_NEAR(patch.borderLeftColor->r, 0x44 / 255.0f, 0.001f);
}

TEST(NSSParserTests, ParsesCompoundClassSelectors)
{
    const auto sheet = NSSParser::Parse(".button.primary { opacity: 0.5; }\n");
    ASSERT_TRUE(sheet.has_value());
    ASSERT_EQ(sheet->GetRules().size(), 1u);
    const auto& selector = sheet->GetRules().front().selector;
    EXPECT_EQ(selector.className, "button");
    ASSERT_EQ(selector.classNames.size(), 1u);
    EXPECT_EQ(selector.classNames.front(), "primary");

    UIElement element(UIElementType::Button, "action");
    element.AddClass("button");
    element.AddClass("primary");
    const auto style = sheet->Resolve(element);
    EXPECT_FLOAT_EQ(style.opacity, 0.5f);
}

TEST(NSSParserTests, ParsesTextAndLayerProperties)
{
    const auto sheet = NSSParser::Parse(R"css(
.text {
    font-weight: 700;
    font-family: Ruda;
    font-variant: small-caps;
    line-height: 20px;
    text-indent: 4px;
    text-decoration: underline;
    text-transform: uppercase;
    vertical-align: middle;
    background-attachment: fixed;
    z-index: 3;
}
)css");
    ASSERT_TRUE(sheet.has_value());
    const auto& patch = sheet->GetRules().front().patch;
    EXPECT_EQ(patch.fontWeight.value_or(0u), 700u);
    EXPECT_EQ(patch.fontFamily.value_or(""), "Ruda");
    EXPECT_EQ(patch.fontVariant.value_or(""), "small-caps");
    EXPECT_FLOAT_EQ(patch.lineHeight.value_or(0.0f), 20.0f);
    EXPECT_FLOAT_EQ(patch.textIndent.value_or(0.0f), 4.0f);
    EXPECT_EQ(patch.textDecoration.value_or(""), "underline");
    EXPECT_EQ(patch.textTransform.value_or(""), "uppercase");
    EXPECT_EQ(patch.verticalAlign.value_or(""), "middle");
    EXPECT_EQ(patch.backgroundAttachment.value_or(""), "fixed");
    EXPECT_EQ(patch.zIndex.value_or(0), 3);
}

TEST(NSSParserTests, ParsesBackgroundBorderAndFontShorthands)
{
    const auto sheet = NSSParser::Parse(R"css(
.card {
    background: #112233;
    border: 2px solid #445566;
    font: bold 18px Ruda;
}
)css");
    ASSERT_TRUE(sheet.has_value());
    const auto& patch = sheet->GetRules().front().patch;
    ASSERT_TRUE(patch.backgroundColor.has_value());
    ASSERT_TRUE(patch.borderWidth.has_value());
    ASSERT_TRUE(patch.borderColor.has_value());
    ASSERT_TRUE(patch.fontSize.has_value());
    ASSERT_TRUE(patch.fontFamily.has_value());
    EXPECT_NEAR(patch.backgroundColor->r, 0x11 / 255.0f, 0.001f);
    EXPECT_FLOAT_EQ(patch.borderWidth.value_or(0.0f), 2.0f);
    EXPECT_NEAR(patch.borderColor->r, 0x44 / 255.0f, 0.001f);
    EXPECT_EQ(patch.fontSize.value_or(0u), 18u);
    EXPECT_EQ(patch.fontFamily.value_or(""), "Ruda");
}

TEST(NSSParserTests, ParsesBorderStyleValues)
{
    const auto sheet = NSSParser::Parse(R"css(
.card {
    border-style: dashed;
    border-top-style: solid;
}
)css");
    ASSERT_TRUE(sheet.has_value());
    const auto& patch = sheet->GetRules().front().patch;
    EXPECT_EQ(patch.borderStyle.value_or(""), "solid");
}

TEST(NSSParserTests, ParsesMultiplePseudoClasses)
{
    const auto sheet = NSSParser::Parse(".button:hover:disabled { opacity: 0.5; }\n");
    ASSERT_TRUE(sheet.has_value());
    ASSERT_EQ(sheet->GetRules().size(), 1u);
    const auto& selector = sheet->GetRules().front().selector;
    const uint32_t expected =
        static_cast<uint32_t>(UIStyleState::Hovered) |
        static_cast<uint32_t>(UIStyleState::Disabled);
    EXPECT_EQ(selector.requiredStateMask, expected);
}

TEST(NSSParserTests, ParsesPerSideBorderShorthands)
{
    const auto sheet = NSSParser::Parse(R"css(
.card {
    border-top: 1px solid #112233;
    border-right: 2px dashed #445566;
    border-bottom: 3px dotted #778899;
    border-left: 4px double #AABBCC;
}
)css");
    ASSERT_TRUE(sheet.has_value());
    const auto& patch = sheet->GetRules().front().patch;
    EXPECT_FLOAT_EQ(patch.borderTopWidth.value_or(0.0f), 1.0f);
    EXPECT_FLOAT_EQ(patch.borderRightWidth.value_or(0.0f), 2.0f);
    EXPECT_FLOAT_EQ(patch.borderBottomWidth.value_or(0.0f), 3.0f);
    EXPECT_FLOAT_EQ(patch.borderLeftWidth.value_or(0.0f), 4.0f);
    EXPECT_NEAR(patch.borderTopColor->r, 0x11 / 255.0f, 0.001f);
    EXPECT_NEAR(patch.borderLeftColor->b, 0xCC / 255.0f, 0.001f);
}

TEST(NSSParserTests, ParsesListFilterClipAndStrokeProperties)
{
    const auto sheet = NSSParser::Parse(R"css(
.vector {
    list-style: square inside;
    list-style-image: url("marker.png");
    list-style-position: inside;
    list-style-type: square;
    filter: blur(2px);
    clip: rect(0, 10px, 10px, 0);
    stroke-dasharray: 2 4;
    stroke-dashoffset: 3px;
    stroke-width: 2px;
}
)css");
    ASSERT_TRUE(sheet.has_value());
    const auto& patch = sheet->GetRules().front().patch;
    EXPECT_EQ(patch.listStyle.value_or(""), "square inside");
    EXPECT_EQ(patch.listStyleImage.value_or(""), "url(\"marker.png\")");
    EXPECT_EQ(patch.listStylePosition.value_or(""), "inside");
    EXPECT_EQ(patch.listStyleType.value_or(""), "square");
    EXPECT_EQ(patch.filter.value_or(""), "blur(2px)");
    EXPECT_EQ(patch.clip.value_or(""), "rect(0, 10px, 10px, 0)");
    EXPECT_EQ(patch.strokeDasharray.value_or(""), "2 4");
    EXPECT_FLOAT_EQ(patch.strokeDashoffset.value_or(0.0f), 3.0f);
    EXPECT_FLOAT_EQ(patch.strokeWidth.value_or(0.0f), 2.0f);
}

TEST(NSSParserTests, ParsesClearFloatPageBreakAndSize)
{
    const auto sheet = NSSParser::Parse(R"css(
.shape {
    clear: both;
    float: left;
    page-break-after: always;
    page-break-before: avoid;
    size: auto;
}
)css");
    ASSERT_TRUE(sheet.has_value());
    const auto& patch = sheet->GetRules().front().patch;
    EXPECT_EQ(patch.clear.value_or(""), "both");
    EXPECT_EQ(patch.floatMode.value_or(""), "left");
    EXPECT_EQ(patch.pageBreakAfter.value_or(""), "always");
    EXPECT_EQ(patch.pageBreakBefore.value_or(""), "avoid");
    EXPECT_EQ(patch.size.value_or(""), "auto");
}

TEST(NSSParserTests, CanonicalWriterRoundTripsParsedRules)
{
    const auto canonical = UIStyleSheet::CanonicalizeSource(R"css(
.card {
    margin: 4px 8px;
    border-color: #112233 #445566;
    opacity: 0.5;
}
)css");
    ASSERT_TRUE(canonical.has_value());
    EXPECT_NE(canonical->find(".card"), std::string::npos);
    EXPECT_NE(canonical->find("margin-top"), std::string::npos);
    EXPECT_NE(canonical->find("border-top-color"), std::string::npos);
    const auto reparsed = NSSParser::Parse(*canonical);
    ASSERT_TRUE(reparsed.has_value());
    ASSERT_EQ(reparsed->GetRules().size(), 1u);
    const auto& patch = reparsed->GetRules().front().patch;
    EXPECT_FLOAT_EQ(patch.opacity.value_or(0.0f), 0.5f);
    EXPECT_FLOAT_EQ(patch.marginTop.value_or(0.0f), 4.0f);
    EXPECT_FLOAT_EQ(patch.marginRight.value_or(0.0f), 8.0f);
}

TEST(StyleTests, ComplexSelectorsMatchCompoundsAndCombinators)
{
    const auto sheet = NSSParser::Parse(
        "Panel.window .row > Text.label:hover { background-color: #ff0000; }\n");
    ASSERT_TRUE(sheet.has_value());
    ASSERT_EQ(sheet->GetRules().size(), 1u);

    const auto& selector = sheet->GetRules().front().selector;
    ASSERT_EQ(selector.parts.size(), 3u);
    ASSERT_EQ(selector.combinators.size(), 2u);
    EXPECT_EQ(selector.combinators[0], UIStyleCombinator::Descendant);
    EXPECT_EQ(selector.combinators[1], UIStyleCombinator::Child);

    UIElement root(UIElementType::Panel, "root");
    root.AddClass("window");
    auto row = std::make_unique<UIElement>(UIElementType::Panel, "row");
    row->AddClass("row");
    auto text = std::make_unique<UIElement>(UIElementType::Text, "text");
    text->AddClass("label");
    text->SetHovered(true);
    auto* textRaw = text.get();
    row->AddChild(std::move(text));
    root.AddChild(std::move(row));

    sheet->Apply(root);
    EXPECT_FLOAT_EQ(textRaw->GetStyle().backgroundColor.r, 1.0f);
    EXPECT_FLOAT_EQ(textRaw->GetStyle().backgroundColor.g, 0.0f);

    // The subject has to be a Text: a Panel carrying the same classes does not match.
    UIElement panel(UIElementType::Panel, "panel");
    panel.AddClass("label");
    panel.SetHovered(true);
    EXPECT_FALSE(selector.Matches(panel, panel.GetStateMask()));
}

TEST(StyleTests, WildcardRootAndNegatedPseudoStates)
{
    const auto sheet = NSSParser::Parse(R"css(
* { opacity: 0.5; }
:root.panel { opacity: 0.75; }
.button:inactive { opacity: 0.6; }
.button:enabled { opacity: 0.9; }
)css");
    ASSERT_TRUE(sheet.has_value());

    UIElement root(UIElementType::Panel, "root");
    root.AddClass("panel");
    auto button = std::make_unique<UIElement>(UIElementType::Button, "button");
    button->AddClass("button");
    auto* buttonRaw = button.get();
    root.AddChild(std::move(button));

    sheet->Apply(root);
    // `*` matches everything, but :root.panel and .button:enabled are more specific.
    EXPECT_FLOAT_EQ(root.GetStyle().opacity, 0.75f);
    EXPECT_FLOAT_EQ(buttonRaw->GetStyle().opacity, 0.9f);

    // `:enabled` is "not disabled" and `:inactive` is "not active": disabling the button flips which one wins.
    buttonRaw->SetEnabled(false);
    sheet->Apply(root);
    EXPECT_FLOAT_EQ(buttonRaw->GetStyle().opacity, 0.6f);
}

TEST(StyleTests, DisabledPseudoStateCoversTheDisabledSubtree)
{
    const auto sheet = NSSParser::Parse(".parent:disabled .child { opacity: 0.4; }\n");
    ASSERT_TRUE(sheet.has_value());

    UIElement root(UIElementType::Panel, "root");
    root.AddClass("parent");
    auto child = std::make_unique<UIElement>(UIElementType::Panel, "child");
    child->AddClass("child");
    auto* childRaw = child.get();
    root.AddChild(std::move(child));

    root.SetEnabled(false);
    // The child's own enabled flag is still true; :disabled matches it and its subtree because the parent is
    // disabled. Resolve is used so the test checks matching rather than the last applied style.
    EXPECT_FLOAT_EQ(sheet->Resolve(*childRaw).opacity, 0.4f);

    root.SetEnabled(true);
    EXPECT_FLOAT_EQ(sheet->Resolve(*childRaw).opacity, 1.0f);
}

TEST(StyleTests, StyleSheetStackCascadesBySpecificityAcrossSheets)
{
    const auto high = NSSParser::Parse("#target { opacity: 0.1; }\n");
    const auto low = NSSParser::Parse(".item { opacity: 0.9; }\n");
    const auto early = NSSParser::Parse(".item { background-color: #ff0000; }\n");
    const auto late = NSSParser::Parse(".item { background-color: #00ff00; }\n");
    ASSERT_TRUE(high.has_value());
    ASSERT_TRUE(low.has_value());
    ASSERT_TRUE(early.has_value());
    ASSERT_TRUE(late.has_value());

    UIElement element(UIElementType::Panel, "target");
    element.AddClass("item");

    std::vector<std::shared_ptr<const UIStyleSheet>> sheets;
    sheets.push_back(std::make_shared<const UIStyleSheet>(*high));
    sheets.push_back(std::make_shared<const UIStyleSheet>(*early));
    sheets.push_back(std::make_shared<const UIStyleSheet>(*low));
    sheets.push_back(std::make_shared<const UIStyleSheet>(*late));
    ApplyStyleSheets(element, sheets);

    // The id rule in the first sheet beats the lower-specificity class rules in later sheets.
    EXPECT_FLOAT_EQ(element.GetStyle().opacity, 0.1f);
    // Equal specificity falls back to the later sheet.
    EXPECT_FLOAT_EQ(element.GetStyle().backgroundColor.g, 1.0f);
}

TEST(NSSParserTests, CanonicalWriterKeepsComplexSelectors)
{
    const auto canonical = UIStyleSheet::CanonicalizeSource(
        "Panel.root > .item:hover { opacity: 0.5; }\n");
    ASSERT_TRUE(canonical.has_value());
    EXPECT_NE(canonical->find("Panel.root > .item:hover"), std::string::npos);
    const auto reparsed = NSSParser::Parse(*canonical);
    ASSERT_TRUE(reparsed.has_value());
    ASSERT_EQ(reparsed->GetRules().front().selector.parts.size(), 2u);
}

TEST(UIStyleSheetTests, RemovingARuleRevertsToTheAuthoredStyle)
{
    UIElement element(UIElementType::Panel, "card");
    element.AddClass("card");
    UIStyle authored;
    authored.backgroundColor = { 1.0f, 0.0f, 0.0f, 1.0f };
    element.SetStyle(authored);

    const auto blue = NSSParser::Parse(".card { background-color: #0000ff; }\n");
    ASSERT_TRUE(blue.has_value());
    blue->Apply(element);
    EXPECT_FLOAT_EQ(element.GetStyle().backgroundColor.b, 1.0f);

    // A sheet without the rule must expose the authored red again instead of leaving the last resolved blue.
    const auto withoutRule = NSSParser::Parse(".other { opacity: 0.5; }\n");
    ASSERT_TRUE(withoutRule.has_value());
    withoutRule->Apply(element);
    EXPECT_FLOAT_EQ(element.GetStyle().backgroundColor.r, 1.0f);
    EXPECT_FLOAT_EQ(element.GetStyle().backgroundColor.b, 0.0f);
}

TEST(UIStyleSheetTests, InheritedTextPropertiesFollowTheParentAndAuthoredValuesWin)
{
    UIElement root(UIElementType::Panel, "root");
    root.AddClass("theme");
    auto childA = std::make_unique<UIElement>(UIElementType::Text, "a");
    auto childB = std::make_unique<UIElement>(UIElementType::Text, "b");
    auto* a = childA.get();
    auto* b = childB.get();
    root.AddChild(std::move(childA));
    root.AddChild(std::move(childB));

    UIStyle rootStyle;
    rootStyle.textAlign = UITextAlign::Center;
    rootStyle.fontStyle = UIFontStyle::Bold;
    rootStyle.whiteSpace = UITextWhiteSpace::NoWrap;
    rootStyle.letterSpacing = 2.0f;
    root.SetStyle(rootStyle);

    const auto sheet = NSSParser::Parse(".nothing { opacity: 1; }\n");
    ASSERT_TRUE(sheet.has_value());
    sheet->Apply(root);
    EXPECT_EQ(a->GetStyle().textAlign, UITextAlign::Center);
    EXPECT_EQ(b->GetStyle().textAlign, UITextAlign::Center);
    EXPECT_EQ(a->GetStyle().fontStyle, UIFontStyle::Bold);
    EXPECT_EQ(a->GetStyle().whiteSpace, UITextWhiteSpace::NoWrap);
    EXPECT_FLOAT_EQ(a->GetStyle().letterSpacing, 2.0f);

    // An authored value on one child wins, and an ancestor change still reaches the other child.
    UIStyle right;
    right.textAlign = UITextAlign::Right;
    a->SetStyle(right);
    rootStyle.textAlign = UITextAlign::Right;
    root.SetStyle(rootStyle);
    sheet->Apply(root);
    EXPECT_EQ(a->GetStyle().textAlign, UITextAlign::Right);
    EXPECT_EQ(b->GetStyle().textAlign, UITextAlign::Right);
}

TEST(UIStyleSheetTests, RemovingALayoutRuleRevertsToTheAuthoredLayout)
{
    UIElement element(UIElementType::Panel, "box");
    element.AddClass("box");
    UILayoutParams authored;
    authored.size = { 100.0f, 100.0f };
    element.SetLayout(authored);

    const auto narrow = NSSParser::Parse(".box { width: 40; height: 40; }\n");
    ASSERT_TRUE(narrow.has_value());
    narrow->Apply(element);
    EXPECT_FLOAT_EQ(element.GetLayout().size.x, 40.0f);
    EXPECT_FLOAT_EQ(element.GetLayout().size.y, 40.0f);

    const auto withoutRule = NSSParser::Parse(".other { opacity: 0.5; }\n");
    ASSERT_TRUE(withoutRule.has_value());
    withoutRule->Apply(element);
    EXPECT_FLOAT_EQ(element.GetLayout().size.x, 100.0f);
    EXPECT_FLOAT_EQ(element.GetLayout().size.y, 100.0f);
}
}
