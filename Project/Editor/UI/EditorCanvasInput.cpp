#include "UI/EditorCanvasInput.h"

#include <Input/InputSystem.h>
#include "UI/EditorViewHost.h"
#include <Windowing/Inputs/WindowKeyToUiKey.h>

#include <algorithm>
#include <chrono>

namespace NLS::Editor
{
namespace
{
bool IsContinuousMotion(const Input::InputEvent& first, const Input::InputEvent& next)
{
    // A sequence gap can hold a text commit from the separate IME queue.
    return next.type == Input::InputEventType::PointerMove && next.sequence == first.sequence + 1u &&
           next.window == first.window && next.device == first.device && next.source == first.source &&
           next.modifiers == first.modifiers && next.flags == first.flags;
}

// Windows' default double-click window is 500 ms; the platform exposes it per machine, but the
// editor reads one fixed value so a test and the editor agree without querying the OS.
constexpr uint64_t kDoubleClickIntervalMs = 400u;
const Maths::Vector2 kDoubleClickDistance{4.0f, 4.0f};

bool CanMergeHover(const Input::InputSystem& input, const EditorViewHost& host)
{
    const auto* mouse = input.FindDevice(input.GetMouse());
    // The final button state alone misses a drag that ended during this pump.
    return mouse && std::find(mouse->buttons.begin(), mouse->buttons.end(), true) == mouse->buttons.end() &&
           std::find(mouse->released.begin(), mouse->released.end(), true) == mouse->released.end() &&
           !host.HasActivePointerInteraction(0u);
}
}

template<typename Target>
void EditorCanvasInput::DispatchImpl(Target& target, const Input::InputSystem& input,
    std::span<const Windowing::TextInputOperation> text, Input::WindowId window,
    Maths::Vector2 positionOffset, float positionScale, NLS::UI::DockArea* area,
    const bool cancelOnUnfocused)
{
    m_consumedKeyboard = false;
    m_consumedPointer = false;
    const uint64_t through = input.GetEventPumpSequence();
    const auto* state = input.GetWindowState(window);
    if (!state)
    {
        m_lastSequence = through;
        m_hasPointer = false;
        return;
    }
    if (through <= m_lastSequence) return;
    if (!m_hasPointer) m_pointer = input.GetMousePosition();
    const auto belongs = [window](Input::WindowId source) { return !source || source == window; };
    // WindowState is the final state. A completed click can precede a focus transfer in the same pump.
    bool focused = state->focused;
    for (const auto& raw : input.GetEvents())
    {
        if (raw.sequence > through)
            break;
        if (raw.sequence <= m_lastSequence || raw.window != window)
            continue;
        if (raw.type == Input::InputEventType::FocusGained || raw.type == Input::InputEventType::FocusLost)
        {
            focused = raw.type == Input::InputEventType::FocusLost;
            break;
        }
    }
    const auto dispatchEvent = [&target, area](const UI::UIInputEvent& event)
    {
        return area != nullptr ? target.DispatchNativeDockArea(*area, event) : target.Dispatch(event);
    };
    auto deliverText = [&](uint64_t sequence) {
        while (!text.empty() && text.front().sequence <= sequence)
        {
            const auto& commit = text.front();
            if (focused && commit.sequence > m_lastSequence && belongs(commit.window) && !commit.text.empty())
            {
                UI::UIInputEvent event;
                event.type = UI::UIEventType::TextInput;
                event.device = UI::UIInputDevice::Text;
                event.timestamp = commit.sequence;
                event.text = commit.text;
                dispatchEvent(event);
            }
            text = text.subspan(1);
        }
    };

    const size_t eventCount = input.GetEvents().size();
    for (size_t index = 0; index < eventCount; ++index)
    {
        const auto sequence = input.GetEvents()[index].sequence;
        if (sequence <= m_lastSequence) continue;
        if (sequence > through) break;
        deliverText(sequence);

        // A dispatched event can append samples through a nested native message loop.
        const auto events = input.GetEvents().first(eventCount);
        const auto& first = events[index];
        if (!belongs(first.window)) continue;
        if (first.type == Input::InputEventType::PointerMove && first.device == input.GetMouse() &&
            (first.flags == Input::InputEventFlags::None || first.flags == Input::InputEventFlags::ScreenPosition) &&
            index + 1u < eventCount && IsContinuousMotion(first, events[index + 1u]) && CanMergeHover(input, target))
        {
            while (index + 1u < eventCount && events[index + 1u].sequence <= through &&
                   (text.empty() || text.front().sequence > events[index + 1u].sequence) &&
                   IsContinuousMotion(events[index], events[index + 1u]))
                ++index;
        }

        const auto& raw = events[index];
        if (raw.type == Input::InputEventType::FocusLost || raw.type == Input::InputEventType::CaptureLost ||
            raw.type == Input::InputEventType::DeviceReset || raw.type == Input::InputEventType::DeviceRemoved)
        {
            if (area != nullptr)
            {
                if (auto* selected = area->GetSelected())
                    selected->CancelInput();
            }
            else if (cancelOnUnfocused && focused)
                // Focus loss resets pane input, but an active dock tab/splitter drag owns its
                // capture and must survive it (the hot control is kept); the frame watchdog
                // cancels the drag only once the button is actually up or no window is focused.
                target.CancelInput(false);
            if (raw.type == Input::InputEventType::FocusLost)
            {
                focused = false;
                m_hasPointer = false;
                // Leaving the window ends any click series: the next press is a first click even
                // when it lands where the previous one did.
                m_pointerClicks.Reset();
            }
            continue;
        }
        if (raw.type == Input::InputEventType::FocusGained) { focused = true; continue; }
        if ((static_cast<uint8_t>(raw.flags) & static_cast<uint8_t>(Input::InputEventFlags::FocusReset))) continue;
        const auto* device = input.FindDevice(raw.device);
        if (!device || device->descriptor.kind == Input::DeviceKind::Gamepad) continue;
        const bool pointer = device->descriptor.kind == Input::DeviceKind::Mouse;
        // Pointer samples are addressed to the window under the pointer, so hover and wheel reach
        // the panel being hovered without a click first; keyboard and text stay focus-gated below.
        if (!focused && !pointer) continue;
        UI::UIInputEvent event;
        event.device = pointer ? UI::UIInputDevice::Mouse : UI::UIInputDevice::Keyboard;
        event.timestamp = raw.sequence;
        event.deviceId = raw.device.value;
        event.modifiers = raw.modifiers;
        if (pointer)
        {
            const bool button = raw.type == Input::InputEventType::ButtonDown || raw.type == Input::InputEventType::ButtonUp;
            const bool positioned = (static_cast<uint8_t>(raw.flags) & static_cast<uint8_t>(Input::InputEventFlags::ScreenPosition)) != 0;
            if (raw.type == Input::InputEventType::PointerMove || (button && positioned))
                m_pointer = {static_cast<float>(raw.x) * positionScale + positionOffset.x,
                             static_cast<float>(raw.y) * positionScale + positionOffset.y};
            m_hasPointer = true;
            event.position = m_pointer;
            if (raw.type == Input::InputEventType::PointerMove) event.type = UI::UIEventType::PointerMove;
            else if (raw.type == Input::InputEventType::Wheel)
            {
                event.type = UI::UIEventType::Scroll;
                event.wheel = -static_cast<float>(raw.y);
            }
            else if (raw.control == 0 && raw.type == Input::InputEventType::ButtonDown)
            {
                event.type = UI::UIEventType::PointerDown;
                event.mouseButton = 0u;
                // A double click is what lets a text field select the word under the pointer.
                // The tracker owns the interval and the distance limit so every host that feeds
                // click counts agrees about when two presses are one gesture.
                const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                event.clickCount = m_pointerClicks.Press(static_cast<uint64_t>(nowMs), m_pointer,
                    0u, kDoubleClickIntervalMs, kDoubleClickDistance);
            }
            else if (raw.control == 0 && raw.type == Input::InputEventType::ButtonUp)
            {
                event.type = UI::UIEventType::PointerUp;
                event.mouseButton = 0u;
            }
            else if (raw.control == 1 && raw.type == Input::InputEventType::ButtonDown)
                event.type = UI::UIEventType::ContextMenu;
            else if (raw.control == 2 && raw.type == Input::InputEventType::ButtonDown)
            {
                event.type = UI::UIEventType::PointerDown;
                event.mouseButton = 2u;
            }
            else if (raw.control == 2 && raw.type == Input::InputEventType::ButtonUp)
            {
                event.type = UI::UIEventType::PointerUp;
                event.mouseButton = 2u;
            }
            else continue;
        }
        else
        {
            if (raw.type == Input::InputEventType::ButtonUp) event.type = UI::UIEventType::KeyUp;
            else if (raw.type == Input::InputEventType::ButtonDown || raw.type == Input::InputEventType::ButtonRepeat)
            {
                event.type = UI::UIEventType::KeyDown;
                event.isRepeat = raw.type == Input::InputEventType::ButtonRepeat;
            }
            else continue;
            event.keyCode = Windowing::WindowKeyToUiKey(raw.control);
            if (event.type == UI::UIEventType::KeyDown && event.keyCode == 9u)
            {
                event.type = UI::UIEventType::Navigation;
                event.focusDirection = (event.modifiers & UI::UIInputModifierShift) ? UI::UIFocusDirection::Previous : UI::UIFocusDirection::Next;
            }
        }
        if (dispatchEvent(event))
        {
            if (pointer) m_consumedPointer = true;
            // A key that reached a focused control without being acted on is still the host's to
            // handle: reporting delivery as consumption blocked every panel shortcut whenever any
            // focusable row happened to hold focus.
            else if (event.type != UI::UIEventType::KeyUp && target.WasLastKeyConsumed()) m_consumedKeyboard = true;
        }
    }
    deliverText(through);
    m_lastSequence = through;
}

void EditorCanvasInput::SetPointerPosition(const Maths::Vector2 position)
{
    m_pointer = position;
    m_hasPointer = true;
}

void EditorCanvasInput::Dispatch(EditorViewHost& host, const Input::InputSystem& input,
    std::span<const Windowing::TextInputOperation> text, Input::WindowId window,
    const Maths::Vector2 positionOffset, const float positionScale, NLS::UI::DockArea* area,
    const bool cancelOnUnfocused)
{
    DispatchImpl(host, input, text, window, positionOffset, positionScale, area, cancelOnUnfocused);
}

}
