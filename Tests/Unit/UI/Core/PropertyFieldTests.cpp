#include "UI/Controls/Label.h"
#include "UI/Controls/PropertyEditor.h"
#include "UI/Controls/PropertyField.h"
#include "UI/Controls/TextField.h"
#include "UI/Rendering/UiPaintContext.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(PropertyFieldTests, ValueBoolToggleAndMixedState)
{
    PropertyField field("field");
    field.SetLabel("Enabled");
    field.SetKind(UIPropertyKind::Bool);
    field.SetValueText("true");

    std::string reported;
    field.OnValueChanged = [&reported](const std::string& value) { reported = value; };

    UIEvent click;
    click.type = UIEventType::Click;
    field.OnDefaultAction(click);
    EXPECT_EQ(field.GetValueText(), "false");
    EXPECT_EQ(reported, "false");
    EXPECT_TRUE(click.consumed);

    field.SetMixed(true);
    EXPECT_TRUE(field.IsMixed());
    EXPECT_FALSE(field.IsReadOnly());
}

TEST(PropertyEditorTests, AddsPropertiesInOrder)
{
    PropertyEditor editor("inspector");
    auto first = std::make_unique<PropertyField>("first");
    first->SetLabel("Name");
    UILayoutParams fieldLayout;
    fieldLayout.size = { 300.0f, 20.0f };
    first->SetLayout(fieldLayout);
    auto* firstRaw = first.get();
    auto& added = editor.AddProperty(std::move(first));
    EXPECT_EQ(&added, firstRaw);

    auto second = std::make_unique<PropertyField>("second");
    second->SetKind(UIPropertyKind::Int);
    editor.AddProperty(std::move(second));
    EXPECT_EQ(editor.GetPropertyCount(), 2u);
    EXPECT_EQ(editor.GetProperty(0), firstRaw);
    EXPECT_NE(editor.GetProperty(1), nullptr);

    editor.LayoutWith({ 300.0f, 200.0f });
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);
    firstRaw->OnPaint(context);
    EXPECT_FALSE(snapshot.textRuns.empty());
}

TEST(PropertyFieldTests, ValueEditorOccupiesTheValueColumnAndHonoursReadOnly)
{
    PropertyField field("field");
    field.SetLabel("Name");
    field.SetKind(UIPropertyKind::String);
    UILayoutParams rowLayout;
    rowLayout.size = { 300.0f, 20.0f };
    field.SetLayout(rowLayout);
    auto editor = std::make_unique<TextField>("field/editor");
    TextFieldOptions options;
    options.commitMode = ETextFieldCommitMode::Continuous;
    editor->Synchronize("value", options);
    auto* editorRaw = editor.get();
    field.SetValueEditor(std::move(editor));
    EXPECT_EQ(field.GetValueEditor(), editorRaw);
    ASSERT_EQ(field.GetChildren().size(), 1u);
    EXPECT_EQ(field.GetChildren()[0].get(), editorRaw);
    const auto layout = editorRaw->GetLayout();
    EXPECT_FLOAT_EQ(layout.anchorMin.x, 0.45f);
    EXPECT_FLOAT_EQ(layout.anchorMax.x, 1.0f);

    field.SetReadOnly(true);
    EXPECT_FALSE(editorRaw->GetStyle().enabled);
    field.SetReadOnly(false);
    EXPECT_TRUE(editorRaw->GetStyle().enabled);

}

TEST(PropertyFieldTests, AxisCaptionMovesInsideTheFieldAndIndentsItsText)
{
    PropertyField field("field");
    field.SetLabel("Position");
    field.SetKind(UIPropertyKind::Float);
    UILayoutParams rowLayout;
    rowLayout.size = { 300.0f, 20.0f };
    field.SetLayout(rowLayout);
    auto editor = std::make_unique<TextField>("field/editor");
    TextFieldOptions options;
    options.commitMode = ETextFieldCommitMode::Continuous;
    editor->Synchronize("1", options);
    auto* editorRaw = editor.get();
    field.SetValueEditor(std::move(editor));

    // A gutter label leaves the editor in the value column and its text at the default inset.
    ASSERT_EQ(field.GetAxisCaption(), nullptr);
    EXPECT_FLOAT_EQ(editorRaw->GetLayout().anchorMin.x, 0.45f);
    EXPECT_FLOAT_EQ(editorRaw->GetOptions().textPadding, 0.0f);

    field.SetAxis("X");
    ASSERT_NE(field.GetAxisCaption(), nullptr);
    EXPECT_EQ(std::string(field.GetAxisCaption()->GetText()), "X");
    // The editor draws the box and spans the whole row; the caption is painted on top of it in
    // the leading cell, and the text starts past that cell so glyphs, caret and clicks agree.
    EXPECT_FLOAT_EQ(editorRaw->GetLayout().anchorMin.x, 0.0f);
    EXPECT_FLOAT_EQ(editorRaw->GetLayout().offsetMin.x, 0.0f);
    EXPECT_FLOAT_EQ(editorRaw->GetOptions().textPadding, kAxisCaptionWidth);
    // The letter keeps the field's own text inset rather than sitting flush against the border,
    // while the caption cell itself still starts at the edge so the whole cell scrubs.
    field.LayoutWith({300.0f, 20.0f});
    UIDrawSnapshot captionSnapshot;
    field.GetAxisCaption()->BuildDrawSnapshot(captionSnapshot);
    ASSERT_EQ(captionSnapshot.textRuns.size(), 1u);
    EXPECT_NEAR(captionSnapshot.textRuns.front().x, field.GetAxisCaption()->GetLayoutRect().x + kTextPadding, 0.01f);
    // The caption is a child above the editor so a press on the letter reaches it.
    const auto& children = field.GetChildren();
    ASSERT_EQ(children.size(), 2u);
    EXPECT_EQ(children.back().get(), field.GetAxisCaption());

    field.SetAxis("");
    EXPECT_EQ(field.GetAxisCaption(), nullptr);
    EXPECT_FLOAT_EQ(editorRaw->GetLayout().anchorMin.x, 0.45f);
    EXPECT_FLOAT_EQ(editorRaw->GetOptions().textPadding, 0.0f);}
}
