#include <gtest/gtest.h>
#include <Input/InputRecorder.h>

using namespace NLS;
using namespace NLS::Input;
namespace
{
struct Mapping
{
    ActionId action = Guid::New(); ContextId context = Guid::New();
    std::shared_ptr<const CompiledInput> definition;
    Mapping(DeviceKind device = DeviceKind::Keyboard, ControlKind kind = ControlKind::Button)
    {
        InputDefinition data; data.id = Guid::New();
        ActionDefinition value; value.id = action; value.name = "Input";
        BindingDefinition binding; binding.id = Guid::New(); binding.action = action;
        if (kind == ControlKind::PointerDelta) { value.type = ValueType::Vector2; value.nature = binding.nature = ValueNature::Delta; }
        binding.parts.push_back({{device, kind, 65}, {1}});
        ContextDefinition scope; scope.id = context; scope.bindings.push_back(binding);
        data.actions.push_back(value); data.contexts.push_back(scope);
        std::vector<std::string> diagnostics; definition = CompiledInput::Compile(data, diagnostics);
    }
    void Configure(InputUser& user) const { user.SetDefinition(definition); user.PushContext(context); }
};
void Button(InputSystem& system, DeviceId id, bool down, uint16_t control = 65)
{
    InputEvent event; event.device = id; event.type = down ? InputEventType::ButtonDown : InputEventType::ButtonUp;
    event.control = control; event.scanCode = 30; event.logicalKey = 'a'; event.source = InputEventSource::WindowsRawInput;
    ASSERT_TRUE(system.SubmitEvent(event));
}
}

TEST(InputPhysicalDeviceTests, SharedKeyboardAggregatesOnceAndReleasesOnlyAfterTheLastSource)
{
    InputSystem system;
    const auto first = system.RegisterDevice({DeviceKind::Keyboard, "First", "Keyboard", "first"});
    const auto second = system.RegisterDevice({DeviceKind::Keyboard, "Second", "Keyboard", "second"});
    Mapping mapping; ASSERT_TRUE(mapping.definition);
    InputDomain domain(system, "Players"); const auto combined = domain.CreateUser(); mapping.Configure(*combined);
    const auto one = domain.CreateUser(); one->UnpairDevice(system.GetKeyboard()); one->PairDevice(first); mapping.Configure(*one);
    const auto two = domain.CreateUser(); two->UnpairDevice(system.GetKeyboard()); two->PairDevice(second); mapping.Configure(*two);
    system.EndFrame(); Button(system, first, true); Button(system, second, true); Button(system, first, false);
    ASSERT_EQ(system.GetEvents().size(), 3u);
    EXPECT_TRUE(system.IsButtonDown(system.GetKeyboard(), 65)); EXPECT_FALSE(system.WasButtonReleased(system.GetKeyboard(), 65));
    domain.Update(system.Now());
    auto count = [&](const auto& user, ActionPhase phase)
    { return std::count_if(user->GetActionEvents().begin(), user->GetActionEvents().end(), [phase](const auto& event) { return event.phase == phase; }); };
    EXPECT_EQ(count(combined, ActionPhase::Pressed), 1); EXPECT_EQ(count(combined, ActionPhase::Released), 0);
    EXPECT_EQ(count(one, ActionPhase::Pressed), 1); EXPECT_EQ(count(one, ActionPhase::Released), 1);
    EXPECT_EQ(count(two, ActionPhase::Pressed), 1); EXPECT_EQ(count(two, ActionPhase::Released), 0);
    Button(system, second, false); domain.Update(system.Now());
    EXPECT_FALSE(system.IsButtonDown(system.GetKeyboard(), 65)); EXPECT_TRUE(combined->WasActionReleased(combined->FindAction(mapping.action)));
}

