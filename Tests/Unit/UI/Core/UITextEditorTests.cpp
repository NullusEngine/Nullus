#include "UI/Text/UITextEditor.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(UITextEditorTests, InsertDeleteAndSelectionStayOnUtf8Boundaries)
{
    UITextEditor editor;
    editor.SetText(std::string("\xE4\xB8\xAD\xE6\x96\x87"));
    editor.SetCaret(3u);
    editor.InsertText("A");
    EXPECT_EQ(editor.GetText(), std::string("\xE4\xB8\xAD") + "A" + std::string("\xE6\x96\x87"));
    EXPECT_EQ(editor.GetCaret(), 4u);
    EXPECT_TRUE(editor.Backspace());
    EXPECT_EQ(editor.GetText(), std::string("\xE4\xB8\xAD\xE6\x96\x87"));
    EXPECT_EQ(editor.GetCaret(), 3u);

    editor.SelectAll();
    EXPECT_TRUE(editor.HasSelection());
    EXPECT_TRUE(editor.DeleteSelection());
    EXPECT_TRUE(editor.GetText().empty());
}

TEST(UITextEditorTests, WordAndLineMovement)
{
    UITextEditor editor;
    editor.SetText("one two\nthree");
    editor.SetCaret(4u);
    editor.MoveCaretRight(true);
    EXPECT_EQ(editor.GetCaret(), 8u);
    editor.MoveCaretLeft(true);
    EXPECT_EQ(editor.GetCaret(), 4u);

    editor.MoveCaretToStart();
    editor.MoveCaretDown(false, 0u);
    EXPECT_EQ(editor.GetCaret(), 8u);
    editor.MoveCaretUp(false, 0u);
    EXPECT_EQ(editor.GetCaret(), 0u);
}
}
