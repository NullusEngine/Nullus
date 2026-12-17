#pragma once

#include "UI/UIDef.h"
#include "UI/Events/InputEventQueue.h"
#include <Input/InputDomain.h>
#include <array>
#include <functional>

namespace NLS::UI
{
// Converts ordinary Action events to UI intents. It owns no platform backend
// and leaves device state and other users' actions untouched.
class NLS_UI_API GamepadUIInput final
{
public:
    static constexpr size_t ActionCount = 8;
    explicit GamepadUIInput(Input::InputSystem& system);
    GamepadUIInput(const GamepadUIInput&) = delete;
    GamepadUIInput& operator=(const GamepadUIInput&) = delete;
    static std::shared_ptr<const Input::CompiledInput> DefaultDefinition();
    bool SetDefinition(std::shared_ptr<const Input::CompiledInput> definition,
        const std::array<Input::ActionId, ActionCount>& actions, Input::ContextId context);
    Input::InputUser* GetUser(Input::DeviceId device);
    Input::InputDomain& GetDomain() { return m_domain; }
    void SetProfile(Input::InputProfile profile);
    void Cancel(Input::CancelReason reason);
    void Update(double realTime, bool enabled, bool uiHasFocus,
        const std::function<bool(const UIInputEvent&)>& dispatch);
    Input::DeviceId GetCapturedDevice() const { return m_owner; }
private:
    Input::InputSystem& m_system;
    Input::InputDomain m_domain;
    struct DeviceUser
    {
        Input::DeviceId device;
        std::shared_ptr<Input::InputUser> user;
        uint64_t delivered = 0;
        std::array<bool, ActionCount> performed{};
    };
    struct Pending { Input::ActionEvent event; size_t device = 0; size_t action = 0; };
    std::shared_ptr<const Input::CompiledInput> m_definition;
    Input::ContextId m_context;
    Input::InputProfile m_profile;
    std::array<Input::ActionId, ActionCount> m_actions{};
    std::vector<DeviceUser> m_devices;
    std::vector<Pending> m_pending;
    Input::DeviceId m_owner;
    uint64_t m_generation = 0;
    bool m_updating = false;
};
}