TEST(InputPhysicalDeviceTests, PhysicalMiceKeepIndependentDeltasAndTheSystemMouseSumsThem)
{
    InputSystem system;
    const auto first = system.RegisterDevice({DeviceKind::Mouse, "First", "Mouse", "first", true});
    const auto second = system.RegisterDevice({DeviceKind::Mouse, "Second", "Mouse", "second", true});
    Mapping mapping(DeviceKind::Mouse, ControlKind::PointerDelta); ASSERT_TRUE(mapping.definition);
    InputDomain domain(system, "Pointers"); auto combined = domain.CreateUser(); mapping.Configure(*combined);
    auto one = domain.CreateUser(); one->UnpairDevice(system.GetMouse()); one->PairDevice(first); mapping.Configure(*one);
    InputEvent event; event.device = first; event.type = InputEventType::PointerDelta; event.x = 2; event.y = 3; ASSERT_TRUE(system.SubmitEvent(event));
    event.device = second; event.x = -1; event.y = -3; ASSERT_TRUE(system.SubmitEvent(event));
    domain.Update(system.Now());
    EXPECT_EQ(system.GetMouseDelta(), Maths::Vector2(1, 0));
    EXPECT_EQ(combined->GetActionValue(combined->FindAction(mapping.action)).AsVector2(), Maths::Vector2(1, 0));
    EXPECT_EQ(one->GetActionValue(one->FindAction(mapping.action)).AsVector2(), Maths::Vector2(2, 3));
    system.FinishEventPump(); event.device = first; event.x = 4; event.y = 5; ASSERT_TRUE(system.SubmitEvent(event));
    system.EndFrame(); EXPECT_EQ(system.GetMouseDelta(), Maths::Vector2(4, 5));
}

TEST(InputPhysicalDeviceTests, UnplugDoesNotCancelAnotherKeyboardStillDrivingTheAggregate)
{
    InputSystem system; const auto first = system.RegisterDevice({DeviceKind::Keyboard, "First", "Keyboard", "first"});
    const auto second = system.RegisterDevice({DeviceKind::Keyboard, "Second", "Keyboard", "second"});
    Mapping mapping; InputDomain domain(system, "Keyboard"); auto combined = domain.CreateUser(); mapping.Configure(*combined);
    Button(system, first, true); Button(system, second, true); domain.Update(system.Now());
    ASSERT_TRUE(system.RemoveDevice(first)); domain.Update(system.Now());
    const auto state = combined->GetActionState(combined->FindAction(mapping.action));
    EXPECT_TRUE(state.actuated); EXPECT_FALSE(state.released); EXPECT_FALSE(state.canceled);
    EXPECT_TRUE(system.IsButtonDown(system.GetKeyboard(), 65));
}

TEST(InputPhysicalDeviceTests, HostFocusResetClearsBothPairedAndSharedDeviceStates)
{
    InputSystem system; const auto keyboard = system.RegisterDevice({DeviceKind::Keyboard, "Physical", "Keyboard", "one"});
    Mapping mapping; InputDomain domain(system, "Physical"); auto user = domain.CreateUser();
    user->UnpairDevice(system.GetKeyboard()); user->PairDevice(keyboard); mapping.Configure(*user);
    Button(system, keyboard, true); domain.Update(system.Now());
    InputEvent reset; reset.type = InputEventType::DeviceReset; reset.device = system.GetKeyboard(); ASSERT_TRUE(system.SubmitEvent(reset));
    domain.Update(system.Now());
    EXPECT_FALSE(system.IsButtonDown(keyboard, 65)); EXPECT_FALSE(system.IsButtonDown(system.GetKeyboard(), 65));
    EXPECT_TRUE(user->GetActionState(user->FindAction(mapping.action)).canceled);
}

TEST(InputPhysicalDeviceTests, RecordingPhysicalKeyboardsDoesNotSeedAPhantomLegacyHold)
{
    double now = 0; InputSystem system([&] { return now; });
    const auto keyboard = system.RegisterDevice({DeviceKind::Keyboard, "Physical", "Keyboard", "one"});
    Mapping mapping; InputDomain domain(system, "Record"); auto user = domain.CreateUser(); mapping.Configure(*user);
    Button(system, keyboard, true); domain.Update(now);
    InputRecorder recorder; ASSERT_TRUE(recorder.Start(domain)); domain.Update(now);
    Button(system, keyboard, false); now = .1; domain.Update(now); system.EndFrame();
    Button(system, keyboard, true); now = .2; domain.Update(now);
    Button(system, keyboard, false); now = .3; domain.Update(now); recorder.Stop();
    std::vector<InputReplayBatch> output; std::vector<std::string> diagnostics;
    ASSERT_TRUE(ReplayInput(recorder.GetRecords(), output, diagnostics));
    int presses = 0, releases = 0;
    for (const auto& batch : output) if (batch.mode == UpdateMode::Dynamic)
        for (const auto& event : batch.frame.events) { presses += event.phase == ActionPhase::Pressed; releases += event.phase == ActionPhase::Released; }
    EXPECT_EQ(presses, 1); EXPECT_EQ(releases, 1);
}
