#include "UI/Events/GamepadUIInput.h"
#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace NLS::UI
{
namespace
{
constexpr std::array<const char*, 8> Names{"Up", "Down", "Left", "Right", "Next", "Previous", "Submit", "Cancel"};
Input::ActionId Action(size_t index) { return Guid::NewDeterministic(std::string("nullus.ui.action.") + Names[index]); }
Input::ContextId Context() { return Guid::NewDeterministic("nullus.ui.context.navigation"); }
}
std::shared_ptr<const Input::CompiledInput> GamepadUIInput::DefaultDefinition()
{
    // This is the single default definition. Callers can supply an authored
    // asset and use the same user/Profile/Rebinding APIs to replace its slots.
    static const auto definition = []
    {
        Input::InputDefinition data; data.id = Guid::NewDeterministic("nullus.ui.default-input");
        Input::ContextDefinition context; context.id = Context(); context.name = "UI";
        context.consumption = Input::Consumption::Never;
        for (size_t i = 0; i < Names.size(); ++i)
        {
            Input::ActionDefinition action; action.id = Action(i); action.name = Names[i];
            if (i < 6) action.interaction = {Input::InteractionKind::Repeat, .35, .09, 1};
            const uint16_t button = std::array<uint16_t, 8>{11, 13, 14, 12, 5, 4, 0, 1}[i];
            Input::BindingDefinition binding; binding.id = Guid::NewDeterministic(std::string("nullus.ui.binding.") + Names[i]); binding.action = action.id;
            binding.parts.push_back({{Input::DeviceKind::Gamepad, Input::ControlKind::Button, button}, {1}});
            context.bindings.push_back(binding);
            if (i < 4)
            {
                binding.id = Guid::NewDeterministic(std::string("nullus.ui.binding.stick.") + Names[i]);
                binding.parts = {{{Input::DeviceKind::Gamepad, Input::ControlKind::Axis, static_cast<uint16_t>(i < 2 ? 1 : 0)}, {i == 0 || i == 2 ? -1.0f : 1.0f}}};
                Input::Processor clamp; clamp.kind = Input::ProcessorKind::Clamp; clamp.minimum = 0; clamp.maximum = 1;
                binding.processors = {clamp}; context.bindings.push_back(binding);
            }
            data.actions.push_back(action);
        }
        data.contexts.push_back(context);
        std::vector<std::string> diagnostics;
        auto compiled = Input::CompiledInput::Compile(std::move(data), diagnostics);
        if (!compiled) throw std::logic_error("Invalid default UI input definition");
        return compiled;
    }();
    return definition;
}
GamepadUIInput::GamepadUIInput(Input::InputSystem& system) : m_system(system), m_domain(system, "Runtime UI")
{
    std::array<Input::ActionId, ActionCount> actions;
    for (size_t i = 0; i < actions.size(); ++i) actions[i] = Action(i);
    SetDefinition(DefaultDefinition(), actions, Context());
    m_devices.reserve(16); m_pending.reserve(128);
}
bool GamepadUIInput::SetDefinition(std::shared_ptr<const Input::CompiledInput> definition,
    const std::array<Input::ActionId, ActionCount>& actions, Input::ContextId context)
{
    if (!definition || definition->FindContext(context) == SIZE_MAX ||
        std::any_of(actions.begin(), actions.end(), [&](auto action) { return definition->FindAction(action) == SIZE_MAX; })) return false;
    m_definition = std::move(definition); m_context = context; m_actions = actions; m_owner = {}; ++m_generation;
    for (auto& entry : m_devices)
    { entry.user->SetDefinition(m_definition); entry.user->PushContext(context); entry.performed.fill(false); }
    return true;
}
Input::InputUser* GamepadUIInput::GetUser(Input::DeviceId device)
{
    const auto it = std::find_if(m_devices.begin(), m_devices.end(), [device](const auto& entry) { return entry.device == device; });
    return it == m_devices.end() ? nullptr : it->user.get();
}
void GamepadUIInput::SetProfile(Input::InputProfile profile)
{
    m_profile = std::move(profile);
    for (auto& entry : m_devices) entry.user->SetProfile(m_profile);
}
void GamepadUIInput::Cancel(Input::CancelReason reason)
{
    for (auto& entry : m_devices) { entry.user->Cancel(reason); entry.performed.fill(false); }
    m_owner = {}; ++m_generation;
}
void GamepadUIInput::Update(double realTime, bool enabled, bool uiHasFocus,
    const std::function<bool(const UIInputEvent&)>& dispatch)
{
    if (m_updating) return;
    m_updating = true;
    struct Scope { bool& updating; ~Scope() { updating = false; } } scope{m_updating};
    for (size_t i = 0; i < m_devices.size();)
    {
        const auto* device = m_system.FindDevice(m_devices[i].device);
        if (device && device->connected) { ++i; continue; }
        if (m_owner == m_devices[i].device) m_owner = {};
        m_domain.RemoveUser(m_devices[i].user->GetId());
        m_devices.erase(m_devices.begin() + i);
    }
    for (const auto& device : m_system.GetDevices())
        if (device.connected && device.descriptor.kind == Input::DeviceKind::Gamepad && device.descriptor.layout == "Gamepad" &&
            std::none_of(m_devices.begin(), m_devices.end(), [&](const auto& entry) { return entry.device == device.id; }))
        {
            DeviceUser entry; entry.device = device.id; entry.user = m_domain.CreateUser();
            entry.user->UnpairDevice(m_system.GetKeyboard()); entry.user->UnpairDevice(m_system.GetMouse());
            entry.user->SetFixedBufferEnabled(false); entry.user->SetDefinition(m_definition); entry.user->SetProfile(m_profile);
            entry.user->PairDevice(device.id); entry.user->PushContext(m_context); m_devices.push_back(std::move(entry));
        }
    if (!enabled || !uiHasFocus) m_owner = {};
    m_pending.clear();
    for (size_t i = 0; i < m_devices.size(); ++i)
    {
        auto& entry = m_devices[i];
        entry.user->SetSuspended(!enabled, Input::CancelReason::FocusLost); entry.user->Update(realTime, false);
        for (const auto& event : entry.user->GetActionEvents())
        {
            if (event.sequence <= entry.delivered) continue;
            entry.delivered = event.sequence;
            const auto action = std::find(m_actions.begin(), m_actions.end(), event.action);
            if (action != m_actions.end()) m_pending.push_back({event, i, static_cast<size_t>(action - m_actions.begin())});
        }
        entry.user->DispatchDynamicEvents();
    }
    // Independent users commit first. Merge by original time/source rather
    // than controller slot, so the earliest physical UI gesture takes focus.
    std::sort(m_pending.begin(), m_pending.end(), [](const auto& a, const auto& b)
    { return std::tie(a.event.realTimestamp, a.event.sourceSequence, a.device, a.event.sequence) < std::tie(b.event.realTimestamp, b.event.sourceSequence, b.device, b.event.sequence); });
    const auto generation = m_generation;
    for (const auto& pending : m_pending)
    {
        if (generation != m_generation) break;
        auto& entry = m_devices[pending.device]; const auto& event = pending.event; const auto index = pending.action;
        if (event.epoch != entry.user->GetEpoch()) continue;
        if (event.phase == Input::ActionPhase::Released || event.phase == Input::ActionPhase::Canceled) entry.performed[index] = false;
        if (!enabled || event.phase != Input::ActionPhase::Performed || (m_owner && event.device != m_owner)) continue;
        UIInputEvent ui; ui.device = UIInputDevice::Gamepad; ui.deviceId = event.device.value; ui.timestamp = event.sourceSequence;
        ui.isRepeat = entry.performed[index]; entry.performed[index] = true;
        ui.type = index < 6 ? UIEventType::Navigation : index == 6 ? UIEventType::Submit : UIEventType::Cancel;
        ui.focusDirection = std::array<UIFocusDirection, 8>{UIFocusDirection::Up, UIFocusDirection::Down, UIFocusDirection::Left,
            UIFocusDirection::Right, UIFocusDirection::Next, UIFocusDirection::Previous, UIFocusDirection::None, UIFocusDirection::None}[index];
        if (dispatch && dispatch(ui) && generation == m_generation && event.epoch == entry.user->GetEpoch()) m_owner = event.device;
    }
}
}
