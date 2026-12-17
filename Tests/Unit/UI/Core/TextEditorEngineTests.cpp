#include "UI/Events/EventBase.h"
#include "UI/Text/ITextInputField.h"
#include "UI/Text/UIKeyboardTextEditor.h"
#include "UI/Text/UITextEditorEngine.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

class FakeTextField final : public ITextInputField
{
public:
    bool focus = true;
    bool capture = false;
    int updates = 0;
    std::string text;

    [[nodiscard]] bool HasFocus() const override { return focus; }
    [[nodiscard]] bool HasMouseCapture() const override { return capture; }
    void CaptureMouse() override { capture = true; }
    void ReleaseMouse() override { capture = false; }
    void SyncTextEngine() override {}
    void UpdateText(const std::string_view value) override { text = std::string(value); ++updates; }
    [[nodiscard]] std::string CullString(const std::string_view value) const override { return std::string(value); }
    [[nodiscard]] bool AcceptCharacter(const uint32_t) const override { return true; }
    [[nodiscard]] bool DoubleClickSelectsWord() const override { return true; }
    [[nodiscard]] bool TripleClickSelectsLine() const override { return false; }
};

TEST(TextEditorEngineTests, EngineCallbacksAndFieldHandlerDriveTheSameBuffer)
{
    int cursorChanges = 0;
    int focusChanges = 0;
    UITextEditorEngine engine([&focusChanges] { ++focusChanges; }, [&cursorChanges] { ++cursorChanges; });
    engine.SetText("abc");
    engine.SetCaret(1u);
    engine.SetPositionMapping([](NLS::Maths::Vector2 point) { return static_cast<uint32_t>(point.x); },
        [](uint32_t index) { return NLS::Maths::Vector2{ static_cast<float>(index), 0.0f }; });

    FakeTextField field;
    UIKeyboardTextEditor handler(engine, field);

    PointerEventBase down(UIEventClass::PointerDown);
    down.position = { 2.0f, 0.0f };
    handler.ExecuteDefaultActionAtTarget(down);
    EXPECT_EQ(engine.GetCaret(), 2u);
    EXPECT_TRUE(field.capture);

    PointerEventBase up(UIEventClass::PointerUp);
    handler.ExecuteDefaultActionAtTarget(up);
    EXPECT_FALSE(field.capture);

    KeyboardEventBase key(UIEventClass::KeyDown);
    key.keyCode = static_cast<uint32_t>(UITextKey::Backspace);
    handler.ExecuteDefaultActionAtTarget(key);
    EXPECT_EQ(engine.GetText(), "ac");
    EXPECT_EQ(field.text, "ac");
    EXPECT_EQ(field.updates, 1);
    EXPECT_GT(cursorChanges, 0);
    EXPECT_GT(focusChanges, 0);
}
}

TEST(TextEditorEngineTests, CommandEventsDriveClipboardAndSelection)
{
    UITextEditorEngine engine;
    engine.SetText("hello");
    UIInMemoryClipboard clipboard;
    FakeTextField field;
    UIKeyboardTextEditor handler(engine, field, &clipboard);

    engine.SelectAll();
    const UICommand command = UICommand::Copy;
    UICommandEvent validate(UIEventClass::ValidateCommand, command);
    handler.ExecuteDefaultActionAtTarget(validate);
    EXPECT_TRUE(validate.IsDefaultPrevented());
    EXPECT_TRUE(handler.ExecuteCommand(command));
    EXPECT_EQ(clipboard.GetText(), "hello");

    engine.SetCaret(0u);
    EXPECT_TRUE(handler.ExecuteCommand(UICommand::Paste));
    EXPECT_EQ(engine.GetText(), "hellohello");
}
