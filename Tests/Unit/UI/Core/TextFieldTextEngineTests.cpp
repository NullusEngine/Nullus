#include "UI/Controls/TextField.h"
#include "UI/Text/UITextHandle.h"
#include "UI/Events/UIInputRouter.h"
#include "UI/Events/UITextInput.h"
#include "UI/Events/EventBase.h"
#include <Windowing/Inputs/TextInputService.h>

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(TextFieldTextEngineTests, CompositionIsVisibleWithoutChangingTheBuffer)
{
    TextField field("field");
    TextFieldOptions options;
    field.Synchronize("ab", options);
    field.BeginEdit(false);
    field.SetCaretFromPointer(1u, false);
    field.SetPendingComposition(std::string("\xE4\xB8\xAD"));
    EXPECT_EQ(field.GetEditBuffer(), "ab");
    EXPECT_EQ(field.GetDisplayText(), "a" + std::string("\xE4\xB8\xAD") + "b");
    field.ClearPendingComposition();
    EXPECT_EQ(field.GetDisplayText(), "ab");
}
}

TEST(TextFieldTextEngineTests, CompositionFollowsFocusWithoutChangingTheSelectionUntilCommit)
{
    const NLS::Input::WindowId window{1u};
    const NLS::Input::WindowId other{2u};
    NLS::Windowing::TextInputService text;
    text.SetComposition("ni", 2u, window, 1u, 0.1);
    text.SetComposition("ni", 2u, window, 2u, 0.2);
    text.ClearComposition(other, 3u, 0.3);
    ASSERT_EQ(text.GetOperations().size(), 1u);
    EXPECT_TRUE(text.GetCommittedText().empty());
    text.ClearComposition(window, 4u, 0.4);
    text.SetComposition("nihao", 5u, window, 5u, 0.5);
    text.CommitText("你好", window, 6u, 0.6);
    text.ClearComposition(window, 7u, 0.7);
    EXPECT_FALSE(text.GetComposition().active);

    TextField field("field");
    field.Synchronize("old", {});
    ASSERT_TRUE(field.BeginEdit(true).started);
    UIInputRouter router;
    router.SetRoot(&field);
    router.Focus(&field);
    int changes = 0;
    field.AddEventListener(UIEventType::ValueChanged, [&](UIEvent&)
                           { ++changes; });
    UITextInput events(text.GetOperations(), window, 0u);
    const auto dispatch = [&](const UIInputEvent& event)
    { router.Dispatch(event); };
    events.DispatchThrough(3u, true, dispatch);
    EXPECT_EQ(field.GetDisplayText(), "ni");
    EXPECT_EQ(field.GetEditBuffer(), "old");
    EXPECT_TRUE(field.HasSelection());
    events.DispatchThrough(4u, true, dispatch);
    EXPECT_EQ(field.GetDisplayText(), "old");
    EXPECT_EQ(changes, 0);
    events.DispatchThrough(5u, true, dispatch);
    EXPECT_EQ(field.GetDisplayText(), "nihao");
    text.EndFrame(5u);
    EXPECT_EQ(text.GetCommittedText(), "你好");
    events.DispatchThrough(7u, true, dispatch);
    EXPECT_EQ(field.GetDisplayText(), "你好");
    EXPECT_EQ(changes, 1);
}

TEST(TextFieldTextEngineTests, FocusLossClearsPreeditWithoutCommittingIt)
{
    TextField field("field");
    field.Synchronize("ab", {});
    UIInputRouter router;
    router.SetRoot(&field);
    router.Focus(&field);
    UIInputEvent event;
    event.type = UIEventType::ImeCompositionUpdate;
    event.text = "ni";
    ASSERT_TRUE(router.Dispatch(event));
    EXPECT_EQ(field.GetDisplayText(), "abni");
    router.ClearFocus();
    EXPECT_EQ(field.GetDisplayText(), "ab");
    EXPECT_EQ(field.GetEditBuffer(), "ab");
}

TEST(TextFieldTextEngineTests, ChineseCommitLeavesCaretAtTheEnd)
{
    TextField field("field");
    TextFieldOptions options;
    options.commitMode = ETextFieldCommitMode::Continuous;
    field.Synchronize("", options);
    field.BeginEdit(false);
    field.CommitImeComposition(std::string("\xE4\xB8\xAD\xE6\x96\x87"), 0u, 0u);
    EXPECT_EQ(field.GetEditBuffer(), std::string("\xE4\xB8\xAD\xE6\x96\x87"));
    EXPECT_EQ(field.GetCaretByte(), 6u);
}

