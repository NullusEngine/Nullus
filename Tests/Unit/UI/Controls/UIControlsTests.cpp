#include "UI/Controls/Dropdown.h"
#include "UI/Controls/Box.h"
#include "UI/Controls/EditorFields.h"
#include "UI/Controls/ListView.h"
#include "UI/Controls/MultiColumnTreeView.h"
#include "UI/Controls/NodeCanvas.h"
#include "UI/Controls/NodeCanvasElement.h"
#include "UI/Controls/RadioButton.h"
#include "UI/Controls/StyleFields.h"
#include "UI/Controls/ToolbarBreadcrumbs.h"
#include "UI/Controls/ToolbarSpacer.h"
#include "UI/Controls/ListViewElement.h"
#include "UI/Controls/NumericFields.h"
#include "UI/Controls/TagLayerFields.h"
#include "UI/Controls/ValueFields.h"
#include "UI/Controls/ColorField.h"
#include "UI/Controls/EnumField.h"
#include "UI/Controls/GroupBox.h"
#include "UI/Controls/ObjectField.h"
#include "UI/Controls/HelpBox.h"
#include "UI/Controls/TextArea.h"
#include "UI/Controls/ToolbarButton.h"
#include "UI/Controls/ToolbarMenu.h"
#include "UI/Controls/ToolbarSearchField.h"
#include "UI/Controls/ToolbarToggle.h"
#include "UI/Controls/Shape.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/PropertyField.h"
#include "UI/Controls/ScrollView.h"
#include "UI/Controls/Slider.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Toggle.h"
#include "UI/Documents/UIElementFactory.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Events/UIInputRouter.h"

#include <gtest/gtest.h>

#include <cmath>

// The four controls the spec names that the tree only had as pieces.
//
// Each of these wraps behaviour that already existed -- Button's gesture machine, UIElement's dropdown state,
// UIScrollRegion's builder, TextBuilder's spec -- and adds the part a host needs across a frame: what a press
// meant, what the offset is, whether the value moved. The tests are about that layer, not the layers underneath,
// except where the two have to agree.

namespace NLS::UI
{
namespace
{
    ToggleOptions MakeToggle(const bool isOn, const bool disabled = false)
    {
        ToggleOptions options;
        options.isOn = isOn;
        options.control.disabled = disabled;
        return options;
    }
}

TEST(ToggleTests, SynchronisingTakesTheHostsValue)
{
    Toggle toggle;
    toggle.Synchronize(MakeToggle(true));
    EXPECT_TRUE(toggle.IsOn());

    toggle.Synchronize(MakeToggle(false));
    EXPECT_FALSE(toggle.IsOn());
}

TEST(ToggleTests, ACompletedPressFlipsTheValue)
{
    Toggle toggle;
    toggle.Synchronize(MakeToggle(false));

    toggle.OnPointerDown();
    toggle.OnPointerMove(true);
    const auto result = toggle.OnPointerUp(true);

    EXPECT_TRUE(result.completed);
    EXPECT_TRUE(result.changed);
    EXPECT_TRUE(toggle.IsOn());
}

TEST(ToggleTests, AReleaseOutsideDoesNotFlip)
{
    // The press was cancelled by sliding off and releasing there. Flipping would mean a user who changed their
    // mind still changed the value.
    Toggle toggle;
    toggle.Synchronize(MakeToggle(false));

    toggle.OnPointerDown();
    toggle.OnPointerMove(false);
    const auto result = toggle.OnPointerUp(false);

    EXPECT_FALSE(result.completed);
    EXPECT_FALSE(result.changed);
    EXPECT_FALSE(toggle.IsOn());
}

TEST(ToggleTests, APressThatSlidesOffAndComesBackStillFlips)
{
    // Standard button behaviour: leaving the control stops it looking pressed but does not cancel, so returning
    // and releasing there works.
    Toggle toggle;
    toggle.Synchronize(MakeToggle(false));

    toggle.OnPointerDown();
    toggle.OnPointerMove(false);
    toggle.OnPointerMove(true);
    const auto result = toggle.OnPointerUp(true);

    EXPECT_TRUE(result.completed);
    EXPECT_TRUE(toggle.IsOn());
}

TEST(ToggleTests, AKeyboardActivationFlips)
{
    Toggle toggle;
    toggle.Synchronize(MakeToggle(false));

    const auto result = toggle.Activate();
    EXPECT_TRUE(result.completed);
    EXPECT_TRUE(toggle.IsOn());

    // Twice returns it, which is what a toggle is asked to do from a keyboard.
    toggle.Activate();
    EXPECT_FALSE(toggle.IsOn());
}

TEST(ToggleTests, ADisabledToggleFlipsNothing)
{
    // A disabled control that flipped would let a host publish a value the user cannot have set.
    Toggle toggle;
    toggle.Synchronize(MakeToggle(false, true));

    EXPECT_FALSE(toggle.Activate().changed);
    EXPECT_FALSE(toggle.IsOn());
}

TEST(ToggleTests, ACancelledGestureFlipsNothing)
{
    Toggle toggle;
    toggle.Synchronize(MakeToggle(false));

    toggle.OnPointerDown();
    toggle.OnPointerCancel();
    EXPECT_FALSE(toggle.IsOn());
}

TEST(InspectorInputTests, NestedSliderIgnoresHoverAndCapturesOnlyTheDrag)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = {420, 200};
    root.SetLayout(layout);
    auto group = std::make_unique<UIElement>(UIElementType::Panel, "row");
    layout.size = {220, 120};
    layout.offsetMin = {150, 40};
    group->SetLayout(layout);
    auto field = std::make_unique<Slider>("range");
    layout.size = {114, 18};
    layout.offsetMin = {20, 20};
    field->SetLayout(layout);
    SliderOptions options;
    options.range = {0, 100, 1};
    options.value = 10;
    field->Synchronize(options);
    int writes = 0;
    field->AddEventListener(UIEventType::ValueChanged, [&](UIEvent&)
                            { ++writes; });
    auto& slider = static_cast<Slider&>(group->AddChild(std::move(field)));
    root.AddChild(std::move(group));
    root.LayoutWith({420, 200});
    UIInputRouter router;
    router.SetRoot(&root);
    const Maths::Vector2 centre{227, 69};
    ASSERT_EQ(root.HitTest(centre), &slider);
    router.DispatchPointer(UIEventType::PointerMove, centre);
    EXPECT_EQ(slider.GetValue(), 10);
    EXPECT_EQ(writes, 0);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, centre));
    EXPECT_TRUE(router.HasPointerCapture());
    EXPECT_EQ(slider.GetValue(), 50);
    router.DispatchPointer(UIEventType::PointerMove, {390, 100});
    EXPECT_EQ(slider.GetValue(), 100);
    router.DispatchPointer(UIEventType::PointerUp, {390, 100});
    EXPECT_FALSE(slider.IsDragging());
    EXPECT_FALSE(router.HasPointerCapture());
    router.DispatchPointer(UIEventType::PointerMove, centre);
    EXPECT_EQ(writes, 2);
    EXPECT_EQ(slider.GetValue(), 100);
}

TEST(InspectorInputTests, NestedTextFieldPlacesTheCaretAtTheClickedEdge)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = {420, 200};
    root.SetLayout(layout);
    auto row = std::make_unique<PropertyField>("row");
    layout.size = {180, 18};
    layout.offsetMin = {190, 40};
    row->SetLayout(layout);
    row->SetLabel("X");
    auto input = std::make_unique<TextField>("value");
    input->Synchronize("12345", {});
    auto* field = input.get();
    row->SetValueEditor(std::move(input));
    root.AddChild(std::move(row));
    root.LayoutWith({420, 200});
    UIInputRouter router;
    router.SetRoot(&root);
    ASSERT_EQ(root.HitTest({212, 49}), field);
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, {212, 49}));
    EXPECT_EQ(field->GetCaretByte(), 0u);
    router.DispatchPointer(UIEventType::PointerMove, {355, 49});
    router.DispatchPointer(UIEventType::PointerUp, {355, 49});
    EXPECT_EQ(field->GetCaretByte(), 5u);
    EXPECT_EQ(field->GetSelectionAnchorByte(), 0u);
}

