#include <gtest/gtest.h>
#include <UI/Events/GamepadUIInput.h>
#include <Platform/Windowing/Inputs/ControllerInput.h>

using namespace NLS;
namespace
{
class GamepadUIInputTests : public testing::Test
{
protected:
    double now = 0;
    Input::InputSystem system{[this] { return now; }};
    Windowing::ControllerInput controllers{system};
    std::array<unsigned char, 15> buttons{};
    std::array<float, 6> axes{0, 0, 0, 0, -1, -1};
    std::vector<NLS::UI::UIInputEvent> events;
    bool Accept(const NLS::UI::UIInputEvent& event) { events.push_back(event); return true; }
    void State(size_t slot = 0) { ASSERT_TRUE(controllers.Update(slot, "Pad", slot ? "second" : "first", true, buttons, axes)); }
    void Pump(NLS::UI::GamepadUIInput& ui, bool enabled = true, bool focus = true)
    { ui.Update(now, enabled, focus, [this](const auto& event) { return Accept(event); }); }
};
}

TEST_F(GamepadUIInputTests, DirectionsRepeatWithoutAdditionalDeviceEvents)
{
    State(); NLS::UI::GamepadUIInput ui(system); Pump(ui);
    buttons[13] = 1; State(); Pump(ui);
    ASSERT_EQ(events.size(), 1u); EXPECT_EQ(events[0].focusDirection, NLS::UI::UIFocusDirection::Down);
    EXPECT_FALSE(events[0].isRepeat); EXPECT_EQ(events[0].deviceId, controllers.GetDevice(0).value);
    system.EndFrame(); now = .36; Pump(ui);
    ASSERT_EQ(events.size(), 2u); EXPECT_TRUE(events.back().isRepeat);
    EXPECT_EQ(ui.GetCapturedDevice(), controllers.GetDevice(0));
    buttons[13] = 0; State(); Pump(ui); system.EndFrame(); now = 1; Pump(ui);
    EXPECT_EQ(events.size(), 2u);
}

TEST_F(GamepadUIInputTests, FirstPhysicalGestureOwnsTheUiAndOtherHeldBindingsDoNotMaskIt)
{
    State(0); State(1); NLS::UI::GamepadUIInput ui(system); Pump(ui);
    buttons[13] = 1; State(1); State(0); Pump(ui);
    ASSERT_EQ(events.size(), 1u); EXPECT_EQ(ui.GetCapturedDevice(), controllers.GetDevice(1));
    system.EndFrame(); buttons[13] = 0; buttons[0] = 1; State(0); Pump(ui);
    EXPECT_EQ(events.size(), 1u);
    // The owning pad's South press is still a fresh action even though the
    // other pad already holds South in its own independent runtime state.
    State(1); Pump(ui);
    ASSERT_EQ(events.size(), 2u); EXPECT_EQ(events.back().type, NLS::UI::UIEventType::Submit);
    EXPECT_EQ(events.back().deviceId, controllers.GetDevice(1).value);
}

TEST_F(GamepadUIInputTests, RebindingOneUiUserDoesNotChangeTheOtherPadOrDefault)
{
    State(0); State(1); NLS::UI::GamepadUIInput ui(system); Pump(ui);
    auto* first = ui.GetUser(controllers.GetDevice(0)); auto* second = ui.GetUser(controllers.GetDevice(1));
    ASSERT_NE(first, nullptr); ASSERT_NE(second, nullptr);
    const auto& binding = first->GetDefinition()->GetDefinition().contexts[0].bindings[0];
    auto parts = binding.parts; parts[0].path.control = 2;
    first->SetBindingOverride({binding.id, Input::OverrideState::Override, parts});
    EXPECT_EQ(second->GetEffectiveBinding(binding.id)[0].path.control, 11);
    EXPECT_EQ(NLS::UI::GamepadUIInput::DefaultDefinition()->GetDefinition().contexts[0].bindings[0].parts[0].path.control, 11);
    buttons[11] = 1; State(0); Pump(ui); EXPECT_TRUE(events.empty());
    buttons[11] = 0; buttons[2] = 1; State(0); Pump(ui);
    ASSERT_EQ(events.size(), 1u); EXPECT_EQ(events.back().focusDirection, NLS::UI::UIFocusDirection::Up);
}

TEST_F(GamepadUIInputTests, FocusLossCancelsCaptureAndRequiresNeutralBeforeReturning)
{
    State(); NLS::UI::GamepadUIInput ui(system); Pump(ui);
    buttons[0] = 1; State(); Pump(ui); ASSERT_EQ(events.size(), 1u);
    ui.Cancel(Input::CancelReason::FocusLost); Pump(ui, false);
    EXPECT_FALSE(ui.GetCapturedDevice());
    system.EndFrame(); now = 1; Pump(ui); EXPECT_EQ(events.size(), 1u);
    buttons[0] = 0; State(); Pump(ui); buttons[0] = 1; State(); Pump(ui);
    EXPECT_EQ(events.size(), 2u);
    controllers.Disconnect(0); Pump(ui); EXPECT_FALSE(ui.GetCapturedDevice());
}
