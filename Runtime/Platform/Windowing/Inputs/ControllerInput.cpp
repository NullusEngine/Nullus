#include "ControllerInput.h"
#include <algorithm>
#include <cmath>

namespace NLS::Windowing
{
bool ControllerInput::Update(size_t slot, std::string_view name, std::string_view hardwareGuid, bool mapped,
    std::span<const unsigned char> buttons, std::span<const float> axes)
{
    if (slot >= m_devices.size() || buttons.size() > Input::ButtonControlCount || axes.size() > Input::AxisControlCount ||
        (mapped && (buttons.size() != 15 || axes.size() != 6)) ||
        !std::all_of(axes.begin(), axes.end(), [](float value) { return std::isfinite(value); })) return false;
    auto& id = m_devices[slot];
    const auto* previous = m_system.FindDevice(id);
    if (previous && (!previous->connected || (previous->descriptor.layout == "Gamepad") != mapped ||
        previous->descriptor.hardwareGuid != hardwareGuid || previous->descriptor.buttonCount != buttons.size() || previous->descriptor.axisCount != axes.size()))
    {
        m_system.RemoveDevice(id);
        id = {};
    }
    if (!id)
        id = m_system.RegisterDevice({Input::DeviceKind::Gamepad, std::string(name),
            mapped ? "Gamepad" : "UnmappedJoystick", std::string(hardwareGuid), false,
            static_cast<uint16_t>(buttons.size()), static_cast<uint16_t>(axes.size())});
    const auto* current = m_system.FindDevice(id);
    // Layout/count changes retire the old device above, canceling its actions.
    for (uint16_t i = 0; i < buttons.size(); ++i)
    {
        const bool down = i < buttons.size() && buttons[i] != 0;
        if (current->buttons[i] == down) continue;
        Input::InputEvent event;
        event.ingress = Input::IngressKind::Legacy; event.device = id; event.control = i;
        event.type = down ? Input::InputEventType::ButtonDown : Input::InputEventType::ButtonUp;
        m_system.SubmitEvent(event);
    }
    for (uint16_t i = 0; i < axes.size(); ++i)
    {
        const float value = i >= axes.size() ? 0.0f : mapped && i >= 4 ? (axes[i] + 1.0f) * 0.5f : axes[i];
        if (current->axes[i] == value) continue;
        Input::InputEvent event;
        event.ingress = Input::IngressKind::Legacy; event.device = id; event.control = i;
        event.type = Input::InputEventType::Axis; event.x = value;
        m_system.SubmitEvent(event);
    }
    return true;
}
void ControllerInput::Disconnect(size_t slot)
{
    if (slot >= m_devices.size()) return;
    if (m_devices[slot]) m_system.RemoveDevice(m_devices[slot]);
    m_devices[slot] = {};
}
}