TEST(DropdownTests, AClippedFieldScrollsItsVisibleRowsAndDismissesOnEscape)
{
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = {220, 140};
    layout.clipChildren = true;
    root.SetLayout(layout);
    auto control = std::make_unique<Dropdown>("choices");
    layout.size = {80, 18};
    layout.offsetMin = {135, 10};
    control->SetLayout(layout);
    DropdownOptions options;
    options.items = {"First", "Second", "Third", "Fourth"};
    options.visibleRowCount = 2;
    options.selected = 0;
    (void)control->Synchronize(options);
    auto& field = static_cast<Dropdown&>(root.AddChild(std::move(control)));
    root.LayoutWith({220, 140});
    UIInputRouter input;
    input.SetRoot(&root);
    const auto click = [&](Maths::Vector2 point)
    {
        ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, point));
        ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerUp, point));
    };
    click({150, 18});
    ASSERT_TRUE(field.IsOpen());
    const Maths::Vector2 secondRow{150, 66};
    ASSERT_EQ(field.HitTestSurfaceRow(secondRow), 1);
    ASSERT_TRUE(input.DispatchScroll(secondRow, 1));
    ASSERT_EQ(field.HitTestSurfaceRow(secondRow), 2);
    click(secondRow);
    EXPECT_EQ(field.GetSelectedText(), "Third");
    EXPECT_FALSE(field.IsOpen());
    click({150, 18});
    ASSERT_TRUE(field.IsOpen());
    EXPECT_EQ(field.HitTestSurfaceRow(secondRow), 2);
    EXPECT_TRUE(input.DispatchKey(UIEventType::KeyDown, 27));
    EXPECT_FALSE(field.IsOpen());
    EXPECT_EQ(field.GetSelectedText(), "Third");
}

TEST(DropdownTests, TheHoverRowIsHighlightedAndTheChosenRowCarriesOnlyACheck)
{
    // The menu skin highlights the hovered row and marks the chosen row with a checkmark
    // only. Painting the chosen row's background instead would leave a coloured row in a list
    // nobody is pointing at, and a check drawn from a font glyph depends on the atlas carrying
    // a tick at all.
    UIElement root(UIElementType::Panel, "root");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = {220, 140};
    root.SetLayout(layout);
    auto control = std::make_unique<Dropdown>("choices");
    layout.size = {80, 18};
    layout.offsetMin = {135, 10};
    control->SetLayout(layout);
    DropdownOptions options;
    options.items = {"First", "Second", "Third"};
    options.selected = 0;
    (void)control->Synchronize(options);
    auto& field = static_cast<Dropdown&>(root.AddChild(std::move(control)));
    root.LayoutWith({220, 140});

    UIInputRouter input;
    input.SetRoot(&root);
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, {150, 18}));
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerUp, {150, 18}));
    ASSERT_TRUE(field.IsOpen());
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerMove, {150, 66}));

    UIDrawSnapshot snapshot;
    root.BuildDrawSnapshot(snapshot);

    const auto hasVertexColourNear = [&snapshot](const float r, const float g, const float b)
    {
        for (const auto& vertex : snapshot.vertices)
        {
            if (std::abs(vertex.color[0] - r) < 0.01f && std::abs(vertex.color[1] - g) < 0.01f &&
                std::abs(vertex.color[2] - b) < 0.01f)
                return true;
        }
        return false;
    };
    // The hovered row carries the menu highlight; the old chosen-row blue is gone.
    EXPECT_TRUE(hasVertexColourNear(0.243f, 0.373f, 0.588f));
    EXPECT_FALSE(hasVertexColourNear(0.20f, 0.31f, 0.43f));

    bool hasCheckStrokes = false;
    for (const auto& batch : snapshot.batches)
    {
        if (batch.vertexCount == 4u && snapshot.vertices[batch.firstVertex].color[0] > 0.6f)
            hasCheckStrokes = true;
    }
    EXPECT_TRUE(hasCheckStrokes);

    for (const auto& run : snapshot.textRuns)
        EXPECT_NE(run.text, "\xE2\x9C\x93");
}

TEST(DropdownTests, AnOpenListPaintsPastTheRowsItCovers)
{
    // The list is emitted by the field's own paint hook, but the rows below the field are siblings painted later in
    // document order. Nothing sorts batches by their key during the walk, so without the frame's final ordering pass
    // the later rows cover the list -- which is the visible defect this test pins: a dropdown whose options are hidden
    // behind the property rows underneath it.
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 240.0f;
    settings.height = 220.0f;
    panel.SetSettings(settings);

    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Absolute;
    rootLayout.size = {240, 220};
    root->SetLayout(rootLayout);

    auto control = std::make_unique<Dropdown>("choices");
    UILayoutParams fieldLayout;
    fieldLayout.mode = UILayoutMode::Absolute;
    fieldLayout.size = {120, 18};
    fieldLayout.offsetMin = {100, 10};
    control->SetLayout(fieldLayout);
    DropdownOptions options;
    options.items = {"First", "Second", "Third"};
    options.selected = 0;
    (void)control->Synchronize(options);
    auto& field = static_cast<Dropdown&>(root->AddChild(std::move(control)));

    // Two rows below the field, in the band the open list covers.
    for (int row = 0; row < 2; ++row)
    {
        auto block = std::make_unique<UIElement>(UIElementType::Panel, "below/" + std::to_string(row));
        UILayoutParams blockLayout;
        blockLayout.mode = UILayoutMode::Absolute;
        blockLayout.size = {220, 18};
        blockLayout.offsetMin = {10.0f, 32.0f + 18.0f * static_cast<float>(row)};
        block->SetLayout(blockLayout);
        block->SetBackgroundColor(row == 0 ? NLS::Maths::Color{0.1f, 0.9f, 0.1f, 1.0f}
                                           : NLS::Maths::Color{0.9f, 0.1f, 0.1f, 1.0f});
        root->AddChild(std::move(block));
    }
    panel.SetRoot(std::move(root));
    field.SetDropdownOpen(true);
    ASSERT_TRUE(field.IsOpen());

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    // The open list is the last thing in the stream, so every row it overlaps painted before it. Emission order alone
    // would have put it before the two blocks, because they were added after the field.
    ASSERT_FALSE(snapshot.batches.empty());
    EXPECT_GE(snapshot.batches.back().sortKey, UIDrawOverlaySortKeyBand);

    bool sawOverlay = false;
    for (const auto& batch : snapshot.batches)
    {
        const bool overlay = batch.sortKey >= UIDrawOverlaySortKeyBand;
        if (overlay)
            sawOverlay = true;
        else
            EXPECT_FALSE(sawOverlay) << "a tree batch painted after the open list";
    }
}

TEST(HelpBoxStyleTests, SeverityClassesReplaceEachOther)
{
    HelpBox box("help");
    box.SetSeverity(1u);
    EXPECT_TRUE(box.HasClass("help-box--warning"));
    EXPECT_FALSE(box.HasClass("help-box--error"));

    box.SetSeverity(2u);
    EXPECT_TRUE(box.HasClass("help-box--error"));
    EXPECT_FALSE(box.HasClass("help-box--warning"));

    box.SetSeverity(0u);
    EXPECT_TRUE(box.HasClass("help-box--info"));
    EXPECT_FALSE(box.HasClass("help-box--warning"));
    EXPECT_FALSE(box.HasClass("help-box--error"));
}

