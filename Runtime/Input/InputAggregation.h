#pragma once
#include "InputTypes.h"
#include <span>

namespace NLS::Input
{
inline bool AggregateButton(std::span<const DeviceState> devices, DeviceId aggregate, DeviceKind kind,
    std::span<const bool> direct, uint16_t control)
{
    if (control < direct.size() && direct[control]) return true;
    for (const auto& device : devices)
        if (device.connected && device.id != aggregate && device.descriptor.kind == kind && device.buttons[control]) return true;
    return false;
}
inline void RememberKey(std::vector<KeyIdentity>& keys, const InputEvent& event)
{
    for (auto& key : keys) if (key.control == event.control)
    { key.scanCode = static_cast<uint32_t>(event.scanCode); key.logicalKey = event.logicalKey; return; }
    keys.push_back({event.control, static_cast<uint32_t>(event.scanCode), event.logicalKey});
}
inline void RememberKey(DeviceState& device, const InputEvent& event)
{
    if (device.descriptor.kind == DeviceKind::Keyboard) RememberKey(device.keyIdentities, event);
}
}
