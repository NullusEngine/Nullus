#include "UI/Events/UIWindowInput.h"

#include <cmath>
#include <Input/InputSystem.h>
#include <Windowing/Inputs/PlatformInputBackend.h>
#include <Windowing/Inputs/WindowKeyToUiKey.h>

namespace NLS::UI
{
namespace
{
using Kind = Input::InputEventType;

bool HasFlag(const Input::InputEvent& raw, Input::InputEventFlags flag)
{
    return (static_cast<uint8_t>(raw.flags) & static_cast<uint8_t>(flag)) != 0u;
}

bool IsContinuousMotion(const Input::InputEvent& first, const Input::InputEvent& next)
{
    // A gap in the physical stream can contain a text commit.
    return next.type == Kind::PointerMove && next.sequence == first.sequence + 1u && next.window == first.window && next.device == first.device && next.source == first.source && next.modifiers == first.modifiers && next.flags == first.flags;
}
} // namespace

void UIWindowInput::Reset(uint64_t through)
{
    m_pointer.reset();
    m_clicks.Reset();
    m_lastSequence = through;
}

void UIWindowInput::SetPointer(Maths::Vector2 position)
{
    m_pointer = position;
}

uint32_t UIWindowInput::CountPointerPress(const double timestamp, const Maths::Vector2 position,
                                          const uint32_t button)
{
    if (!std::isfinite(timestamp) || timestamp < 0.0)
    {
        m_clicks.Reset();
        return 1u;
    }
    return m_clicks.Press(timestamp, position, button);
}

void UIWindowInput::SyncPointerWrap(Windowing::PlatformInputBackend& backend, const void* owner, bool requested)
{
    if (!owner)
        return;
    if (!requested)
    {
        if (backend.OwnsPointerCapture(owner))
            (void)backend.SetPointerCapture(false, owner);
        return;
    }
    if (backend.SetPointerCapture(true, owner, Windowing::PlatformInputBackend::CursorWrapPolicy::EnabledWithCapture))
        (void)backend.PollPointerWrap();
}

std::optional<UIInputEvent> UIWindowInput::Translate(const Input::InputEvent& raw, bool pointer, const UIWindowMapping& mapping)
{
    if (HasFlag(raw, Input::InputEventFlags::FocusReset))
        return {};

    UIInputEvent event;
    event.device = pointer ? UIInputDevice::Mouse : UIInputDevice::Keyboard;
    event.timestamp = raw.sequence;
    event.deviceId = raw.device.value;
    event.modifiers = raw.modifiers;

    if (!pointer)
    {
        if (raw.type != Kind::ButtonDown && raw.type != Kind::ButtonRepeat && raw.type != Kind::ButtonUp)
            return {};
        event.type = raw.type == Kind::ButtonUp ? UIEventType::KeyUp : UIEventType::KeyDown;
        event.isRepeat = raw.type == Kind::ButtonRepeat;
        event.keyCode = Windowing::WindowKeyToUiKey(raw.control);
        if (event.type == UIEventType::KeyDown && event.keyCode == 9u)
        {
            event.type = UIEventType::Navigation;
            event.focusDirection = (event.modifiers & UIInputModifierShift) ? UIFocusDirection::Previous : UIFocusDirection::Next;
        }
        return event;
    }

    const bool positioned = HasFlag(raw, Input::InputEventFlags::ScreenPosition);
    const bool button = raw.type == Kind::ButtonDown || raw.type == Kind::ButtonUp;
    if (raw.type == Kind::PointerDelta)
    {
        if (HasFlag(raw, Input::InputEventFlags::PointerWarp) || HasFlag(raw, Input::InputEventFlags::Resynchronize))
            return {};
        event.delta = {static_cast<float>(raw.x) * mapping.scale.x, static_cast<float>(raw.y) * mapping.scale.y};
    }
    else if (raw.type == Kind::PointerMove || (positioned && (button || mapping.screenOrigin)))
    {
        Maths::Vector2 client{static_cast<float>(raw.x), static_cast<float>(raw.y)};
        if (positioned && mapping.screenOrigin)
            client = {static_cast<float>(raw.screenX) - mapping.screenOrigin->x, static_cast<float>(raw.screenY) - mapping.screenOrigin->y};
        m_pointer = Maths::Vector2{client.x * mapping.scale.x + mapping.offset.x, client.y * mapping.scale.y + mapping.offset.y};
        event.pointerWarp = HasFlag(raw, Input::InputEventFlags::PointerWarp) || HasFlag(raw, Input::InputEventFlags::Resynchronize);
    }
    event.position = m_pointer.value_or(Maths::Vector2{});
    switch (raw.type)
    {
        case Kind::PointerMove:
        case Kind::PointerDelta:
            event.type = UIEventType::PointerMove;
            break;
        case Kind::Wheel:
            event.type = UIEventType::Scroll;
            event.wheel = -static_cast<float>(raw.y);
            break;
        case Kind::ButtonDown:
        case Kind::ButtonUp:
            if (raw.control > 2u || (raw.control == 1u && raw.type == Kind::ButtonUp))
                return {};
            event.mouseButton = static_cast<uint8_t>(raw.control);
            event.type = raw.type == Kind::ButtonDown ? UIEventType::PointerDown : UIEventType::PointerUp;
            if (raw.control == 1u)
                event.type = UIEventType::ContextMenu;
            if (raw.type == Kind::ButtonDown)
            {
                const auto local = event.position - mapping.offset;
                const Maths::Vector2 client{mapping.scale.x != 0.0f ? local.x / mapping.scale.x : 0.0f,
                                            mapping.scale.y != 0.0f ? local.y / mapping.scale.y : 0.0f};
                event.clickCount = CountPointerPress(raw.timestamp, client, raw.control);
            }
            break;
        default:
            return {};
    }
    return event;
}

void UIWindowInput::Dispatch(const Input::InputSystem& input, std::span<const Windowing::TextInputOperation> text,
                             Input::WindowId window, const UIWindowMapping& mapping, const Deliver& deliver,
                             const StateChange& stateChange, const std::function<bool()>& canMergeHover)
{
    const auto through = input.GetEventPumpSequence();
    if (!input.GetWindowState(window))
    {
        Reset(through);
        stateChange(Kind::FocusLost, through);
        return;
    }
    if (through <= m_lastSequence)
        return;

    const auto after = m_lastSequence;
    m_lastSequence = through;
    bool focused = UITextInput::WasFocused(input, window, after);
    UITextInput changes(text, window, after);
    bool open = true;
    const auto deliverText = [&](const UIInputEvent& event)
    {
        if (open)
            open = deliver(event);
    };

    const size_t count = input.GetEvents().size();
    for (size_t index = 0; index < count; ++index)
    {
        auto raw = input.GetEvents()[index];
        if (raw.sequence <= after || (raw.window != window && (raw.window || !mapping.acceptUnaddressed)))
            continue;
        if (raw.sequence > through)
            break;
        changes.DispatchThrough(raw.sequence, focused, deliverText);
        if (!open)
            return;

        switch (raw.type)
        {
            case Kind::FocusGained:
            case Kind::FocusLost:
            case Kind::CaptureLost:
            case Kind::DeviceReset:
            case Kind::DeviceRemoved:
                if (raw.type == Kind::FocusGained || raw.type == Kind::FocusLost)
                    focused = raw.type == Kind::FocusGained;
                if (raw.type != Kind::FocusGained && raw.type != Kind::CaptureLost)
                    m_clicks.Reset();
                if (raw.type == Kind::FocusLost)
                    m_pointer.reset();
                if (!stateChange(raw.type, raw.sequence))
                    return;
                continue;
            default:
                break;
        }
        const auto* device = input.FindDevice(raw.device);
        if (!device || device->descriptor.kind == Input::DeviceKind::Gamepad)
            continue;
        const bool pointer = device->descriptor.kind == Input::DeviceKind::Mouse;
        if (!focused && !(pointer && mapping.allowUnfocusedPointer))
            continue;

        if (raw.type == Kind::PointerMove && raw.device == input.GetMouse() && canMergeHover && (raw.flags == Input::InputEventFlags::None || raw.flags == Input::InputEventFlags::ScreenPosition) && index + 1u < count && IsContinuousMotion(raw, input.GetEvents()[index + 1u]) && canMergeHover())
        {
            const auto events = input.GetEvents();
            while (index + 1u < count && events[index + 1u].sequence <= through && IsContinuousMotion(raw, events[index + 1u]))
                raw = events[++index];
        }

        if (auto event = Translate(raw, pointer, mapping); event && !deliver(*event))
            return;
    }
    changes.DispatchThrough(through, focused, deliverText);
}
} // namespace NLS::UI
