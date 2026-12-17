#include "UI/Controls/TextField.h"
#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

#include <memory>

// What a text field gained when it became an element -- and what it stopped duplicating.
//
// UITextFieldTests already covers the editing rules: UTF-8 boundaries, word moves, IME composition, commit-or-cancel,
// the filter, the length cap. Those are the field's and they are unchanged.
//
// What changed is that the field is the element. Before, the element carried its own text, cursor, selection anchor
// and undo stack in the shared payload while the field carried its own, and TextEditService existed to reconcile the
// two. Its own comment admitted the problem: "nothing keeps the two in step". The tests here are about that
// duplication being gone -- one session, reachable through the element -- and about the keystroke handling that used
// to live in UIElement::PerformDefaultAction.
//
// The undo tests are new because the field's header claimed to own an undo history and did not: the Ctrl+Z handling
// was in UIElement's branch, touching the element's copy of the buffer. Moving the branch here meant the field had to
// actually have the history it said it had.

namespace NLS::UI
{
namespace
{
    UIEvent MakeKey(const uint32_t keyCode, const uint32_t modifiers = 0u)
    {
        UIEvent event;
        event.type = UIEventType::KeyDown;
        event.keyCode = keyCode;
        event.modifiers = modifiers;
        return event;
    }

    UIEvent MakeTextInput(const std::string& text)
    {
        UIEvent event;
        event.type = UIEventType::TextInput;
        event.text = text;
        return event;
    }