TEST(LabelPaintTests, TextIndentShiftsAndASingleLineCentresVertically)
{
    // PaintTextRun is shared by Label, RichText and tree rows. It dropped the style's text
    // indent entirely and top-aligned even a lone line in a tall row, so an indented or
    // vertically roomy label sat flush to the corner instead of where its style put it.
    Label label;
    label.SetText("Hi");
    auto style = label.GetStyle();
    style.textIndent = 6.0f;
    label.SetStyle(style);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = { 100.0f, 40.0f };
    label.SetLayout(layout);
    label.LayoutWith({ 100.0f, 40.0f });

    UIDrawSnapshot snapshot;
    label.BuildDrawSnapshot(snapshot);
    ASSERT_EQ(snapshot.textRuns.size(), 1u);
    EXPECT_NEAR(snapshot.textRuns.front().x, 6.0f, 0.01f);
    // Default font 16px -> 20px line in a 40px rect centres at y=10.
    EXPECT_NEAR(snapshot.textRuns.front().y, 10.0f, 0.01f);
}

TEST(HelpBoxIconTests, SeverityDrivesTheBadgeAndItsGlyph)
{
    // The help box carries a severity icon left of the message: a blue disc with an "i", a
    // yellow triangle with a "!", a red disc with a cross. The painted badge colour follows the
    // severity, sampled from the console icon textures.
    HelpBox box("help");
    box.SetMessage("Something happened");
    box.SetLayout(UI::UILayoutParams{});
    {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = { 240.0f, 32.0f };
        box.SetLayout(layout);
    }
    box.LayoutWith({ 240.0f, 32.0f });

    const auto paintsColor = [&box](const float r, const float g, const float b)
    {
        UIDrawSnapshot snapshot;
        box.BuildDrawSnapshot(snapshot);
        for (const auto& vertex : snapshot.vertices)
        {
            if (std::abs(vertex.color[0] - r) < 0.03f && std::abs(vertex.color[1] - g) < 0.03f &&
                std::abs(vertex.color[2] - b) < 0.03f)
                return true;
        }
        return false;
    };

    EXPECT_TRUE(paintsColor(0.36f, 0.62f, 0.90f));
    EXPECT_TRUE(paintsColor(1.0f, 1.0f, 1.0f));

    box.SetSeverity(1u);
    EXPECT_TRUE(paintsColor(1.0f, 0.75f, 0.0f));

    box.SetSeverity(2u);
    EXPECT_TRUE(paintsColor(0.97f, 0.07f, 0.07f));
}

TEST(GroupBoxTests, TitleAndContentAreKeptSeparate)
{
    auto element = CreateElementByName("GroupBox", "settings");
    ASSERT_NE(element, nullptr);
    auto* box = dynamic_cast<GroupBox*>(element.get());
    ASSERT_NE(box, nullptr);

    box->SetTitle("Settings");
    auto* title = box->FindByName("group-box-title");
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->GetText(), "Settings");

    auto content = std::make_unique<UIElement>(UIElementType::Panel, "inner");
    box->AddContent(std::move(content));
    ASSERT_NE(box->GetContent(), nullptr);
    EXPECT_EQ(box->GetContent()->GetChildren().size(), 1u);
}

TEST(TextAreaTests, HeightFollowsNewlinesAndSynchronizeStaysMultiLine)
{
    TextArea area("notes");
    area.Synchronize("one\ntwo\nthree", TextFieldOptions{});

    EXPECT_EQ(area.GetOptions().commitMode, ETextFieldCommitMode::MultiLine);
    EXPECT_FALSE(area.GetOptions().tabMovesFocus);

    // Three explicit lines at the default 16px font (20px line height).
    const auto size = area.Measure({ 400.0f, 400.0f });
    EXPECT_NEAR(size.y, 60.0f, 0.1f);

    TextArea empty("empty");
    EXPECT_NEAR(empty.Measure({ 400.0f, 400.0f }).y, 20.0f, 0.1f);
}

TEST(ToolbarButtonTests, IconIsCentredWhenTheButtonHasNoText)
{
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 40.0f;
    settings.height = 24.0f;
    panel.SetSettings(settings);
    auto button = std::make_unique<ToolbarButton>("tool");
    button->SetIcon(7u, 1u, { 16.0f, 16.0f });
    panel.SetRoot(std::move(button));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    bool found = false;
    for (const auto& batch : snapshot.batches)
    {
        if (batch.textureId != 7u)
            continue;
        found = true;
        float minX = snapshot.vertices[batch.firstVertex].position[0];
        float maxX = minX;
        float minY = snapshot.vertices[batch.firstVertex].position[1];
        float maxY = minY;
        for (uint32_t index = 1u; index < batch.vertexCount; ++index)
        {
            const auto& vertex = snapshot.vertices[batch.firstVertex + index];
            minX = (std::min)(minX, vertex.position[0]);
            maxX = (std::max)(maxX, vertex.position[0]);
            minY = (std::min)(minY, vertex.position[1]);
            maxY = (std::max)(maxY, vertex.position[1]);
        }
        EXPECT_NEAR(minX, 12.0f, 0.1f);
        EXPECT_NEAR(maxX, 28.0f, 0.1f);
        EXPECT_NEAR(minY, 4.0f, 0.1f);
        EXPECT_NEAR(maxY, 20.0f, 0.1f);
    }
    EXPECT_TRUE(found);
}

TEST(ToolbarToggleTests, ToggledSurfaceUsesTheOnColour)
{
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 40.0f;
    settings.height = 24.0f;
    panel.SetSettings(settings);
    auto toggle = std::make_unique<ToolbarToggle>("tool");
    toggle->SetToggled(true);
    panel.SetRoot(std::move(toggle));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    bool foundOnSurface = false;
    for (const auto& batch : snapshot.batches)
    {
        const auto& colour = snapshot.vertices[batch.firstVertex].color;
        if (std::abs(colour[0] - 0.467f) < 0.01f && std::abs(colour[1] - 0.467f) < 0.01f)
            foundOnSurface = true;
    }
    EXPECT_TRUE(foundOnSurface);
}

TEST(ToolbarMenuTests, ClickTogglesThePopup)
{
    PopupManager manager;
    ToolbarMenu menu("menu");
    menu.SetPopupManager(manager);
    menu.SetMenuBuilder([] { return std::make_unique<UIElement>(UIElementType::Panel, "menu-content"); });

    UIEvent click;
    click.type = UIEventType::Click;
    click.target = click.currentTarget = &menu;
    menu.PerformDefaultAction(click);
    EXPECT_TRUE(menu.IsMenuOpen());

    menu.PerformDefaultAction(click);
    EXPECT_FALSE(menu.IsMenuOpen());
}

TEST(ToolbarSearchFieldTests, ClearZoneEmptiesTheBufferAndTextStartsAfterTheIcon)
{
    ToolbarSearchField field("search");
    field.Synchronize("abc", TextFieldOptions{});
    UILayoutParams layout;
    layout.size = { 240.0f, 28.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 240.0f, 28.0f });

    UIInputRouter input;
    input.SetRoot(&field);
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 231.0f, 14.0f }));
    EXPECT_TRUE(field.GetEditBuffer().empty());

    field.Synchronize("a", TextFieldOptions{});
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 10.0f, 14.0f }));
    UIDrawSnapshot snapshot;
    field.BuildDrawSnapshot(snapshot);
    EXPECT_NEAR(field.GetCaretRect().x, 22.0f, 0.1f);
}

TEST(EnumFieldTests, DropdownSelectionReportsTheNewIndex)
{
    EnumField field("enum");
    EnumFieldOptions options;
    options.items = { "Alpha", "Beta", "Gamma" };
    options.selected = 0;
    field.Synchronize(options);

    int32_t reported = -1;
    field.OnSelectionChanged = [&reported](const int32_t index) { reported = index; };

    auto* dropdown = dynamic_cast<Dropdown*>(field.GetChildren().front().get());
    ASSERT_NE(dropdown, nullptr);
    dropdown->SetDropdownSelected(1);
    UIEvent changed;
    changed.type = UIEventType::ValueChanged;
    changed.target = changed.currentTarget = dropdown;
    dropdown->InvokeEventListeners(changed, false);
    EXPECT_EQ(reported, 1);
}