namespace
{
struct InteractiveField
{
    TextField field{ "search" };
    UIInputRouter router;
    explicit InteractiveField(const std::string& text)
    {
        TextFieldOptions options;
        options.commitMode = ETextFieldCommitMode::Continuous;
        field.Synchronize(text, options);
        UILayoutParams layout;
        layout.size = { 480.0f, 28.0f };
        field.SetLayout(layout);
        field.LayoutWith({ 480.0f, 28.0f }, 1.0f);
        field.BeginEdit(false);
        router.SetRoot(&field);
        router.Focus(&field);
    }
    float At(const std::string& prefix)
    {
        UITextHandle handle{ prefix };
        handle.SetFont(field.GetFontAssetId(), field.GetFontPixelSize());
        UITextGenerator::Generate(handle, GetSharedUIFontAtlas(), 0u);
        return 8.0f + handle.GetLayout().width + 0.1f;
    }
    void Click(float x, uint32_t count)
    {
        UIInputEvent event;
        event.type = UIEventType::PointerDown;
        event.position = { x, 12.0f };
        event.clickCount = count;
        EXPECT_TRUE(router.Dispatch(event));
        event.type = UIEventType::PointerUp;
        EXPECT_TRUE(router.Dispatch(event));
    }
};

TEST(TextFieldInteractionTests, EachSurfaceKeepsItsOwnCaretWhileAnotherFieldPaints)
{
    InteractiveField first("");
    InteractiveField second("other");
    UIDrawSnapshot snapshot;
    first.field.BuildDrawSnapshot(snapshot);
    const auto initial = first.field.GetCaretRect();
    ASSERT_GT(initial.height, 0.0f);
    first.field.SetPendingComposition("ni");
    first.field.BuildDrawSnapshot(snapshot);
    const auto preview = first.field.GetCaretRect();
    EXPECT_GT(preview.x, initial.x);
    second.field.BuildDrawSnapshot(snapshot);
    EXPECT_EQ(first.field.GetCaretRect().x, preview.x);
    first.router.ClearFocus();
    EXPECT_EQ(first.field.GetCaretRect().height, 0.0f);
    EXPECT_GT(second.field.GetCaretRect().height, 0.0f);
}

TEST(TextFieldInteractionTests, BothArrowsWalkOneUtf8CharacterPerPress)
{
    InteractiveField test("a\u4e2db\u6587c");
    test.field.SetCaretFromPointer(0u);
    const uint32_t offsets[] = { 1u, 4u, 5u, 8u, 9u };
    for (const auto offset : offsets)
    {
        ASSERT_TRUE(test.router.DispatchKey(UIEventType::KeyDown, 39u));
        EXPECT_EQ(test.field.GetCaretByte(), offset);
    }
    const uint32_t reverse[] = { 8u, 5u, 4u, 1u, 0u };
    for (const auto offset : reverse)
    {
        ASSERT_TRUE(test.router.DispatchKey(UIEventType::KeyDown, 37u));
        EXPECT_EQ(test.field.GetCaretByte(), offset);
    }
}

TEST(TextFieldInteractionTests, ArrowsCollapseSelectionAtTheMatchingEdge)
{
    InteractiveField test("abcdef");
    test.field.SetSelection(1u, 4u);
    test.router.DispatchKey(UIEventType::KeyDown, 39u);
    EXPECT_EQ(test.field.GetCaretByte(), 4u);
    EXPECT_FALSE(test.field.HasSelection());
    test.field.SetSelection(4u, 1u);
    test.router.DispatchKey(UIEventType::KeyDown, 37u);
    EXPECT_EQ(test.field.GetCaretByte(), 1u);
    EXPECT_FALSE(test.field.HasSelection());
}

TEST(TextFieldInteractionTests, ModifiersAndSharedBufferSyncDoNotResetCaret)
{
    InteractiveField test("abcdef");
    test.field.SetCaretFromPointer(2u);
    test.router.DispatchKey(UIEventType::KeyDown, 16u);
    EXPECT_EQ(test.field.GetCaretByte(), 2u);
    test.field.UpdateText(test.field.GetEditBuffer());
    EXPECT_EQ(test.field.GetCaretByte(), 2u);
    test.router.DispatchKey(UIEventType::KeyDown, 39u, UIInputModifierShift);
    EXPECT_EQ(test.field.GetSelectedText(), "c");
    test.router.DispatchKey(UIEventType::KeyDown, 35u);
    EXPECT_EQ(test.field.GetCaretByte(), 6u);
    test.router.DispatchKey(UIEventType::KeyDown, 36u);
    EXPECT_EQ(test.field.GetCaretByte(), 0u);
}

TEST(TextFieldInteractionTests, DoubleClickSelectsAWordAndTripleClickSelectsTheLine)
{
    InteractiveField test("hello, \u4e2d\u6587 world");
    uint32_t semanticClicks = 0u;
    test.field.AddEventCallback(UIEventClass::PointerDown, [&semanticClicks](EventBase& event)
    {
        semanticClicks = static_cast<MouseEventBase&>(event).clickCount;
    });
    test.Click(test.At("he"), 2u);
    EXPECT_EQ(test.field.GetSelectedText(), "hello");
    EXPECT_EQ(semanticClicks, 2u);
    test.Click(test.At("hello, ") + 2.0f, 2u);
    EXPECT_EQ(test.field.GetSelectedText(), "\u4e2d");
    test.Click(test.At("hello, \u4e2d") + 2.0f, 2u);
    EXPECT_EQ(test.field.GetSelectedText(), "\u6587");
    EXPECT_NE(test.field.GetSelectedText(), test.field.GetEditBuffer());
    test.Click(test.At("hello, \u4e2d"), 3u);
    EXPECT_EQ(test.field.GetSelectedText(), test.field.GetEditBuffer());
    EXPECT_EQ(semanticClicks, 3u);
    // The field is already editing, so a single click places the caret instead of selecting all.
    test.Click(test.At("h"), 1u);
    EXPECT_FALSE(test.field.HasSelection());
}

TEST(TextFieldInteractionTests, ClickThatEntersAFieldSelectsTheWholeValue)
{
    // Built without the fixture's eager BeginEdit: this test is about the press that enters the
    // field, and a field that is already editing has no such press.
    TextField field("search");
    TextFieldOptions options;
    options.commitMode = ETextFieldCommitMode::Continuous;
    field.Synchronize("12.5", options);
    UILayoutParams layout;
    layout.size = { 480.0f, 28.0f };
    field.SetLayout(layout);
    field.LayoutWith({ 480.0f, 28.0f }, 1.0f);
    UIInputRouter router;
    router.SetRoot(&field);
    router.Focus(&field);

    const auto at = [&field](const std::string& prefix)
    {
        UITextHandle handle{ prefix };
        handle.SetFont(field.GetFontAssetId(), field.GetFontPixelSize());
        UITextGenerator::Generate(handle, GetSharedUIFontAtlas(), 0u);
        return 8.0f + handle.GetLayout().width + 0.1f;
    };
    const auto click = [&router](const float x)
    {
        UIInputEvent event;
        event.type = UIEventType::PointerDown;
        event.position = { x, 12.0f };
        event.clickCount = 1u;
        EXPECT_TRUE(router.Dispatch(event));
        event.type = UIEventType::PointerUp;
        EXPECT_TRUE(router.Dispatch(event));
    };

    EXPECT_FALSE(field.HasSelection());
    click(at("1"));
    // Unity selects the value on the click that enters the field, so typing replaces the number.
    // The selection runs to the end with the caret at its start, which is the state SelectAll
    // produces and the one that makes the next keystroke replace the whole value.
    EXPECT_TRUE(field.HasSelection());
    EXPECT_EQ(field.GetSelectedText(), "12.5");
    EXPECT_EQ(field.GetCaretByte(), 0u);
    EXPECT_EQ(field.GetSelectionAnchorByte(), 4u);

    click(at("2"));
    // Already editing: the press places the caret and leaves no selection behind.
    EXPECT_FALSE(field.HasSelection());
}

TEST(TextFieldInteractionTests, ADragFromTheClickThatEntersAFieldKeepsItsOwnRange)
{
    InteractiveField test("hello world");
    UIInputEvent event;
    event.type = UIEventType::PointerDown;
    // A press just inside the field's left text inset lands before the first character.
    event.position = { 9.0f, 12.0f };
    event.clickCount = 1u;
    ASSERT_TRUE(test.router.Dispatch(event));
    event.type = UIEventType::PointerMove;
    event.position = { test.At("hello w"), 12.0f };
    ASSERT_TRUE(test.router.Dispatch(event));
    event.type = UIEventType::PointerUp;
    ASSERT_TRUE(test.router.Dispatch(event));
    // The drag chose a range; selecting everything on release would throw that choice away.
    EXPECT_EQ(test.field.GetSelectedText(), "hello w");
}

TEST(TextFieldInteractionTests, PointerJitterDoesNotDestroyDoubleClickSelection)
{
    InteractiveField test("hello world");
    UIInputEvent event;
    event.type = UIEventType::PointerDown;
    event.position = { test.At("he"), 12.0f };
    event.clickCount = 2u;
    test.router.Dispatch(event);
    event.type = UIEventType::PointerMove;
    event.position.x += 1.0f;
    test.router.Dispatch(event);
    event.type = UIEventType::PointerUp;
    test.router.Dispatch(event);
    EXPECT_EQ(test.field.GetSelectedText(), "hello");
}
}
