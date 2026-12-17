#include <gtest/gtest.h>
#include <Platform/Windowing/Inputs/ControllerInput.h>
#include <Input/InputDomain.h>
#include <limits>

using namespace NLS;

TEST(ControllerInputTests, UnmappedControlsKeepRawOrdinalsAndNegativeTriggerValues)
{
    Input::InputSystem system;
    Windowing::ControllerInput controllers(system);
    std::array<unsigned char, 32> buttons{};
    std::array<float, 24> axes{};
    buttons[25] = 1; axes[4] = -0.8f; axes[23] = 0.75f;
    ASSERT_TRUE(controllers.Update(0, "Flight controls", "flight-guid", false, buttons, axes));
    const auto id = controllers.GetDevice(0);
    auto state = system.GetGamepadState(id);
    EXPECT_TRUE(state.connected); EXPECT_FALSE(state.mapped);
    EXPECT_EQ(state.buttonCount, 32); EXPECT_EQ(state.axisCount, 24);
    EXPECT_TRUE(state.buttons[25]); EXPECT_FLOAT_EQ(state.axes[4], -0.8f); EXPECT_FLOAT_EQ(state.axes[23], 0.75f);
    system.EndFrame();
    ASSERT_TRUE(controllers.Update(0, "Flight controls", "flight-guid", false, buttons, axes));
    EXPECT_TRUE(system.GetEvents().empty());
    buttons[25] = 0; axes[23] = 0;
    ASSERT_TRUE(controllers.Update(0, "Flight controls", "flight-guid", false, buttons, axes));
    EXPECT_TRUE(system.WasButtonReleased(id, 25));
    controllers.Disconnect(0);
    EXPECT_FALSE(system.FindDevice(id)->connected);
    EXPECT_FALSE(controllers.GetDevice(0));
}

TEST(ControllerInputTests, MappingAndReconnectRetireDeviceGenerations)
{
    Input::InputSystem system;
    Windowing::ControllerInput controllers(system);
    std::array<unsigned char, 15> buttons{};
    std::array<float, 6> axes{}; axes[4] = axes[5] = -1;
    ASSERT_TRUE(controllers.Update(0, "Pad", "pad-guid", false, buttons, axes));
    const auto raw = controllers.GetDevice(0);
    ASSERT_TRUE(controllers.Update(0, "Pad", "pad-guid", true, buttons, axes));
    const auto mapped = controllers.GetDevice(0);
    EXPECT_NE(raw, mapped);
    EXPECT_FALSE(system.FindDevice(raw));
    auto state = system.GetGamepadState(mapped);
    EXPECT_TRUE(state.mapped); EXPECT_FLOAT_EQ(state.axes[4], 0);
    axes[5] = 1;
    ASSERT_TRUE(controllers.Update(0, "Pad", "pad-guid", true, buttons, axes));
    EXPECT_FLOAT_EQ(system.GetGamepadState(mapped).axes[5], 1);
    controllers.Disconnect(0);
    ASSERT_TRUE(controllers.Update(0, "Pad", "pad-guid", true, buttons, axes));
    EXPECT_NE(mapped, controllers.GetDevice(0));
}

TEST(ControllerInputTests, InvalidSnapshotIsRejectedBeforeChangingAConnectedDevice)
{
    Input::InputSystem system;
    Windowing::ControllerInput controllers(system);
    std::array<unsigned char, 1> buttons{1}; std::array<float, 1> axes{0.5f};
    ASSERT_TRUE(controllers.Update(0, "Raw", "guid", false, buttons, axes));
    const auto id = controllers.GetDevice(0); const auto sequence = system.GetLastSequence();
    axes[0] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(controllers.Update(0, "Raw", "guid", false, buttons, axes));
    EXPECT_EQ(system.GetLastSequence(), sequence);
    EXPECT_TRUE(system.IsButtonDown(id, 0));
    EXPECT_FLOAT_EQ(system.FindDevice(id)->axes[0], .5f);
    EXPECT_FALSE(controllers.Update(16, "Raw", "guid", false, buttons, axes));
}

TEST(ControllerInputTests, RawAxisUsesTheNormalActionAndRebindingPath)
{
    Input::InputSystem system;
    Windowing::ControllerInput controllers(system);
    std::array<unsigned char, 32> buttons{}; std::array<float, 24> axes{};
    ASSERT_TRUE(controllers.Update(0, "Flight", "guid", false, buttons, axes));
    Input::InputDefinition data; data.id = Guid::New();
    Input::ActionDefinition action; action.id = Guid::New(); action.name = "Throttle"; action.type = Input::ValueType::Axis;
    Input::ContextDefinition context; context.id = Guid::New(); context.reacquire = Input::Reacquire::ResumeImmediately;
    Input::BindingDefinition binding; binding.id = Guid::New(); binding.action = action.id;
    binding.parts.push_back({{Input::DeviceKind::Gamepad, Input::ControlKind::Axis, 23}, {1}});
    context.bindings.push_back(binding); data.actions.push_back(action); data.contexts.push_back(context);
    std::vector<std::string> diagnostics;
    const auto compiled = Input::CompiledInput::Compile(data, diagnostics); ASSERT_TRUE(compiled);
    Input::InputDomain domain(system, "Raw"); const auto user = domain.CreateUser(); user->SetDefinition(compiled);
    user->PairDevice(controllers.GetDevice(0)); user->PushContext(context.id);
    axes[23] = -.6f; ASSERT_TRUE(controllers.Update(0, "Flight", "guid", false, buttons, axes));
    domain.Update(system.Now());
    EXPECT_FLOAT_EQ(user->GetActionValue(user->FindAction(action.id)).AsAxis(), -.6f);
    controllers.Disconnect(0); domain.Update(system.Now());
    EXPECT_TRUE(user->GetActionState(user->FindAction(action.id)).canceled);
}
