#include "InputSystem.h"
#include "InputRecorder.h"
#include "InputAggregation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

namespace NLS::Input
{
namespace
{
size_t Slot(uint64_t value) { return static_cast<uint32_t>(value) - size_t{1}; }
uint64_t Handle(size_t slot, uint64_t previous)
{
    const auto generation = static_cast<uint32_t>((previous >> 32u) + 1u);
    return (uint64_t{generation == 0 ? 1u : generation} << 32u) | uint64_t{slot + 1u};
}
}

InputSystem::InputSystem(Clock clock) : m_clock(std::move(clock))
{
    if (!m_clock)
    {
        const auto origin = std::chrono::steady_clock::now();
        m_clock = [origin] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - origin).count(); };
    }
    m_devices.reserve(18);
    m_deferredTransients.reserve(18);
    m_windows.reserve(8);
    m_events.reserve(1024);
    m_keyboard = RegisterDevice({DeviceKind::Keyboard, "Keyboard", "Keyboard", {}, false});
    m_mouse = RegisterDevice({DeviceKind::Mouse, "Mouse", "Mouse", {}, false});
}
InputSystem::~InputSystem() { if (m_recorder) m_recorder->SystemDestroyed(); }

double InputSystem::Now() const { return std::max(m_lastTimestamp, m_clock()); }

DeviceId InputSystem::RegisterDevice(DeviceDescriptor descriptor)
{
    size_t slot = 0;
    while (slot < m_devices.size() && m_devices[slot].connected) ++slot;
    if (slot == m_devices.size())
    {
        m_devices.emplace_back();
        m_deferredTransients.emplace_back();
    }
    const DeviceId id{Handle(slot, m_devices[slot].id.value)};
    m_devices[slot] = {};
    m_deferredTransients[slot] = {};
    auto& state = m_devices[slot];
    state.id = id;
    state.descriptor = std::move(descriptor);
    state.connected = true;
    InputEvent event;
    event.device = id;
    event.type = InputEventType::DeviceAdded;
    SubmitEvent(event);
    return id;
}

DeviceState* InputSystem::FindMutableDevice(DeviceId device)
{
    if (!device || Slot(device.value) >= m_devices.size()) return nullptr;
    auto& state = m_devices[Slot(device.value)];
    return state.id == device ? &state : nullptr;
}
const DeviceState* InputSystem::FindDevice(DeviceId device) const
{
    return const_cast<InputSystem*>(this)->FindMutableDevice(device);
}
DeviceId InputSystem::GetAggregateDevice(DeviceId id) const
{
    const auto* device = FindDevice(id);
    return !device ? DeviceId{} : device->descriptor.kind == DeviceKind::Keyboard ? m_keyboard :
        device->descriptor.kind == DeviceKind::Mouse ? m_mouse : DeviceId{};
}
std::span<const bool> InputSystem::GetDirectButtons(DeviceKind kind) const
{
    if (kind == DeviceKind::Keyboard) return m_directKeyboard;
    if (kind == DeviceKind::Mouse) return m_directMouse;
    return {};
}
void InputSystem::ResetDevice(DeviceState& state)
{
    state.buttons.fill(false);
    state.axes.fill(0.0f);
    state.delta = {};
    state.wheel = {};
    state.hasPointerPosition = false;
    state.hasScreenPosition = false;
    state.hasHostPosition = false;
    state.hostPosition = {};
    state.synchronized = false;
    auto& deferred = m_deferredTransients[Slot(state.id.value)];
    deferred.delta = {}; deferred.wheel = {};
}
bool InputSystem::RemoveDevice(DeviceId device)
{
    if (device == m_keyboard || device == m_mouse) return false;
    auto* state = FindMutableDevice(device);
    if (!state || !state->connected) return false;
    InputEvent event;
    event.device = device;
    event.type = InputEventType::DeviceRemoved;
    return SubmitEvent(event);
}

