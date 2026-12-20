#include "Core/LauncherCanvasInput.h"

#include <Input/InputSystem.h>
#include <UI/Controls/TextField.h>
#include <UI/Panels/GUIView.h>
#include <gtest/gtest.h>

namespace NLS::Tests
{
TEST(LauncherCanvasInputTests, ClickThenCompositionInOnePumpTargetsTheNewField)
{
    UI::GUIView view("launcher");
    view.SetRect({0.0f, 0.0f, 200.0f, 28.0f});
    auto field = std::make_unique<UI::TextField>("search");
    auto& search = *field;
    UI::UILayoutParams layout;
    layout.size = {200.0f, 28.0f};
    field->SetLayout(layout);
    view.SetRoot(std::move(field));
    UI::UIDrawSnapshot frame;
    ASSERT_TRUE(view.BuildFrame(frame, 1u));

    Input::InputSystem input;
    const auto window = input.RegisterWindow(1, Input::IngressKind::Virtual, true);
    Input::InputEvent press;
    press.device = input.GetMouse();
    press.window = window;
    press.type = Input::InputEventType::ButtonDown;
    ASSERT_TRUE(input.SubmitEvent(press));
    press.type = Input::InputEventType::ButtonUp;
    ASSERT_TRUE(input.SubmitEvent(press));
    Windowing::TextInputService text;
    text.SetComposition("ni", 2u, window, input.AllocateActivitySequence(), 1.0);
    input.FinishEventPump();
    LauncherCanvasInput adapter;
    const auto dispatch = [&]
    {
        return adapter.Dispatch(view, input, text.GetOperations(), window, {}, {10.0f, 12.0f});
    };
    EXPECT_TRUE(dispatch().redraw);
    EXPECT_EQ(search.GetDisplayText(), "ni");
    EXPECT_TRUE(search.GetEditBuffer().empty());
    EXPECT_FALSE(dispatch().redraw);

    text.ClearComposition(window, input.AllocateActivitySequence(), 2.0);
    input.FinishEventPump();
    EXPECT_TRUE(dispatch().redraw);
    EXPECT_TRUE(search.GetDisplayText().empty());
    text.CommitText("你", window, input.AllocateActivitySequence(), 3.0);
    input.FinishEventPump();
    EXPECT_TRUE(dispatch().redraw);
    EXPECT_EQ(search.GetEditBuffer(), "你");
}
} // namespace NLS::Tests
