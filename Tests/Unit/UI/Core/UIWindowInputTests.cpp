#include <UI/Controls/Button.h>
#include <UI/Events/UIInputRouter.h>
#include <UI/Events/UIWindowInput.h>
#include <Input/InputSystem.h>
#include <Windowing/Inputs/EKey.h>
#include <Windowing/Inputs/TextInputService.h>
#include <gtest/gtest.h>

namespace NLS::Tests
{
namespace
{
struct ButtonPair
{
    UI::UIElement root{UI::UIElementType::Panel, "root"};
    UI::UIInputRouter router;

    ButtonPair()
    {
        for (int i = 0; i < 2; ++i)
        {
            auto button = std::make_unique<UI::Button>(i == 0 ? "left" : "right");
            UI::UILayoutParams layout;
            layout.size = {80.0f, 24.0f};
            layout.offsetMin = {i * 80.0f, 0.0f};
            button->SetLayout(layout);
            root.AddChild(std::move(button));
        }
        root.LayoutWith({160.0f, 24.0f});
        router.SetRoot(&root);
    }
};
} // namespace

TEST(UIWindowInputTests, DoubleClickReachesReleaseAndClickAndResetsOnTargetChange)
{
    ButtonPair fields;
    std::vector<uint32_t> counts;
    const auto record = [&](UI::UIEvent& event)
    { counts.push_back(event.clickCount); };
    fields.root.AddEventListener(UI::UIEventType::PointerUp, record);
    fields.root.AddEventListener(UI::UIEventType::Click, record);
    UI::UIWindowInput stream;
    Input::InputEvent raw;
    raw.flags = Input::InputEventFlags::ScreenPosition;
    raw.y = 12.0;
    raw.timestamp = 0.5;
    for (const auto x : {79.75, 79.75, 80.25})
    {
        raw.x = x;
        raw.timestamp += 0.001;
        raw.type = Input::InputEventType::ButtonDown;
        const auto down = stream.Translate(raw, true, {});
        ASSERT_TRUE(down);
        ASSERT_TRUE(fields.router.Dispatch(*down));
        raw.type = Input::InputEventType::ButtonUp;
        const auto up = stream.Translate(raw, true, {});
        ASSERT_TRUE(up);
        ASSERT_TRUE(fields.router.Dispatch(*up));
    }
    EXPECT_EQ(counts, (std::vector<uint32_t>{1, 1, 2, 2, 1, 1}));
}

TEST(UIWindowInputTests, ShiftTabAndTabMoveFocusAcrossControls)
{
    ButtonPair fields;
    auto* left = fields.root.FindByName("left");
    auto* right = fields.root.FindByName("right");
    ASSERT_NE(left, right);
    fields.router.Focus(left);
    UI::UIWindowInput stream;
    Input::InputEvent key;
    key.control = static_cast<uint16_t>(Windowing::EKey::KEY_TAB);
    const auto next = stream.Translate(key, false, {});
    ASSERT_TRUE(next);
    EXPECT_TRUE(fields.router.Dispatch(*next));
    EXPECT_EQ(fields.router.GetFocusedElement(), right);
    key.modifiers = UI::UIInputModifierShift;
    const auto previous = stream.Translate(key, false, {});
    ASSERT_TRUE(previous);
    EXPECT_TRUE(fields.router.Dispatch(*previous));
    EXPECT_EQ(fields.router.GetFocusedElement(), left);
}

TEST(UIWindowInputTests, ModifiedWheelPreservesShortcutAndUsesTheMappedPointer)
{
    ButtonPair fields;
    UI::UIWindowInput stream;
    bool zoom = false;
    fields.root.FindByName("right")->AddEventListener(UI::UIEventType::Scroll, [&](UI::UIEvent& event)
                                                      { zoom = event.modifiers == UI::UIInputModifierControl && event.wheel == -1.0f; });
    Input::InputEvent raw;
    raw.flags = Input::InputEventFlags::ScreenPosition;
    raw.screenX = 400;
    raw.screenY = 110;
    raw.type = Input::InputEventType::Wheel;
    raw.modifiers = UI::UIInputModifierControl;
    raw.y = 1.0;
    const auto event = stream.Translate(raw, true, {{0.5f, 0.5f}, {}, Maths::Vector2{200.0f, 100.0f}});
    ASSERT_TRUE(event);
    EXPECT_TRUE(fields.router.Dispatch(*event));
    EXPECT_TRUE(zoom);
}

TEST(UIWindowInputTests, ClosingPopupStopsTextDeliveryUntilReopened)
{
    Input::InputSystem input;
    const auto window = input.RegisterWindow(1u, Input::IngressKind::Virtual, true);
    Windowing::TextInputService text;
    text.CommitText("first", window, input.AllocateActivitySequence(), 1.0);
    text.CommitText("stale", window, input.AllocateActivitySequence(), 2.0);
    input.FinishEventPump();
    UI::UIWindowInput stream;
    std::string received;
    const auto deliver = [&](const UI::UIInputEvent& event)
    {
        received += event.text;
        return false;
    };
    const auto notify = [](Input::InputEventType, uint64_t)
    { return true; };
    stream.Dispatch(input, text.GetOperations(), window, {}, deliver, notify);
    EXPECT_EQ(received, "first");
    stream.Reset(input.GetEventPumpSequence());
    text.CommitText("new", window, input.AllocateActivitySequence(), 3.0);
    input.FinishEventPump();
    stream.Dispatch(input, text.GetOperations(), window, {}, deliver, notify);
    EXPECT_EQ(received, "firstnew");
}
} // namespace NLS::Tests