WindowId InputSystem::RegisterWindow(uintptr_t nativeHandle, IngressKind ingress, bool focused)
{
    for (const auto& state : m_windows)
        if (state.registered && state.nativeHandle == nativeHandle)
            return state.ingress == ingress ? state.id : WindowId{};
    size_t slot = 0;
    while (slot < m_windows.size() && m_windows[slot].registered) ++slot;
    if (slot == m_windows.size()) m_windows.emplace_back();
    auto& state = m_windows[slot];
    const WindowId id{Handle(slot, state.id.value)};
    state = {id, nativeHandle, ingress, true, focused};
    if (m_recorder) m_recorder->RecordWindow(id, true);
    return id;
}
WindowState* InputSystem::FindMutableWindow(WindowId window)
{
    if (!window || Slot(window.value) >= m_windows.size()) return nullptr;
    auto& state = m_windows[Slot(window.value)];
    return state.registered && state.id == window ? &state : nullptr;
}
const WindowState* InputSystem::GetWindowState(WindowId window) const
{
    return const_cast<InputSystem*>(this)->FindMutableWindow(window);
}
bool InputSystem::SynchronizeWindowFocus(
    const WindowId window, const bool focused, const InputEventSource source)
{
    const auto* state = GetWindowState(window);
    if (!state)
        return false;
    if (state->focused == focused)
        return true;

    InputEvent event;
    event.window = window;
    event.ingress = state->ingress;
    event.source = source;
    event.type = focused ? InputEventType::FocusGained : InputEventType::FocusLost;
    return SubmitEvent(event);
}
bool InputSystem::UnregisterWindow(WindowId window)
{
    auto* state = FindMutableWindow(window);
    if (!state) return false;
    InputEvent event;
    event.window = window;
    event.ingress = state->ingress;
    event.type = InputEventType::FocusLost;
    SubmitEvent(event);
    state->registered = false;
    if (m_recorder) m_recorder->RecordWindow(window, false);
    return true;
}