TEST(EnumFieldTests, ButtonStripFlagToggleReportsTheNewCheckedState)
{
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 300.0f;
    settings.height = 22.0f;
    panel.SetSettings(settings);
    auto field = std::make_unique<EnumField>("flags");
    EnumFieldOptions options;
    options.items = { "A", "B", "C" };
    options.checkedRows = { true, false, false };
    options.multipleSelection = true;
    options.useButtons = true;
    field->Synchronize(options);

    int32_t toggledIndex = -1;
    bool toggledChecked = false;
    field->OnItemToggled = [&toggledIndex, &toggledChecked](const int32_t index, const bool checked)
    {
        toggledIndex = index;
        toggledChecked = checked;
    };
    panel.SetRoot(std::move(field));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    UIInputRouter input;
    input.SetRoot(panel.GetRoot());
    // The second strip segment's centre.
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 150.0f, 11.0f }));
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerUp, { 150.0f, 11.0f }));
    EXPECT_EQ(toggledIndex, 1);
    EXPECT_TRUE(toggledChecked);
}

// Listener refresh adopts the declaration tree's listeners onto retained elements. A composite
// field's internal listener captured the declaration field, which is destroyed at the end of
// the frame: firing it after the refresh must still report through the retained field.
TEST(EnumFieldTests, DropdownSelectionSurvivesFrameRefresh)
{
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 300.0f;
    settings.height = 22.0f;
    panel.SetSettings(settings);

    EnumFieldOptions options;
    options.items = { "Alpha", "Beta", "Gamma" };
    options.selected = 0;

    int32_t reported = -1;
    for (int frame = 0; frame < 2; ++frame)
    {
        auto field = std::make_unique<EnumField>("enum");
        field->Synchronize(options);
        field->OnSelectionChanged = [&reported](const int32_t index) { reported = index; };
        if (frame == 0)
            panel.SetRoot(std::move(field));
        else
            panel.SetRoot(std::move(field), true);
        UIDrawSnapshot snapshot;
        ASSERT_TRUE(panel.BuildFrame(snapshot));
    }

    auto* dropdown = dynamic_cast<Dropdown*>(panel.GetRoot()->GetChildren().front().get());
    ASSERT_NE(dropdown, nullptr);
    dropdown->SetDropdownSelected(2);
    UIEvent changed;
    changed.type = UIEventType::ValueChanged;
    changed.target = changed.currentTarget = dropdown;
    dropdown->InvokeEventListeners(changed, false);
    EXPECT_EQ(reported, 2);
}

TEST(EnumFieldTests, ButtonStripSelectionSurvivesFrameRefresh)
{
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 300.0f;
    settings.height = 22.0f;
    panel.SetSettings(settings);

    EnumFieldOptions options;
    options.items = { "A", "B", "C" };
    options.selected = 0;
    options.useButtons = true;

    int32_t reported = -1;
    for (int frame = 0; frame < 2; ++frame)
    {
        auto field = std::make_unique<EnumField>("flags");
        field->Synchronize(options);
        field->OnSelectionChanged = [&reported](const int32_t index) { reported = index; };
        if (frame == 0)
            panel.SetRoot(std::move(field));
        else
            panel.SetRoot(std::move(field), true);
        UIDrawSnapshot snapshot;
        ASSERT_TRUE(panel.BuildFrame(snapshot));
    }

    UIInputRouter input;
    input.SetRoot(panel.GetRoot());
    // The middle segment's centre: three segments across the 300px panel.
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 150.0f, 11.0f }));
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerUp, { 150.0f, 11.0f }));
    EXPECT_EQ(reported, 1);
}

TEST(ColorFieldTests, ChannelEditReportsTheWholeColourAndChannel)
{
    ColorField field("color");
    ColorFieldOptions options;
    options.color = { 1.0f, 0.0f, 0.0f, 1.0f };
    field.Synchronize(options);

    Maths::Color reported{};
    int32_t reportedChannel = -1;
    field.OnColorChanged = [&reported, &reportedChannel](const Maths::Color& colour, const int32_t channel)
    {
        reported = colour;
        reportedChannel = channel;
    };

    auto* editor = dynamic_cast<TextField*>(field.FindByName("color/G/editor"));
    ASSERT_NE(editor, nullptr);
    editor->SetText("0.25");
    UIEvent changed;
    changed.type = UIEventType::ValueChanged;
    changed.target = changed.currentTarget = editor;
    editor->InvokeEventListeners(changed, false);
    EXPECT_EQ(reportedChannel, 1);
    EXPECT_NEAR(reported.g, 0.25f, 0.001f);
    EXPECT_NEAR(reported.r, 1.0f, 0.001f);
}

TEST(ObjectFieldTests, DisplayAndPingButtonsRaiseTheirRequests)
{
    VisualPanel panel;
    PanelSettings settings{};
    settings.width = 200.0f;
    settings.height = 22.0f;
    panel.SetSettings(settings);
    auto field = std::make_unique<ObjectField>("obj");
    ObjectFieldOptions options;
    options.displayText = "Hero";
    options.pingEnabled = true;
    field->Synchronize(options);

    int opens = 0;
    int pings = 0;
    field->OnOpenRequested = [&opens]() { ++opens; };
    field->OnPingRequested = [&pings]() { ++pings; };
    panel.SetRoot(std::move(field));

    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    auto* root = panel.GetRoot();
    auto* display = root->FindByName("obj/display");
    auto* ping = root->FindByName("obj/ping");
    ASSERT_NE(display, nullptr);
    ASSERT_NE(ping, nullptr);
    EXPECT_EQ(display->GetText(), "Hero");

    UIInputRouter input;
    input.SetRoot(root);
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 80.0f, 11.0f }));
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerUp, { 80.0f, 11.0f }));
    EXPECT_EQ(opens, 1);

    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerDown, { 186.0f, 11.0f }));
    ASSERT_TRUE(input.DispatchPointer(UIEventType::PointerUp, { 186.0f, 11.0f }));
    EXPECT_EQ(pings, 1);
}

TEST(DropdownTests, AFieldPressTogglesTheList)
{
    // The whole point of a dropdown field: one gesture, and it means show-or-hide.
    Dropdown dropdown;
    DropdownOptions options;
    options.items = { "a", "b", "c" };
    dropdown.Synchronize(options);

    ASSERT_TRUE(dropdown.OnFieldPressed().changed);
    EXPECT_TRUE(dropdown.IsOpen());

    ASSERT_TRUE(dropdown.OnFieldPressed().changed);
    EXPECT_FALSE(dropdown.IsOpen());
}

TEST(DropdownTests, AFieldReleaseDoesNothing)
{
    // The list was toggled on press. A release that also toggled would close what the press just opened, and a
    // dropdown would never stay open.
    Dropdown dropdown;
    DropdownOptions options;
    options.items = { "a", "b" };
    dropdown.Synchronize(options);
    dropdown.OnFieldPressed();
    ASSERT_TRUE(dropdown.IsOpen());

    EXPECT_FALSE(dropdown.OnFieldReleased().changed);
    EXPECT_TRUE(dropdown.IsOpen());
}

TEST(DropdownTests, ChoosingARowMovesTheSelectionAndCloses)
{
    Dropdown dropdown;
    DropdownOptions options;
    options.items = { "a", "b", "c" };
    dropdown.Synchronize(options);

    dropdown.OnFieldPressed();
    const auto result = dropdown.ChooseRow(1);

    EXPECT_TRUE(result.changed);
    EXPECT_TRUE(result.completed);
    EXPECT_EQ(dropdown.GetSelected(), 1);
    EXPECT_FALSE(dropdown.IsOpen());
    EXPECT_EQ(dropdown.GetSelectedText(), std::string("b"));
}

