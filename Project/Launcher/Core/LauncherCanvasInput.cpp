#include "Core/LauncherCanvasInput.h"

#include <Input/InputSystem.h>
#include <UI/Events/UITextInput.h>
#include <UI/Panels/GUIView.h>
#include <Windowing/Inputs/WindowKeyToUiKey.h>

#include <chrono>

namespace NLS
{
LauncherCanvasInputResult LauncherCanvasInput::Dispatch(UI::GUIView& view, const Input::InputSystem& input,
                                                        std::span<const Windowing::TextInputOperation> text,
                                                        Input::WindowId window, Maths::Vector2 clientOrigin, Maths::Vector2 initialPointer,
                                                        const UI::UiViewScale viewScale)
{
    LauncherCanvasInputResult result;
    const auto dispatchUiEvent = [&view, &result](const UI::UIInputEvent& event)
    {
        const bool pointerMove = event.type == UI::UIEventType::PointerMove;
        const auto* previousHover = pointerMove ? view.GetHoveredElement() : nullptr;
        const bool activePointer = pointerMove && view.HasActivePointerInteraction();
        const bool handled = view.Dispatch(event);

        if (pointerMove)
        {
            result.redraw = result.redraw || activePointer || previousHover != view.GetHoveredElement();
        }
        else if (event.type == UI::UIEventType::PointerDown || event.type == UI::UIEventType::Scroll)
        {
            result.redraw = result.redraw || handled;
        }
        else
        {
            result.redraw = result.redraw || handled || event.type == UI::UIEventType::PointerUp;
            result.rebuildContent = result.rebuildContent || handled || event.type == UI::UIEventType::PointerUp;
        }
        return handled;
    };

    m_consumedKeyboard = false;
    m_consumedPointer = false;
    const uint64_t through = input.GetEventPumpSequence();
    const auto* state = input.GetWindowState(window);
    if (!state)
    {
        result.redraw = result.redraw || m_hasPointer || through > m_lastSequence;
        view.CancelInput();
        m_lastSequence = through;
        m_hasPointer = false;
        return result;
    }
    if (through <= m_lastSequence) return result;

    if (!m_hasPointer) m_pointer = viewScale.ToPoints(initialPointer);
    bool focused = UI::UITextInput::WasFocused(input, window, m_lastSequence);
    UI::UITextInput textInput(text, window, m_lastSequence);
    const auto belongs = [window](Input::WindowId source) { return !source || source == window; };

    for (const auto& raw : input.GetEvents())
    {
        if (raw.sequence <= m_lastSequence) continue;
        if (raw.sequence > through) break;
        textInput.DispatchThrough(raw.sequence, focused, dispatchUiEvent);
        if (!belongs(raw.window)) continue;
        if (raw.type == Input::InputEventType::FocusLost || raw.type == Input::InputEventType::CaptureLost ||
            raw.type == Input::InputEventType::DeviceReset || raw.type == Input::InputEventType::DeviceRemoved)
        {
            view.CancelInput();
            result.redraw = true;
            if (raw.type == Input::InputEventType::FocusLost)
            {
                focused = false;
                m_pointerClicks.Reset();
            }
            continue;
        }
        if (raw.type == Input::InputEventType::FocusGained) { focused = true; continue; }
        if (!focused || (static_cast<uint8_t>(raw.flags) & static_cast<uint8_t>(Input::InputEventFlags::FocusReset))) continue;
        const auto* device = input.FindDevice(raw.device);
        if (!device || device->descriptor.kind == Input::DeviceKind::Gamepad) continue;
        const bool pointer = device->descriptor.kind == Input::DeviceKind::Mouse;
        UI::UIInputEvent event;
        event.device = pointer ? UI::UIInputDevice::Mouse : UI::UIInputDevice::Keyboard;
        event.timestamp = raw.sequence;
        event.deviceId = raw.device.value;
        event.modifiers = raw.modifiers;
        if (pointer)
        {
            if ((static_cast<uint8_t>(raw.flags) & static_cast<uint8_t>(Input::InputEventFlags::ScreenPosition)) != 0)
                m_pointer = viewScale.ToPoints({static_cast<float>(raw.screenX) - clientOrigin.x,
                    static_cast<float>(raw.screenY) - clientOrigin.y});
            else if (raw.type == Input::InputEventType::PointerMove)
                m_pointer = viewScale.ToPoints({static_cast<float>(raw.x), static_cast<float>(raw.y)});
            m_hasPointer = true;
            event.position = m_pointer;
            if (raw.type == Input::InputEventType::PointerMove) event.type = UI::UIEventType::PointerMove;
            else if (raw.type == Input::InputEventType::Wheel)
            {
                event.type = UI::UIEventType::Scroll;
                event.wheel = -static_cast<float>(raw.y);
            }
            else if (raw.control == 0 && raw.type == Input::InputEventType::ButtonDown) event.type = UI::UIEventType::PointerDown;
            else if (raw.control == 0 && raw.type == Input::InputEventType::ButtonUp) event.type = UI::UIEventType::PointerUp;
            else if (raw.control == 1 && raw.type == Input::InputEventType::ButtonDown) event.type = UI::UIEventType::ContextMenu;
            else continue;
            if (raw.type == Input::InputEventType::ButtonDown && raw.control == 0)
            {
                const auto now = std::chrono::steady_clock::now().time_since_epoch();
                const auto nowMilliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
                event.clickCount = m_pointerClicks.Press(static_cast<uint64_t>(nowMilliseconds),
                    event.position, 0u, 400u, { 4.0f, 4.0f });
            }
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

        const bool handled = dispatchUiEvent(event);
        if (handled)
        {
            if (pointer) m_consumedPointer = true;
            else if (event.type != UI::UIEventType::KeyUp) m_consumedKeyboard = true;
        }
    }
    textInput.DispatchThrough(through, focused, dispatchUiEvent);
    m_lastSequence = through;
    return result;
}
}