bool InputSystem::SubmitEvent(InputEvent event)
{
    auto reject = [this] { ++m_rejectedEvents; return false; };
    if (static_cast<uint8_t>(event.type) > static_cast<uint8_t>(InputEventType::Swipe) ||
        static_cast<uint8_t>(event.ingress) > static_cast<uint8_t>(IngressKind::Cocoa) ||
        event.source > InputEventSource::Cocoa) return reject();
    WindowState* window = nullptr;
    if (event.window)
    {
        window = FindMutableWindow(event.window);
        if (!window || window->ingress != event.ingress) return reject();
    }
    if (event.timestamp < 0.0) event.timestamp = Now();
    if (!std::isfinite(event.timestamp) || event.timestamp < m_lastTimestamp ||
        !std::isfinite(event.x) || !std::isfinite(event.y) ||
        !std::isfinite(event.screenX) || !std::isfinite(event.screenY)) return reject();
    auto* device = event.device ? FindMutableDevice(event.device) : nullptr;
    if (event.device && (!device || (!device->connected && event.type != InputEventType::DeviceAdded))) return reject();
    auto* deferred = device && m_pumpFinished ? &m_deferredTransients[Slot(event.device.value)] : nullptr;
    if (device && device->descriptor.kind == DeviceKind::Mouse && (static_cast<uint8_t>(event.flags) & 4u) && event.type != InputEventType::PointerMove)
    {
        const auto position = [&](DeviceState& state)
        {
            if (event.type != InputEventType::Wheel) state.position = {float(event.x), float(event.y)};
            if (event.hasHostPosition)
            {
                state.hostPosition = { float(event.hostX), float(event.hostY) };
                state.hasHostPosition = true;
            }
            state.screenPosition = {float(event.screenX),float(event.screenY)}; state.hasPointerPosition = state.hasScreenPosition = true;
        };
        position(*device);
        if (const auto aggregate = GetAggregateDevice(event.device); aggregate && aggregate != event.device) position(*FindMutableDevice(aggregate));
        if (event.window) m_pointerWindow = event.window;
    }
    switch (event.type)
    {
    case InputEventType::ButtonDown:
    case InputEventType::ButtonUp:
    case InputEventType::ButtonRepeat:
    {
        if (!device || event.control >= device->buttons.size()) return reject();
        if (device->descriptor.kind == DeviceKind::Mouse && event.type == InputEventType::ButtonDown && event.window) m_pointerWindow = event.window;
        if ((static_cast<unsigned int>(event.flags) & static_cast<unsigned int>(InputEventFlags::FocusReset)) != 0)
            break; // Focus-release notifications are not physical key-ups.
        const auto aggregateId = GetAggregateDevice(event.device);
        const bool direct = aggregateId == event.device;
        auto* aggregate = aggregateId ? FindMutableDevice(aggregateId) : nullptr;
        const bool aggregateWasDown = aggregate && aggregate->buttons[event.control];
        const bool wasDown = device->buttons[event.control];
        if (event.type != InputEventType::ButtonRepeat)
        {
            const bool down = event.type == InputEventType::ButtonDown;
            if (direct)
            {
                auto& buttons = device->descriptor.kind == DeviceKind::Keyboard ? m_directKeyboard : m_directMouse;
                buttons[event.control] = down;
            }
            else device->buttons[event.control] = down;
            if (aggregate)
                aggregate->buttons[event.control] = AggregateButton(m_devices, aggregateId, device->descriptor.kind,
                    GetDirectButtons(device->descriptor.kind), event.control);
        }
        if (event.type == InputEventType::ButtonDown && !wasDown && device->buttons[event.control])
        {
            if (deferred) deferred->pressed[event.control] = true; else device->pressed[event.control] = true;
        }
        if (event.type == InputEventType::ButtonUp && !device->buttons[event.control])
        { if (deferred) deferred->released[event.control] = true; else device->released[event.control] = true; }
        device->synchronized = true;
        RememberKey(*device, event);
        if (direct && device->descriptor.kind == DeviceKind::Keyboard) RememberKey(device->directKeyIdentities, event);
        if (aggregate && !direct)
        {
            auto& flags = m_deferredTransients[Slot(aggregateId.value)];
            const bool down = aggregate->buttons[event.control]; aggregate->synchronized = true; RememberKey(*aggregate, event);
            if (!aggregateWasDown && down) { if (m_pumpFinished) flags.pressed[event.control] = true; else aggregate->pressed[event.control] = true; }
            if (aggregateWasDown && !down) { if (m_pumpFinished) flags.released[event.control] = true; else aggregate->released[event.control] = true; }
        }
        break;
    }
    case InputEventType::Axis:
        if (!device || event.control >= device->axes.size()) return reject();
        device->axes[event.control] = static_cast<float>(event.x);
        break;
    case InputEventType::PointerMove:
        if (!device) return reject();
        if (device->hasPointerPosition && (static_cast<unsigned int>(event.flags) & 3u) == 0)
        {
            const bool screen = (static_cast<unsigned int>(event.flags) & 4u) != 0;
            const bool host = !screen && event.hasHostPosition && device->hasHostPosition;
            const auto previous = screen ? device->screenPosition : (host ? device->hostPosition : device->position);
            const Maths::Vector2 current = screen
                ? Maths::Vector2{ static_cast<float>(event.screenX), static_cast<float>(event.screenY) }
                : (host ? Maths::Vector2{ static_cast<float>(event.hostX), static_cast<float>(event.hostY) }
                        : Maths::Vector2{ static_cast<float>(event.x), static_cast<float>(event.y) });
            const Maths::Vector2 delta = current - previous;
            if (deferred) deferred->delta += delta;
            else device->delta += delta;
        }
        device->position = {static_cast<float>(event.x), static_cast<float>(event.y)};
        device->screenPosition = {static_cast<float>(event.screenX), static_cast<float>(event.screenY)};
        if (event.hasHostPosition)
        {
            device->hostPosition = { static_cast<float>(event.hostX), static_cast<float>(event.hostY) };
            device->hasHostPosition = true;
        }
        device->hasPointerPosition = true;
        device->hasScreenPosition = (static_cast<unsigned int>(event.flags) & 4u) != 0;
        m_pointerWindow = event.window;
        break;
    case InputEventType::PointerDelta:
        if (!device) return reject();
        if (deferred) deferred->delta += Maths::Vector2{static_cast<float>(event.x), static_cast<float>(event.y)};
        else device->delta += Maths::Vector2{static_cast<float>(event.x), static_cast<float>(event.y)};
        break;
    case InputEventType::Wheel:
        if (!device) return reject();
        if (deferred) deferred->wheel += Maths::Vector2{static_cast<float>(event.x), static_cast<float>(event.y)};
        else device->wheel += Maths::Vector2{static_cast<float>(event.x), static_cast<float>(event.y)};
        break;
    case InputEventType::DeviceRemoved:
        if (!device || event.device == m_keyboard || event.device == m_mouse) return reject();
        ResetDevice(*device);
        device->connected = false;
        break;
    case InputEventType::DeviceReset:
        if (!device) return reject();
        ResetDevice(*device);
        if (event.device == m_keyboard || event.device == m_mouse)
        {
            (event.device == m_keyboard ? m_directKeyboard : m_directMouse).fill(false);
            for (auto& physical : m_devices)
                if (physical.connected && physical.id != event.device && physical.descriptor.kind == device->descriptor.kind) ResetDevice(physical);
        }
        break;
    case InputEventType::FocusGained:
    case InputEventType::FocusLost:
        if (!window) return reject();
        window->focused = event.type == InputEventType::FocusGained;
        break;
    default: break;
    }
    if (device)
    {
        const auto aggregateId = GetAggregateDevice(event.device);
        if (aggregateId && aggregateId != event.device)
        {
            auto* aggregate = FindMutableDevice(aggregateId);
            if (event.type == InputEventType::PointerDelta || event.type == InputEventType::Wheel)
            {
                auto& transient = m_deferredTransients[Slot(aggregateId.value)];
                const Maths::Vector2 value{static_cast<float>(event.x), static_cast<float>(event.y)};
                if (event.type == InputEventType::PointerDelta) { if (m_pumpFinished) transient.delta += value; else aggregate->delta += value; }
                else { if (m_pumpFinished) transient.wheel += value; else aggregate->wheel += value; }
            }
            if (event.type == InputEventType::DeviceRemoved || event.type == InputEventType::DeviceReset)
                for (uint16_t c = 0; c < ButtonControlCount; ++c)
                    aggregate->buttons[c] = AggregateButton(m_devices, aggregateId, device->descriptor.kind, GetDirectButtons(device->descriptor.kind), c);
        }
    }
    event.sequence = AllocateSequence();
    m_lastTimestamp = event.timestamp;
    m_events.push_back(event);
    if (m_recorder) m_recorder->RecordEvent(event);
    return true;
}