TEST(DropdownTests, ChoosingTheAlreadyChosenRowClosesWithoutMovingTheSelection)
{
    // A click on the row already chosen is how the user dismisses the list. Leaving it open would look like the
    // click was ignored; reporting a selection change would make a host commit a value that did not change.
    Dropdown dropdown;
    DropdownOptions options;
    options.items = { "a", "b" };
    options.selected = 1;
    dropdown.Synchronize(options);

    dropdown.OnFieldPressed();
    const auto result = dropdown.ChooseRow(1);

    EXPECT_TRUE(result.changed);
    EXPECT_FALSE(result.completed);
    EXPECT_EQ(dropdown.GetSelected(), 1);
    EXPECT_FALSE(dropdown.IsOpen());
}

TEST(DropdownTests, AClickPastTheLastRowChoosesNothing)
{
    // The list draws padding below its content, so this is ordinary rather than rare.
    Dropdown dropdown;
    DropdownOptions options;
    options.items = { "a", "b" };
    dropdown.Synchronize(options);
    dropdown.OnFieldPressed();

    EXPECT_FALSE(dropdown.ChooseRow(5).changed);
    EXPECT_TRUE(dropdown.IsOpen());
}

TEST(DropdownTests, AnEmptyDropdownCannotBeOpened)
{
    // There would be nothing to show and the field would appear stuck open.
    Dropdown dropdown;
    dropdown.Synchronize(DropdownOptions{});
    EXPECT_FALSE(dropdown.OnFieldPressed().changed);
    EXPECT_FALSE(dropdown.IsOpen());
}

TEST(DropdownTests, NothingChosenShowsNoText)
{
    // -1 means nothing to show rather than the first option. A dropdown that displayed item zero when nothing was
    // chosen would silently claim a value the host does not hold.
    Dropdown dropdown;
    DropdownOptions options;
    options.items = { "a", "b" };
    options.selected = -1;
    dropdown.Synchronize(options);

    EXPECT_TRUE(dropdown.GetSelectedText().empty());
}

TEST(DropdownTests, ADismissedListReportsACancellation)
{
    Dropdown dropdown;
    DropdownOptions options;
    options.items = { "a", "b" };
    dropdown.Synchronize(options);
    dropdown.OnFieldPressed();
    ASSERT_TRUE(dropdown.IsOpen());

    const auto result = dropdown.Dismiss();
    EXPECT_TRUE(result.canceled);
    EXPECT_TRUE(result.changed);
    EXPECT_FALSE(dropdown.IsOpen());

    // Dismissing a list that is already closed changed nothing.
    EXPECT_FALSE(dropdown.Dismiss().changed);
}

TEST(DropdownTests, AListLongerThanItsVisibleRowsNeedsScrolling)
{
    Dropdown dropdown;
    DropdownOptions options;
    options.items = { "a", "b", "c", "d" };
    options.visibleRowCount = 3u;
    dropdown.Synchronize(options);

    EXPECT_TRUE(dropdown.NeedsScrolling());

    options.visibleRowCount = 0u;
    dropdown.Synchronize(options);
    EXPECT_FALSE(dropdown.NeedsScrolling());
}

TEST(ScrollViewTests, ContentThatFitsCanNotScroll)
{
    // The travel is the content minus the visible extent, floored at zero. A short list in a tall region scrolls
    // nowhere, and a caller uses that to know whether to draw a scrollbar at all.
    ScrollView view;
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    options.region.parentExtent = { 100.0f, 100.0f };
    options.region.fill = UIScrollFill::None;
    view.Synchronize(options);
    ASSERT_GT(view.GetViewExtent().x, 0.0f);

    view.SetContentExtent({ 100.0f, 50.0f });

    EXPECT_FALSE(view.CanScrollVertically());
    EXPECT_FALSE(view.CanScrollHorizontally());
    EXPECT_FLOAT_EQ(view.GetMaxOffset().y, 0.0f);
}

TEST(ScrollViewTests, ContentTallerThanTheRegionCanScroll)
{
    ScrollView view;
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    options.region.parentExtent = { 100.0f, 100.0f };
    options.region.fill = UIScrollFill::None;
    view.Synchronize(options);
    ASSERT_GT(view.GetViewExtent().x, 0.0f);

    view.SetContentExtent({ 100.0f, 200.0f });
    EXPECT_FLOAT_EQ(view.GetMaxOffset().y, 100.0f);
    EXPECT_TRUE(view.CanScrollVertically());
}

TEST(ScrollViewTests, TheOffsetIsClampedToWhatTheContentAllows)
{
    // A drag that leaves the content must saturate rather than produce an offset the region cannot honour.
    //
    // The region has to be built first: before it exists the travel is unknown and an offset is preserved as
    // given, which is what lets a host restore a saved position before laying out its tree.
    ScrollView view;
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    options.region.parentExtent = { 100.0f, 100.0f };
    options.region.fill = UIScrollFill::None;
    view.Synchronize(options);

    ASSERT_GT(view.GetViewExtent().x, 0.0f);

    view.SetContentExtent({ 100.0f, 300.0f });
    view.SetOffset({ 0.0f, 500.0f });
    EXPECT_FLOAT_EQ(view.GetScrollOffset().y, view.GetMaxOffset().y);

    view.SetOffset({ 0.0f, -50.0f });
    EXPECT_FLOAT_EQ(view.GetScrollOffset().y, 0.0f);
}

TEST(ScrollViewTests, AShrinkingContentPullsTheOffsetBack)
{
    // The user scrolled to the bottom of a long list, then the list got shorter. Leaving the offset where it was
    // shows empty space below the last row with no way to scroll out of it, because the view would believe it was
    // already at its maximum.
    ScrollView view;
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    options.region.parentExtent = { 100.0f, 100.0f };
    options.region.fill = UIScrollFill::None;
    view.Synchronize(options);
    ASSERT_GT(view.GetViewExtent().x, 0.0f);

    view.SetContentExtent({ 100.0f, 300.0f });
    view.SetOffset({ 0.0f, 200.0f });
    ASSERT_GT(view.GetScrollOffset().y, 0.0f);

    view.SetContentExtent({ 100.0f, 100.0f });
    EXPECT_FLOAT_EQ(view.GetScrollOffset().y, 0.0f);
}

TEST(ScrollViewTests, AWheelAtTheEndOfTheContentReportsNothing)
{
    // A wheel event that moved nothing must not make a host publish a frame, or holding the wheel down at the end
    // would publish one per frame forever.
    ScrollView view;
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    options.region.parentExtent = { 100.0f, 100.0f };
    options.region.fill = UIScrollFill::None;
    view.Synchronize(options);
    ASSERT_GT(view.GetViewExtent().x, 0.0f);

    // Content that exactly fits has no travel, so the wheel has nowhere to go.
    view.SetContentExtent({ 100.0f, 100.0f });
    EXPECT_FALSE(view.OnWheel(1.0).changed);
}

TEST(ScrollViewTests, AWheelMovesTheOffsetAndStopsAtTheEnd)
{
    ScrollView view;
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    options.region.parentExtent = { 100.0f, 100.0f };
    options.region.fill = UIScrollFill::None;
    view.Synchronize(options);
    ASSERT_GT(view.GetViewExtent().x, 0.0f);

    view.SetContentExtent({ 100.0f, 200.0f });
    ASSERT_TRUE(view.OnWheel(1.0).changed);
    EXPECT_GT(view.GetScrollOffset().y, 0.0f);

    // At the end, further scrolling reports nothing.
    view.SetOffset({ 0.0f, view.GetMaxOffset().y });
    EXPECT_FALSE(view.OnWheel(1.0).changed);
}

TEST(ScrollViewTests, SynchronisingDoesNotResetTheScrollPosition)
{
    // A host rebuilds its tree every frame. A scroll view that took fresh options as truth about the position
    // would jump back to the top on every rebuild.
    ScrollView view;
    ScrollViewOptions options;
    options.region.size = { 100.0f, 100.0f };
    options.region.parentExtent = { 100.0f, 100.0f };
    options.region.fill = UIScrollFill::None;
    view.Synchronize(options);
    ASSERT_GT(view.GetViewExtent().x, 0.0f);

    view.SetContentExtent({ 100.0f, 300.0f });
    view.SetOffset({ 0.0f, 100.0f });
    ASSERT_FLOAT_EQ(view.GetScrollOffset().y, 100.0f);

    view.Synchronize(options);
    EXPECT_FLOAT_EQ(view.GetScrollOffset().y, 100.0f);
}