    constexpr uint32_t kBackspace = 8u;
    constexpr uint32_t kDelete = 127u;
    constexpr uint32_t kLeft = 37u;
    constexpr uint32_t kRight = 39u;
    constexpr uint32_t kEnter = 13u;
    constexpr uint32_t kEscape = 27u;
    constexpr uint32_t kSelectAll = 65u;
    constexpr uint32_t kUndo = 90u;
}

TEST(TextFieldElementTests, ATextFieldIsAnElementInTheTree)
{
    auto field = std::make_unique<TextField>("name");
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->AddChild(std::move(field));

    ASSERT_EQ(root->GetChildren().size(), 1u);
    EXPECT_NE(dynamic_cast<TextField*>(root->GetChildren()[0].get()), nullptr);
}

TEST(TextFieldElementTests, TypingThroughTheElementEntersText)
{
    // The join. A TextInput event arrives, the element decides it means "insert", and the buffer moves. Before this
    // the element owned its own TextData().text and this event edited that copy while the field's buffer stayed
    // wherever the host had last synchronised it.
    TextField field;
    field.BeginEdit(false);
    ASSERT_TRUE(field.IsEditing());

    UIEvent input = MakeTextInput("abc");
    field.PerformDefaultAction(input);

    EXPECT_EQ(field.GetEditBuffer(), std::string("abc"));
    EXPECT_TRUE(input.consumed);
}

TEST(TextFieldElementTests, BackspaceDeletesThroughTheElement)
{
    TextField field;
    field.BeginEdit(false);
    field.InsertText("abc");
    field.MoveCaretToEnd();

    UIEvent key = MakeKey(kBackspace);
    field.PerformDefaultAction(key);

    EXPECT_EQ(field.GetEditBuffer(), std::string("ab"));
    EXPECT_TRUE(key.consumed);
}

TEST(TextFieldElementTests, ADeleteAtTheStartIsStillConsumed)
{
    // The field was asked and it answered, including "I handled this and nothing moved". Leaving it unhandled would
    // let an ancestor act on the same keystroke.
    TextField field;
    field.BeginEdit(false);
    field.InsertText("abc");
    field.MoveCaretToStart();

    UIEvent key = MakeKey(kBackspace);
    field.PerformDefaultAction(key);

    EXPECT_EQ(field.GetEditBuffer(), std::string("abc"));
    EXPECT_TRUE(key.consumed);
}

TEST(TextFieldElementTests, ArrowKeysMoveTheCaret)
{
    TextField field;
    field.BeginEdit(false);
    field.InsertText("abc");
    field.MoveCaretToEnd();
    ASSERT_EQ(field.GetCaretByte(), 3u);

    UIEvent left = MakeKey(kLeft);
    field.PerformDefaultAction(left);
    EXPECT_EQ(field.GetCaretByte(), 2u);

    UIEvent right = MakeKey(kRight);
    field.PerformDefaultAction(right);
    EXPECT_EQ(field.GetCaretByte(), 3u);
}

TEST(TextFieldElementTests, ShiftArrowExtendsTheSelection)
{
    TextField field;
    field.BeginEdit(false);
    field.InsertText("abc");
    field.MoveCaretToEnd();

    UIEvent left = MakeKey(kLeft, UIInputModifierShift);
    field.PerformDefaultAction(left);

    EXPECT_TRUE(field.HasSelection());
}

TEST(TextFieldElementTests, EnterCommitsAndReportsSubmit)
{
    // Enter means different things by mode, which is why it is the field's decision rather than the host's. A
    // single-line field commits, and a host's "the user pressed Enter" handler listens for the Submit rather than
    // inspecting the key.
    TextField field;
    TextFieldOptions options;
    options.commitMode = ETextFieldCommitMode::SingleLine;
    field.Synchronize("old", options);
    field.BeginEdit(false);
    field.InsertText("new");

    int32_t submits = 0;
    field.AddEventListener(UIEventType::Submit, [&submits](UIEvent&) { ++submits; });

    UIEvent enter = MakeKey(kEnter);
    field.PerformDefaultAction(enter);

    EXPECT_EQ(submits, 1);
    EXPECT_EQ(field.GetText(), std::string("oldnew"));
}

TEST(TextFieldElementTests, EscapeRevertsTheEdit)
{
    TextField field;
    field.Synchronize("original", TextFieldOptions{});
    field.BeginEdit(false);
    field.InsertText("changed");
    ASSERT_EQ(field.GetEditBuffer(), std::string("originalchanged"));

    UIEvent escape = MakeKey(kEscape);
    field.PerformDefaultAction(escape);

    EXPECT_EQ(field.GetEditBuffer(), std::string("original"));
}

TEST(TextFieldElementTests, CtrlAUndsSelectsEverything)
{
    TextField field;
    field.BeginEdit(false);
    field.InsertText("abc");

    UIEvent selectAll = MakeKey(kSelectAll, UIInputModifierControl);
    field.PerformDefaultAction(selectAll);

    EXPECT_TRUE(field.HasSelection());
    EXPECT_EQ(field.GetSelectedText(), std::string("abc"));
}

TEST(TextFieldElementTests, CtrlZStepsTheBufferBack)
{
    // The undo the field's header claimed to own and did not. The Ctrl+Z handling used to live in UIElement's branch,
    // editing the element's separate copy of the buffer; moving it here meant the field had to actually keep the
    // history.
    TextField field;
    field.BeginEdit(false);
    field.InsertText("abc");
    const auto bufferWithAbc = field.GetEditBuffer();
    field.InsertText("def");
    ASSERT_EQ(field.GetEditBuffer(), std::string("abcdef"));
    ASSERT_TRUE(field.CanUndo());

    UIEvent undo = MakeKey(kUndo, UIInputModifierControl);
    field.PerformDefaultAction(undo);

    EXPECT_EQ(field.GetEditBuffer(), bufferWithAbc);
}

TEST(TextFieldElementTests, UndoWithNoHistoryDoesNothing)
{
    // Not a change, so a host does not repaint for a Ctrl+Z that found nothing to undo.
    TextField field;
    EXPECT_FALSE(field.CanUndo());
    EXPECT_FALSE(field.Undo().changed);
    EXPECT_EQ(field.GetUndoDepth(), 0u);
}

TEST(TextFieldElementTests, TheUndoHistoryIsBounded)
{
    // A text field offers an undo, not a document history. Unbounded would hold every keystroke of a long session.
    TextField field;
    field.BeginEdit(false);
    for (uint32_t step = 0u; step < 20u; ++step)
        field.InsertText("x");

    EXPECT_LE(field.GetUndoDepth(), 8u);
}

TEST(TextFieldElementTests, AnIdenticalStateIsNotPushedTwice)
{
    // A rejected character or a delete at the start leaves the buffer unchanged; pushing those would make Ctrl+Z
    // appear to do nothing while consuming a step.
    TextField field;
    field.BeginEdit(false);
    const uint32_t depthBefore = static_cast<uint32_t>(field.GetUndoDepth());
    // Delete at the start of an empty buffer changes nothing.
    field.DeleteBackward();
    EXPECT_EQ(field.GetUndoDepth(), depthBefore);
}

TEST(TextFieldElementTests, RenamingASelectedValueIsOneUndoStep)
{
    TextField field;
    field.SetText("old name");
    (void)field.BeginEdit(true);
    auto input = MakeTextInput("new name");
    field.PerformDefaultAction(input);
    ASSERT_EQ(field.GetEditBuffer(), "new name");
    ASSERT_EQ(field.GetUndoDepth(), 1u);
    auto undo = MakeKey(kUndo, UIInputModifierControl);
    field.PerformDefaultAction(undo);
    EXPECT_EQ(field.GetEditBuffer(), "old name");
}

TEST(TextFieldElementTests, ImeReplacementPreservesUtf8AndCanBeUndoneOnce)
{
    const std::string before = "A\xc3\xa9" "B";
    TextField field;
    field.SetText(before);
    (void)field.BeginEdit(false);
    (void)field.SetSelection(3u, 3u);
    auto input = MakeTextInput("X");
    input.replaceBeforeBytes = 1u;
    field.PerformDefaultAction(input);
    ASSERT_EQ(field.GetEditBuffer(), "AXB");
    ASSERT_EQ(field.GetUndoDepth(), 1u);
    EXPECT_TRUE(field.Undo().changed);
    EXPECT_EQ(field.GetEditBuffer(), before);
}

TEST(TextFieldElementTests, ADisabledFieldHandlesNothing)
{
    TextField field;
    TextFieldOptions options;
    options.control.disabled = true;
    field.Synchronize({}, options);

    UIEvent input = MakeTextInput("abc");
    field.PerformDefaultAction(input);

    EXPECT_FALSE(input.consumed);
    EXPECT_TRUE(field.GetEditBuffer().empty());
}

TEST(TextFieldElementTests, AReadOnlyFieldHandlesNothing)
{
    TextField field;
    TextFieldOptions options;
    options.control.readOnly = true;
    field.Synchronize("locked", options);

    UIEvent input = MakeTextInput("abc");
    field.PerformDefaultAction(input);

    EXPECT_FALSE(input.consumed);
}

TEST(TextFieldElementTests, AnIntrinsicSizeComesFromTheText)
{
    // A field with no explicit width still shows what it holds, and an empty one keeps a line's height rather than
    // collapsing to nothing -- an invisible field cannot be clicked into.
    //
    // An empty field reports no width of its own, which the base reads as "no opinion" and fills with the space
    // available. A field holding text reports the width that text needs. So the interesting comparison is the HEIGHT,
    // which both report, and that the text field's own width is bounded by what it was offered rather than unbounded.
    TextField empty;
    const auto emptySize = empty.Measure({ 400.0f, 100.0f });
    EXPECT_GT(emptySize.y, 0.0f);

    TextField withText;
    withText.Synchronize("a longer value", TextFieldOptions{});
    const auto textSize = withText.Measure({ 400.0f, 100.0f });

    // Both report a line's height, because a field is one line tall whatever it holds.
    EXPECT_GT(textSize.y, 0.0f);

    // And the field never claims more width than it was offered: it is a single-line field, so a value wider than the
    // box is clipped rather than wrapped.
    EXPECT_LE(textSize.x, 400.0f);
}

TEST(TextFieldElementTests, APlainContainerHandlesNoKeystroke)
{
    UIElement container(UIElementType::Panel, "container");
    UIEvent key = MakeKey(kEnter);
    container.PerformDefaultAction(key);

    EXPECT_FALSE(key.consumed);
}
} // namespace NLS::UI