bool InputSystem::IsButtonDown(DeviceId id, uint16_t control) const
{
    const auto* state = FindDevice(id);
    return state && state->connected && state->synchronized && control < state->buttons.size() && state->buttons[control];
}
bool InputSystem::WasButtonPressed(DeviceId id, uint16_t control) const
{
    const auto* state = FindDevice(id);
    return state && control < state->pressed.size() && state->pressed[control];
}
bool InputSystem::WasButtonReleased(DeviceId id, uint16_t control) const
{
    const auto* state = FindDevice(id);
    return state && control < state->released.size() && state->released[control];
}
Maths::Vector2 InputSystem::GetMousePosition() const
{
    const auto* mouse = FindDevice(m_mouse);
    if (mouse == nullptr)
        return {};
    return mouse->hasHostPosition ? mouse->hostPosition : mouse->position;
}
Maths::Vector2 InputSystem::GetPointerScreenPosition() const { return FindDevice(m_mouse)->screenPosition; }
Maths::Vector2 InputSystem::GetMouseDelta() const { return FindDevice(m_mouse)->delta; }
Maths::Vector2 InputSystem::GetMouseWheel() const { return FindDevice(m_mouse)->wheel; }
GamepadState InputSystem::GetGamepadState(DeviceId id) const
{
    GamepadState result;
    const auto* state = FindDevice(id);
    if (!state || !state->connected || state->descriptor.kind != DeviceKind::Gamepad) return result;
    result.id = id;
    result.connected = true;
    result.mapped = state->descriptor.layout == "Gamepad";
    result.buttonCount = state->descriptor.buttonCount ? state->descriptor.buttonCount : result.mapped ? 15 : 0;
    result.axisCount = state->descriptor.axisCount ? state->descriptor.axisCount : result.mapped ? 6 : 0;
    std::copy_n(state->buttons.begin(), result.buttons.size(), result.buttons.begin());
    std::copy_n(state->axes.begin(), result.axes.size(), result.axes.begin());
    return result;
}
bool InputSystem::HasTransientEvents() const
{
    if (m_activitySequence > m_activityConsumed) return true;
    return std::any_of(m_events.begin(), m_events.end(), [](const InputEvent& event)
    {
        return event.type != InputEventType::DeviceAdded &&
            !(event.type == InputEventType::PointerMove &&
              (static_cast<uint8_t>(event.flags) & (static_cast<uint8_t>(InputEventFlags::PointerWarp) | static_cast<uint8_t>(InputEventFlags::Resynchronize))));
    });
}
void InputSystem::EndFrame()
{
    m_activityConsumed = GetEventPumpSequence();
    if (m_recorder) { InputReplayRecord record; record.operation = ReplayOperation::EndFrame; m_recorder->Record(record); }
    ++m_frameIndex;
    for (size_t i = 0; i < m_devices.size(); ++i)
    {
        auto& device = m_devices[i];
        const auto& deferred = m_deferredTransients[i];
        device.pressed = deferred.pressed;
        device.released = deferred.released;
        device.delta = deferred.delta;
        device.wheel = deferred.wheel;
        m_deferredTransients[i] = {};
    }
    if (m_pumpFinished)
        m_events.erase(m_events.begin(), std::upper_bound(m_events.begin(), m_events.end(), m_pumpSequence,
            [](uint64_t sequence, const InputEvent& event) { return sequence < event.sequence; }));
    else m_events.clear();
    m_pumpFinished = false;
}
void InputSystem::FinishEventPump()
{
    if (std::any_of(m_windows.begin(), m_windows.end(), [](const WindowState& state) { return state.registered; }) &&
        std::none_of(m_windows.begin(), m_windows.end(), [](const WindowState& state) { return state.registered && state.focused; }))
    {
        for (const auto id : {m_keyboard, m_mouse})
        {
            if (!FindDevice(id)->synchronized) continue;
            InputEvent event;
            event.type = InputEventType::DeviceReset;
            event.flags = InputEventFlags::FocusReset;
            event.device = id;
            SubmitEvent(event);
        }
    }
    m_pumpSequence = m_sequence;
    m_pumpFinished = true;
    for (auto& deferred : m_deferredTransients) deferred = {};
    if (m_recorder) { InputReplayRecord record; record.operation = ReplayOperation::FinishEventPump; m_recorder->Record(record); }
}
}