TEST(LabelTests, OnlyChangedTextInvalidatesLayoutAndPaint)
{
    Label label;
    label.SetText("one");
    label.ClearDirtyFlags();
    label.SetText("one");
    EXPECT_FALSE(label.IsLayoutDirty());
    EXPECT_FALSE(label.IsPaintDirty());
    label.SetText("two");
    EXPECT_TRUE(label.IsLayoutDirty());
    EXPECT_TRUE(label.IsPaintDirty());
}

TEST(LabelTests, EmptyLabelProducesNoTextRun)
{
    Label label;
    UIDrawSnapshot snapshot;
    label.BuildDrawSnapshot(snapshot);
    EXPECT_TRUE(snapshot.textRuns.empty());
}

TEST(LabelTests, MeasuresUtf8ByCodepointAndUsesTheConfiguredFont)
{
    Label label;
    label.SetFont(42u, 20u);
    label.SetText("A\xc3\xa9");
    const auto measured = label.Measure({100.0f, 50.0f});
    EXPECT_FLOAT_EQ(measured.x, 24.0f);
    EXPECT_FLOAT_EQ(measured.y, 25.0f);
    label.SetMasked(true);
    UIDrawSnapshot snapshot;
    label.LayoutWith({100.0f, 50.0f});
    label.BuildDrawSnapshot(snapshot);
    ASSERT_EQ(snapshot.textRuns.size(), 1u);
    EXPECT_EQ(snapshot.textRuns.front().text, "**");
    EXPECT_EQ(snapshot.textRuns.front().fontAssetId, 42u);
    EXPECT_EQ(snapshot.textRuns.front().fontPixelSize, 20u);
}

TEST(LabelTests, WritingTextPreservesStyleAndIdentity)
{
    Label label("caption");
    auto style = label.GetStyle();
    style.color = {0.2f, 0.4f, 0.6f, 1.0f};
    label.SetStyle(style);
    const auto guid = label.GetNodeGuid();
    label.SetText("after");
    EXPECT_EQ(label.GetStyle().color, style.color);
    EXPECT_EQ(label.GetNodeGuid(), guid);
}

TEST(PropertyFieldTests, ValueEditorUsesTheFullRowAndTracksCaptionChanges)
{
    PropertyField field;
    field.SetValueEditor(std::make_unique<Label>("value"));
    const auto& layout = field.GetValueEditor()->GetLayout();
    EXPECT_FLOAT_EQ(layout.anchorMin.x, 0.0f);
    EXPECT_FLOAT_EQ(layout.offsetMin.x, 0.0f);
    EXPECT_FLOAT_EQ(layout.offsetMin.y, 0.0f);
    EXPECT_FLOAT_EQ(layout.anchorMax.x, 1.0f);
    EXPECT_FLOAT_EQ(layout.offsetMax.y, 0.0f);

    field.SetLabel("X");
    EXPECT_FLOAT_EQ(layout.anchorMin.x, 0.0f);
    EXPECT_FLOAT_EQ(layout.offsetMin.x, 18.0f);
    field.SetLabel("Position");
    EXPECT_FLOAT_EQ(layout.anchorMin.x, 0.45f);
    EXPECT_FLOAT_EQ(layout.offsetMin.x, 0.0f);
    field.SetLabel("");
    EXPECT_FLOAT_EQ(layout.anchorMin.x, 0.0f);
    EXPECT_FLOAT_EQ(layout.offsetMin.x, 0.0f);
}

namespace
{
    class TestListModel final : public ListModel
    {
    public:
        explicit TestListModel(const uint32_t count)
        {
            for (uint32_t index = 0; index < count; ++index)
                m_rows.push_back(ListRow{ static_cast<uint64_t>(index + 1u), "Row " + std::to_string(index), 0u, false, true, false });
        }

        [[nodiscard]] uint32_t GetRowCount() const override { return static_cast<uint32_t>(m_rows.size()); }
        void GetRow(const uint32_t index, ListRow& out) const override { out = m_rows[index]; }

    private:
        std::vector<ListRow> m_rows;
    };

    void FireValueChanged(UIElement& target)
    {
        UIEvent event;
        event.type = UIEventType::ValueChanged;
        event.target = event.currentTarget = &target;
        target.InvokeEventListeners(event, false);
    }
}

TEST(ListViewElementTests, ClickSelectsAndCtrlClickAddsWhenMultiSelectionAllows)
{
    TestListModel model(100);
    ListViewElement list("list");
    ListViewSettings settings;
    settings.width = 200.0f;
    settings.height = 110.0f;
    settings.allowMultiSelection = true;
    list.SetModel(&model);
    list.SetSettings(settings);
    list.SetLayout(UI::UILayoutParams{});
    {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = { 200.0f, 110.0f };
        list.SetLayout(layout);
    }
    list.LayoutWith({ 200.0f, 110.0f });

    // Virtualisation: five rows fit in 110px at 22px each, plus two overscan rows.
    EXPECT_EQ(list.GetBuiltRowCount(), 7u);
    EXPECT_EQ(list.GetRowCount(), 100u);

    std::vector<uint64_t> reported;
    list.OnSelectionChanged = [&reported](const std::vector<uint64_t>& selected) { reported = selected; };

    UIInputRouter router;
    router.SetRoot(&list);
    // Row 2 (index 2, id 3) centre.
    auto* pressedTarget = list.HitTest({50.0f, 55.0f});
    ASSERT_NE(pressedTarget, nullptr);
    ASSERT_NE(pressedTarget, &list);
    bool releasedOnRow = false;
    pressedTarget->AddEventListener(UIEventType::PointerUp, [&releasedOnRow](UIEvent&)
                                    { releasedOnRow = true; });
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, { 50.0f, 55.0f }));
    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerUp, { 50.0f, 55.0f }));
    EXPECT_TRUE(releasedOnRow);
    EXPECT_EQ(list.GetSelectedRows(), std::vector<uint64_t>{ 3u });
    EXPECT_EQ(reported, std::vector<uint64_t>{ 3u });

    ASSERT_TRUE(router.DispatchPointer(UIEventType::PointerDown, { 50.0f, 99.0f }, 0, {}, 0, UIInputModifierControl));
    EXPECT_EQ(list.GetSelectedRows(), (std::vector<uint64_t>{ 3u, 5u }));
}

TEST(ListViewElementTests, WheelIsReleasedAtBothEndsOfTheCollection)
{
    TestListModel model(10);
    ListViewElement list("list");
    ListViewSettings settings;
    settings.width = 200.0f;
    settings.height = 44.0f;
    settings.rowHeight = 22.0f;
    list.SetModel(&model);
    list.SetSettings(settings);
    EXPECT_FALSE(list.ApplyWheel(-1.0));
    EXPECT_TRUE(list.ApplyWheel(200.0));
    EXPECT_FLOAT_EQ(list.GetScrollOffset(), 176.0f);
    EXPECT_FALSE(list.ApplyWheel(1.0));
    EXPECT_TRUE(list.ApplyWheel(-0.5));
    EXPECT_FLOAT_EQ(list.GetScrollOffset(), 175.5f);
}

TEST(ListViewElementTests, ScrollingRebuildsTheVisibleWindow)
{
    TestListModel model(100);
    ListViewElement list("list");
    ListViewSettings settings;
    settings.width = 200.0f;
    settings.height = 110.0f;
    list.SetModel(&model);
    list.SetSettings(settings);

    list.SetScrollOffset(22.0f * 10.0f);
    // Slots 8..16: two overscan rows before the window, two after it.
    EXPECT_EQ(list.GetBuiltRowCount(), 9u);
    EXPECT_NE(list.FindByName("Row 10"), nullptr);
    EXPECT_EQ(list.FindByName("Row 0"), nullptr);
}

