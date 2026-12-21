#include <UI/Controls/Button.h>
#include <UI/Controls/NumericFieldDragger.h>
#include <UI/Controls/ScrollView.h>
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

TEST(UIWindowInputTests, CustomCanvasUsesTheSharedNativeClickPolicy)
{
    UI::UIWindowInput stream;
    EXPECT_EQ(stream.CountPointerPress(1.0, {10.0f, 10.0f}, 0u), 1u);
    EXPECT_EQ(stream.CountPointerPress(1.1, {11.0f, 10.0f}, 0u), 2u);
    EXPECT_EQ(stream.CountPointerPress(1.2, {30.0f, 10.0f}, 0u), 1u);
}

TEST(UIWindowInputTests, PointerDeltaCarriesRelativeMotionAfterThePointerReachesAnEdge)
{
    UI::UIWindowInput stream;
    Input::InputEvent raw;
    raw.type = Input::InputEventType::PointerMove;
    raw.x = 100.0;
    raw.y = 20.0;
    auto position = stream.Translate(raw, true, {{1.0f, 1.0f}, {}, {}});
    ASSERT_TRUE(position);
    EXPECT_EQ(position->delta, Maths::Vector2::Zero);

    raw.type = Input::InputEventType::PointerDelta;
    raw.x = 250.0;
    raw.y = -4.0;
    const auto relative = stream.Translate(raw, true, {{0.5f, 0.5f}, {}, {}});
    ASSERT_TRUE(relative);
    EXPECT_EQ(relative->type, UI::UIEventType::PointerMove);
    EXPECT_FLOAT_EQ(relative->position.x, 100.0f);
    EXPECT_FLOAT_EQ(relative->position.y, 20.0f);
    EXPECT_FLOAT_EQ(relative->delta.x, 125.0f);
    EXPECT_FLOAT_EQ(relative->delta.y, -2.0f);
}

TEST(UIWindowInputTests, NumericDragCountsRawMotionOnceAndRebasesNativeCursorJumps)
{
    UI::NumericFieldDragger drag;
    UI::UIElement handle(UI::UIElementType::Text, "axis");
    std::vector<int32_t> changes;
    drag.Bind(handle, int32_t{3}, {}, [&](const UI::NumericValue& value)
              { changes.push_back(std::get<int32_t>(value)); });
    handle.LayoutWith({100.0f, 24.0f});
    UI::UIInputRouter router;
    router.SetRoot(&handle);
    UI::UIWindowInput stream;
    const auto send = [&](Input::InputEventType type, double x, Input::InputEventFlags flags = Input::InputEventFlags::None)
    {
        Input::InputEvent sample;
        sample.type = type;
        sample.flags = flags;
        sample.x = x;
        sample.y = type == Input::InputEventType::PointerDelta ? 0.0 : 12.0;
        auto event = stream.Translate(sample, true, {{0.5f, 0.5f}});
        ASSERT_TRUE(event);
        ASSERT_TRUE(router.Dispatch(*event));
    };
    using Type = Input::InputEventType;
    using Flags = Input::InputEventFlags;
    send(Type::ButtonDown, 40.0, Flags::ScreenPosition);
    ASSERT_TRUE(router.WantsPointerWrap());
    send(Type::PointerDelta, 20.0);
    send(Type::PointerMove, 60.0, Flags::PointerWarp);
    send(Type::PointerMove, 198.0, Flags::Resynchronize);
    send(Type::PointerMove, 4.0, Flags::PointerWarp);
    send(Type::PointerMove, 24.0);
    send(Type::PointerDelta, -6.0);
    Input::InputEvent reset;
    reset.type = Type::PointerDelta;
    reset.flags = Flags::Resynchronize;
    reset.x = 400.0;
    EXPECT_FALSE(stream.Translate(reset, true, {}));
    send(Type::ButtonUp, 24.0, Flags::ScreenPosition);
    EXPECT_EQ(changes, (std::vector<int32_t>{13, 23, 20}));
    EXPECT_FALSE(router.WantsPointerWrap());
    EXPECT_FALSE(drag.IsDragging());
}

TEST(UIWindowInputTests, DisabledNumericHandleCannotStartADragAndShiftReducesTheStep)
{
    UI::NumericFieldDragger drag;
    UI::UIElement handle(UI::UIElementType::Text, "axis");
    int32_t value = 1;
    drag.Bind(handle, value, {}, [&](const UI::NumericValue& next)
              { value = std::get<int32_t>(next); });
    handle.LayoutWith({100.0f, 24.0f});
    UI::UIInputRouter router;
    router.SetRoot(&handle);
    handle.SetEnabled(false);
    router.DispatchPointer(UI::UIEventType::PointerDown, {5.0f, 8.0f});
    EXPECT_FALSE(router.WantsPointerWrap());
    EXPECT_FALSE(drag.IsDragging());
    handle.SetEnabled(true);
    ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerDown, {5.0f, 8.0f}));
    ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerMove, {25.0f, 8.0f}, 0u, {}, 0u, UI::UIInputModifierShift));
    EXPECT_EQ(value, 3);
    router.CancelInput();
    EXPECT_FALSE(drag.IsDragging());
    EXPECT_FALSE(router.WantsPointerWrap());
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

TEST(UIWindowInputTests, InnerPanelGetsWheelBeforeParentAndHandsOffAtItsLimit)
{
    float offset = 0.0f;
    UI::ScrollView outer("outer");
    UI::ScrollViewOptions options;
    options.region.size = {120, 100};
    options.region.padding = {};
    options.region.border = false;
    outer.Synchronize(options);
    outer.SetContentExtent({120, 300});
    auto inner = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "inner");
    UI::UILayoutParams layout;
    layout.size = {100, 80};
    inner->SetLayout(layout);
    inner->SetInteractive(true);
    UI::BindVerticalScroll(*inner, {100, 80}, offset, 20.0f, {});
    outer.AddChild(std::move(inner));
    outer.LayoutWith({120, 100});

    UI::UIInputRouter router;
    router.SetRoot(&outer);
    ASSERT_TRUE(router.DispatchScroll({10, 10}, 1.0f));
    EXPECT_FLOAT_EQ(offset, 20.0f);
    EXPECT_FLOAT_EQ(outer.GetScrollOffset().y, 0.0f);
    ASSERT_TRUE(router.DispatchScroll({10, 10}, 1.0f));
    EXPECT_FLOAT_EQ(offset, 20.0f);
    EXPECT_GT(outer.GetScrollOffset().y, 0.0f);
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
