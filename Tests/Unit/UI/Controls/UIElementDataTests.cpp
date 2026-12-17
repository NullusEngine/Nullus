#include "UI/Controls/Label.h"
#include "UI/Controls/RichText.h"
#include "UI/Controls/TextField.h"

#include <gtest/gtest.h>

namespace NLS::UI
{
TEST(ElementDataTests, TheBaseFitsTheElementSizeBudget)
{
    // The base carries render data, accessibility state, the layout/event payload and the two paint caches
    // (own-paint block, subtree block). Those caches are unique_ptr-owned, so the base keeps a pointer each while
    // the geometry they hold lives on the heap. Keep a guard so a future field added inline still has to justify
    // itself, but reflect the current shared state size.
    EXPECT_LT(sizeof(UIElement), 1536u);
}

TEST(ElementDataTests, LabelsOwnTheirTextIndependently)
{
    Label first("first");
    Label second("second");
    first.SetText("first caption");
    second.SetText("second caption");
    first.SetText("updated");
    EXPECT_EQ(first.GetText(), "updated");
    EXPECT_EQ(second.GetText(), "second caption");
}

TEST(ElementDataTests, PlainElementsRejectControlValues)
{
    UIElement panel(UIElementType::Panel, "panel");
    EXPECT_FALSE(panel.SetValue(0.75f));
    EXPECT_FALSE(panel.SetChecked(true));
    panel.SetInvalid(true);
    EXPECT_FLOAT_EQ(panel.GetValue(), 0.0f);
    EXPECT_FALSE(panel.IsChecked());
    EXPECT_TRUE(panel.IsInvalid());
}

TEST(ElementDataTests, AnAttachedLabelInvalidatesTheRootWhenItsTextChanges)
{
    UIElement root(UIElementType::Panel, "root");
    auto& label = root.AddChild(std::make_unique<Label>("caption"));
    root.ClearDirtyFlags();
    label.SetText("caption");
    EXPECT_TRUE(root.IsPaintDirty());
    EXPECT_TRUE(root.IsLayoutDirty());
    EXPECT_EQ(root.GetChildren().front()->GetText(), "caption");
}

TEST(ElementDataTests, ReplacingSpansWithIdenticalPlainTextResetsColors)
{
    RichText rich;
    rich.SetTextSpans({{"ab", {1, 0, 0, 1}}, {"cd", {0, 1, 0, 1}}});
    EXPECT_EQ(rich.GetText(), "abcd");
    rich.ClearDirtyFlags();
    rich.SetText("abcd");
    EXPECT_TRUE(rich.GetTextSpans().empty());
    EXPECT_TRUE(rich.IsPaintDirty());
    EXPECT_FALSE(rich.IsLayoutDirty());
}

TEST(ElementDataTests, RecoloringSpansOnlyInvalidatesPaint)
{
    RichText rich;
    rich.SetTextSpans({{"ab", {1, 0, 0, 1}}});
    rich.ClearDirtyFlags();
    rich.SetTextSpans({{"ab", {0, 1, 0, 1}}});
    EXPECT_TRUE(rich.IsPaintDirty());
    EXPECT_FALSE(rich.IsLayoutDirty());
}

TEST(ElementDataTests, LabelsAndTextFieldsHaveIndependentEditingState)
{
    Label caption;
    TextField field;
    caption.SetText("Name");
    field.SetText("draft");
    (void)field.BeginEdit(true);
    (void)field.InsertText("edited");
    EXPECT_EQ(field.GetEditBuffer(), "edited");
    EXPECT_EQ(field.GetText(), "draft");
    EXPECT_EQ(caption.GetText(), "Name");
}
} // namespace NLS::UI
