#include "UI/Text/UIKeyboardTextEditor.h"
#include "UI/Core/UIEvent.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(KeyboardTextEditorTests, NavigationSelectionAndClipboard)
{
    UITextEditor editor;
    editor.SetText("hello world");
    editor.SetCaret(11u);
    UIInMemoryClipboard clipboard;
    UIKeyboardTextEditor keyboard(editor, &clipboard);

    EXPECT_TRUE(keyboard.HandleKeyDown(UITextKey::Backspace, 0u));
    EXPECT_EQ(editor.GetText(), "hello worl");

    editor.MoveCaretToStart();
    EXPECT_TRUE(keyboard.HandleKeyDown(UITextKey::Right, UIInputModifierShift));
    EXPECT_TRUE(editor.HasSelection());
    EXPECT_TRUE(keyboard.HandleKeyDown(UITextKey::C, UIInputModifierControl));
    EXPECT_EQ(clipboard.GetText(), "h");

    editor.SetCaret(5u);
    EXPECT_TRUE(keyboard.HandleKeyDown(UITextKey::V, UIInputModifierControl));
    EXPECT_EQ(editor.GetText(), "hello" "h" " worl");

    EXPECT_TRUE(keyboard.HandleKeyDown(UITextKey::A, UIInputModifierControl));
    EXPECT_TRUE(editor.HasSelection());
}

TEST(KeyboardTextEditorTests, KeyAndCommandRoutesShareClipboardAndSelection)
{
    UITextEditor editor;
    editor.SetText("12345");
    editor.SetSelection(4u, 1u);
    UIInMemoryClipboard clipboard;
    UIKeyboardTextEditor keyboard(editor, &clipboard);
    ASSERT_TRUE(keyboard.ExecuteCommand(UICommand::Cut));
    EXPECT_EQ(clipboard.GetText(), "234");
    ASSERT_TRUE(keyboard.HandleKeyDown(UITextKey::V, UIInputModifierControl));
    EXPECT_EQ(editor.GetText(), "12345");
    editor.SetSelection(1u, 4u);
    keyboard.HandleKeyDown(UITextKey::Right, 0u);
    EXPECT_EQ(editor.GetCaret(), 4u);
    ASSERT_TRUE(keyboard.HandleKeyDown(127u, 0u));
    EXPECT_EQ(editor.GetText(), "1234");
    EXPECT_FALSE(keyboard.CanExecuteCommand(UICommand::Delete));
    ASSERT_TRUE(keyboard.ExecuteCommand(UICommand::UndoRedo));
    EXPECT_EQ(editor.GetText(), "12345");
}

TEST(KeyboardTextEditorTests, ImeCompositionCommitAndCancel)
{
    UITextEditor editor;
    editor.SetText("start");
    editor.SetCaret(5u);
    UIKeyboardTextEditor keyboard(editor);

    keyboard.BeginComposition(5u);
    keyboard.UpdateComposition(std::string("\xE4\xB8\xAD"), 1u);
    EXPECT_TRUE(keyboard.IsComposing());
    EXPECT_EQ(keyboard.GetCompositionText(), std::string("\xE4\xB8\xAD"));
    keyboard.CommitComposition();
    EXPECT_FALSE(keyboard.IsComposing());
    EXPECT_EQ(editor.GetText(), "start" + std::string("\xE4\xB8\xAD"));

    keyboard.BeginComposition(editor.GetCaret());
    keyboard.UpdateComposition("x", 1u);
    keyboard.CancelComposition();
    EXPECT_EQ(editor.GetText(), "start" + std::string("\xE4\xB8\xAD"));
}
}

TEST(KeyboardTextEditorTests, CompositionIsInsertedForDisplayOnly)
{
    UITextEditor editor;
    editor.SetText("ab");
    editor.SetCaret(1u);
    UIKeyboardTextEditor keyboard(editor);
    keyboard.BeginComposition(1u);
    keyboard.UpdateComposition(std::string("\xE4\xB8\xAD"), 1u);
    EXPECT_EQ(keyboard.PreDrawCursor("ab"), "a" + std::string("\xE4\xB8\xAD") + "b");
    const auto candidate = keyboard.GetCandidateRect({ 12.0f, 4.0f }, 18.0f);
    EXPECT_FLOAT_EQ(candidate.x, 12.0f);
    EXPECT_FLOAT_EQ(candidate.height, 18.0f);
    keyboard.CommitComposition();
    EXPECT_EQ(editor.GetText(), "a" + std::string("\xE4\xB8\xAD") + "b");
}

TEST(KeyboardTextEditorTests, FunctionalClipboardBridgesHostText)
{
    std::string host = "seed";
    UIFunctionalClipboard clipboard([&host] { return host; }, [&host](std::string_view value) { host = std::string(value); });
    UITextEditor editor;
    editor.SetText("abc");
    editor.SetClipboard(&clipboard);
    editor.SelectAll();
    EXPECT_TRUE(editor.Copy());
    EXPECT_EQ(host, "abc");
    host = "xy";
    EXPECT_TRUE(editor.Paste());
    EXPECT_EQ(editor.GetText(), "xy");
}
