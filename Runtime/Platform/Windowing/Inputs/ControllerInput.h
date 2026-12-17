#pragma once
#include "PlatformDef.h"
#include <Input/InputSystem.h>
#include <array>
#include <span>
#include <string_view>

namespace NLS::Windowing
{
// One controller collection per platform host, shared by all its windows.
// Also accepts synthetic snapshots for device-free platform tests.
class NLS_PLATFORM_API ControllerInput final
{
public:
    explicit ControllerInput(Input::InputSystem& system) : m_system(system) {}
    bool Update(size_t slot, std::string_view name, std::string_view hardwareGuid, bool mapped,
        std::span<const unsigned char> buttons, std::span<const float> axes);
    void Disconnect(size_t slot);
    Input::DeviceId GetDevice(size_t slot) const { return slot < m_devices.size() ? m_devices[slot] : Input::DeviceId{}; }
private:
    Input::InputSystem& m_system;
    std::array<Input::DeviceId, 16> m_devices{};
};
}