TEST(NumericLeafFieldTests, DoubleFieldEvaluatesClampsAndRejects)
{
    DoubleField field("value");
    DoubleFieldOptions options;
    options.value = 1.5;
    options.minimum = 0.0;
    options.maximum = 10.0;
    field.Synchronize(options);

    double reported = 0.0;
    int reports = 0;
    field.OnValueChanged = [&reported, &reports](const double value)
    {
        reported = value;
        ++reports;
    };

    field.SetText("2 * 3 + 1");
    FireValueChanged(field);
    ASSERT_EQ(reports, 1);
    EXPECT_DOUBLE_EQ(reported, 7.0);
    EXPECT_DOUBLE_EQ(field.GetNumericValue(), 7.0);

    field.SetText("99");
    FireValueChanged(field);
    ASSERT_EQ(reports, 2);
    EXPECT_DOUBLE_EQ(reported, 10.0);

    field.SetText("not a number");
    FireValueChanged(field);
    EXPECT_EQ(reports, 2);
    EXPECT_DOUBLE_EQ(field.GetNumericValue(), 10.0);
}

TEST(NumericLeafFieldTests, LongFieldKeepsInt64Precision)
{
    LongField field("value");
    LongFieldOptions options;
    options.value = 0;
    field.Synchronize(options);

    int64_t reported = 0;
    field.OnValueChanged = [&reported](const int64_t value) { reported = value; };

    field.SetText("9007199254740993");
    FireValueChanged(field);
    EXPECT_EQ(reported, int64_t{ 9007199254740993LL });
    EXPECT_EQ(field.GetNumericValue(), int64_t{ 9007199254740993LL });
}

TEST(VectorFieldTests, AxisEditReportsWholeValueAndComponent)
{
    Vector3Field field("vector");
    Vector3FieldOptions options;
    options.value = { 1.0f, 2.0f, 3.0f };
    field.Synchronize(options);

    Maths::Vector3 reported{};
    int32_t reportedComponent = -1;
    field.OnValueChanged = [&reported, &reportedComponent](const Maths::Vector3& value, const int32_t component)
    {
        reported = value;
        reportedComponent = component;
    };

    auto* editor = dynamic_cast<TextField*>(field.FindByName("vector/Y/editor"));
    ASSERT_NE(editor, nullptr);
    editor->SetText("9.5");
    FireValueChanged(*editor);

    EXPECT_EQ(reportedComponent, 1);
    EXPECT_FLOAT_EQ(reported.x, 1.0f);
    EXPECT_FLOAT_EQ(reported.y, 9.5f);
    EXPECT_FLOAT_EQ(reported.z, 3.0f);
    EXPECT_FLOAT_EQ(field.GetVectorValue().y, 9.5f);
}

TEST(RectFieldTests, WidthEditReportsWholeRect)
{
    RectField field("rect");
    RectFieldOptions options;
    options.value = { 1.0f, 2.0f, 30.0f, 40.0f };
    field.Synchronize(options);

    Maths::Rect reported{};
    int32_t reportedComponent = -1;
    field.OnValueChanged = [&reported, &reportedComponent](const Maths::Rect& value, const int32_t component)
    {
        reported = value;
        reportedComponent = component;
    };

    auto* editor = dynamic_cast<TextField*>(field.FindByName("rect/W/editor"));
    ASSERT_NE(editor, nullptr);
    editor->SetText("55");
    FireValueChanged(*editor);

    EXPECT_EQ(reportedComponent, 2);
    EXPECT_FLOAT_EQ(reported.width, 55.0f);
    EXPECT_FLOAT_EQ(reported.height, 40.0f);
}

TEST(TagLayerFieldTests, TagSelectionReportsTheTagText)
{
    TagField field("tag");
    TagFieldOptions options;
    options.items = { "Untagged", "Player", "Enemy" };
    options.value = "Player";
    field.Synchronize(options);
    EXPECT_EQ(field.GetSelectedText(), "Player");

    std::string reported;
    field.OnSelectionChanged = [&reported](const std::string& value) { reported = value; };

    field.SetDropdownSelected(2);
    FireValueChanged(field);
    EXPECT_EQ(reported, "Enemy");
    EXPECT_EQ(field.GetTagValue(), "Enemy");
}

TEST(TagLayerFieldTests, LayerMaskTogglesBitsAndShortcuts)
{
    LayerMaskField field("mask");
    LayerMaskFieldOptions options;
    options.layerNames = { "Default", "Transparent" };
    options.mask = 0u;
    field.Synchronize(options);
    EXPECT_EQ(field.GetItems().size(), 34u);

    uint32_t reportedMask = 0u;
    uint32_t reportedBit = 0u;
    field.OnMaskChanged = [&reportedMask, &reportedBit](const uint32_t mask, const uint32_t changedBit)
    {
        reportedMask = mask;
        reportedBit = changedBit;
    };

    // Layer 0 row (index 2 in the menu) toggles bit 0 on.
    field.SetDropdownSelected(2);
    FireValueChanged(field);
    EXPECT_EQ(reportedMask, 1u);
    EXPECT_EQ(reportedBit, 1u);
    EXPECT_EQ(field.GetLayerMaskValue(), 1u);

    // Everything shortcut reports the all-ones mask with no single changed bit.
    field.SetDropdownSelected(1);
    FireValueChanged(field);
    EXPECT_EQ(reportedMask, 0xFFFFFFFFu);
    EXPECT_EQ(reportedBit, 0u);
}

TEST(QuickFieldTests, RadioButtonForcesRadioMarkAndSpacerMeasures)
{
    RadioButton radio("choice");
    ToggleOptions options;
    options.isOn = true;
    radio.Synchronize(options);
    EXPECT_EQ(radio.GetOptions().markShape, EToggleMark::Radio);
    EXPECT_TRUE(radio.IsOn());

    ToolbarSpacer spacer("gap");
    EXPECT_FLOAT_EQ(spacer.Measure({ 100.0f, 24.0f }).x, 8.0f);
    spacer.SetSpacerWidth(24.0f);
    EXPECT_FLOAT_EQ(spacer.GetSpacerWidth(), 24.0f);

    Box box("panel");
    EXPECT_EQ(box.GetElementType(), UIElementType::Box);
}

TEST(QuickFieldTests, CursorAndFontFieldsReportSelection)
{
    CursorField cursor("cursor");
    CursorFieldOptions cursorOptions;
    cursorOptions.value = 2;
    cursor.Synchronize(cursorOptions);
    EXPECT_EQ(cursor.GetSelectedText(), "Pointer");

    int32_t reportedCursor = -1;
    cursor.OnSelectionChanged = [&reportedCursor](const int32_t value) { reportedCursor = value; };
    cursor.SetDropdownSelected(3);
    FireValueChanged(cursor);
    EXPECT_EQ(reportedCursor, 3);
    EXPECT_EQ(cursor.GetCursorValue(), 3);

    FontField font("font");
    FontFieldOptions fontOptions;
    fontOptions.items = { "Arial", "Times" };
    fontOptions.value = "Times";
    font.Synchronize(fontOptions);
    EXPECT_EQ(font.GetSelectedText(), "Times");

    std::string reportedFont;
    font.OnSelectionChanged = [&reportedFont](const std::string& value) { reportedFont = value; };
    font.SetDropdownSelected(0);
    FireValueChanged(font);
    EXPECT_EQ(reportedFont, "Arial");
}

