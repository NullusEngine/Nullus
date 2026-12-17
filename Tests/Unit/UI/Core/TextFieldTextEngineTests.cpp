#include "UI/Controls/TextField.h"
#include "UI/Text/UIImeBridge.h"
#include "UI/Text/UITextHandle.h"
#include "UI/Events/UIInputRouter.h"
#include "UI/Events/EventBase.h"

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

TEST(TextFieldTextEngineTests, CompositionDrivesTheImePlacementBridge)
{
    int placements = 0;
    int hides = 0;
    UIFunctionalImeBridge bridge(
        [&placements](const NLS::Maths::Rect&) { ++placements; },
        [&hides] { ++hides; });
    UIImeBridgeSystem::Set(&bridge);

    TextField field("field");
    TextFieldOptions options;
    field.Synchronize("ab", options);
    field.BeginEdit(false);
    field.SetCaretFromPointer(1u, false);
    field.SetPendingComposition(std::string("\xE4\xB8\xAD"));
    EXPECT_GE(placements, 1);
    field.ClearPendingComposition();
    EXPECT_GE(hides, 1);
    UIImeBridgeSystem::Set(nullptr);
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
    test.Click(test.At("h"), 1u);
    EXPECT_FALSE(test.field.HasSelection());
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