TEST(CompositeEditorFieldTests, RatioLockRescalesTheOtherSide)
{
    RatioField field("ratio");
    RatioFieldOptions options;
    options.width = 4;
    options.height = 3;
    options.locked = true;
    field.Synchronize(options);

    int32_t reportedWidth = 0;
    int32_t reportedHeight = 0;
    bool reportedLocked = false;
    field.OnValueChanged = [&reportedWidth, &reportedHeight, &reportedLocked](const int32_t w, const int32_t h, const bool locked)
    {
        reportedWidth = w;
        reportedHeight = h;
        reportedLocked = locked;
    };

    auto* width = dynamic_cast<IntegerField*>(field.FindByName("ratio/width"));
    ASSERT_NE(width, nullptr);
    width->SetText("8");
    FireValueChanged(*width);
    EXPECT_EQ(reportedWidth, 8);
    EXPECT_EQ(reportedHeight, 6);
    EXPECT_TRUE(reportedLocked);
}

TEST(CompositeEditorFieldTests, FontDefinitionReportsFontAndSize)
{
    FontDefinitionField field("fontdef");
    FontDefinitionFieldOptions options;
    options.fonts = { "Arial", "Times" };
    options.value = { "Times", 14.0f };
    field.Synchronize(options);

    FontDefinitionValue reported{};
    field.OnValueChanged = [&reported](const FontDefinitionValue& value) { reported = value; };

    auto* size = dynamic_cast<FloatField*>(field.FindByName("fontdef/size"));
    ASSERT_NE(size, nullptr);
    size->SetText("20");
    FireValueChanged(*size);
    EXPECT_EQ(reported.font, "Times");
    EXPECT_FLOAT_EQ(reported.size, 20.0f);
}

TEST(CompositeEditorFieldTests, BackgroundModeChangeReportsOptions)
{
    BackgroundField field("background");
    BackgroundFieldOptions options;
    options.mode = 1;
    options.color = { 1.0f, 0.0f, 0.0f, 1.0f };
    field.Synchronize(options);

    BackgroundFieldOptions reported;
    field.OnBackgroundChanged = [&reported](const BackgroundFieldOptions& next) { reported = next; };

    auto* mode = dynamic_cast<Dropdown*>(field.FindByName("background/mode"));
    ASSERT_NE(mode, nullptr);
    mode->SetDropdownSelected(2);
    FireValueChanged(*mode);
    EXPECT_EQ(reported.mode, 2);
}

TEST(BreadcrumbsTests, SegmentsReportTheirIndexAndPopWorks)
{
    ToolbarBreadcrumbs crumbs("crumbs");
    int clicks = 0;
    int32_t clickedIndex = -1;
    crumbs.PushItem("Root", [&clicks, &clickedIndex] { ++clicks; clickedIndex = 0; });
    crumbs.PushItem("Middle", [&clicks, &clickedIndex] { ++clicks; clickedIndex = 1; });
    EXPECT_EQ(crumbs.GetItemCount(), 2u);

    auto* segment = crumbs.FindByName("crumbs/segment/1");
    ASSERT_NE(segment, nullptr);
    UIEvent click;
    click.type = UIEventType::Click;
    click.target = click.currentTarget = segment;
    segment->InvokeEventListeners(click, false);
    EXPECT_EQ(clicks, 1);
    EXPECT_EQ(clickedIndex, 1);

    crumbs.PopItem();
    EXPECT_EQ(crumbs.GetItemCount(), 1u);
}

TEST(StyleFieldTests, AngleUnitConvertsDisplayValue)
{
    AngleField field("angle");
    AngleFieldOptions options;
    options.degrees = 180.0f;
    field.Synchronize(options);

    auto* unit = dynamic_cast<Dropdown*>(field.FindByName("angle/unit"));
    ASSERT_NE(unit, nullptr);
    unit->SetDropdownSelected(1);
    {
        UIEvent event;
        event.type = UIEventType::ValueChanged;
        event.target = unit;
        event.currentTarget = &field;
        field.InvokeEventListeners(event, false);
    }

    auto* value = dynamic_cast<FloatField*>(field.FindByName("angle/value"));
    ASSERT_NE(value, nullptr);
    EXPECT_NEAR(value->GetNumericValue(), 3.1415927f, 1e-4f);
}

TEST(StyleFieldTests, ScaleEditReportsWholeVector)
{
    ScaleField field("scale");
    ScaleFieldOptions options;
    options.value = { 1.0f, 1.0f, 1.0f };
    field.Synchronize(options);

    Maths::Vector3 reported{};
    field.OnValueChanged = [&reported](const Maths::Vector3& value) { reported = value; };

    auto* editor = dynamic_cast<TextField*>(field.FindByName("scale/value/X/editor"));
    ASSERT_NE(editor, nullptr);
    editor->SetText("2.5");
    FireValueChanged(*editor);
    {
        UIEvent event;
        event.type = UIEventType::ValueChanged;
        event.target = editor;
        event.currentTarget = &field;
        field.InvokeEventListeners(event, false);
    }
    EXPECT_FLOAT_EQ(reported.x, 2.5f);
    EXPECT_FLOAT_EQ(reported.y, 1.0f);
}

TEST(NodeCanvasElementTests, GraphSyncsSelectionAndBuildsFrame)
{
    NodeCanvasElement canvas("graph");
    NodeCanvasNode first;
    first.id = "a";
    first.title = "First";
    first.position = { 10.0f, 10.0f };
    NodeCanvasNode second;
    second.id = "b";
    second.title = "Second";
    second.position = { 220.0f, 10.0f };
    canvas.SetGraph({ first, second }, {});
    EXPECT_EQ(canvas.GetNodes().size(), 2u);

    canvas.SetLayout(UI::UILayoutParams{});
    {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = { 400.0f, 300.0f };
        canvas.SetLayout(layout);
    }
    canvas.LayoutWith({ 400.0f, 300.0f });
    EXPECT_FALSE(canvas.GetChildren().empty());

    canvas.SetSelectedNode("b");
    EXPECT_EQ(canvas.GetSelectedNode(), "b");
}

namespace
{
    class TestMultiColumnModel final : public TreeModel
    {
    public:
        [[nodiscard]] uint32_t GetRootCount() const override { return 2u; }
        void GetRoot(const uint32_t index, TreeModelNode& out) const override
        {
            out = index == 0u ? TreeModelNode{ 1u, "Parent", 0u, true, true, false }
                              : TreeModelNode{ 2u, "Leaf", 0u, false, true, false };
        }
        [[nodiscard]] uint32_t GetChildCount(const uint64_t parentId) const override
        {
            return parentId == 1u ? 1u : 0u;
        }
        void GetChild(const uint64_t, const uint32_t, TreeModelNode& out) const override
        {
            out = TreeModelNode{ 3u, "Child", 0u, false, true, false };
        }
    };
}

TEST(MultiColumnTreeViewTests, HeaderAndColumnCellsBuildFromVisibleRows)
{
    TestMultiColumnModel model;
    MultiColumnTreeViewElement tree("multi");
    TreeViewSettings settings;
    settings.width = 300.0f;
    settings.height = 176.0f;
    tree.SetModel(&model);
    tree.SetSettings(settings);
    tree.SetColumns({ { "Name", 2.0f }, { "Size", 1.0f } });
    tree.SetCellTextProvider(
        [](const uint32_t, const uint32_t column) { return "cell-" + std::to_string(column); });
    (void)tree.Expand(1u);

    tree.SetLayout(UI::UILayoutParams{});
    {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.size = { 300.0f, 200.0f };
        tree.SetLayout(layout);
    }
    tree.LayoutWith({ 300.0f, 200.0f });

    EXPECT_NE(tree.FindByName("multi/header/1"), nullptr);
    bool sawCell = false;
    const std::function<void(const UI::UIElement&)> walk = [&](const UI::UIElement& element)
    {
        if (const auto* label = dynamic_cast<const UI::Label*>(&element))
        {
            if (label->GetText() == "cell-1")
                sawCell = true;
        }
        for (const auto& child : element.GetChildren())
            if (child != nullptr)
                walk(*child);
    };
    walk(tree);
    EXPECT_TRUE(sawCell);
}
} // namespace NLS::UI
