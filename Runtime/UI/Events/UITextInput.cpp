#include "UI/Events/UITextInput.h"

#include <Input/InputSystem.h>
#include <Windowing/Inputs/TextInputService.h>

namespace NLS::UI
{
UITextInput::UITextInput(std::span<const Windowing::TextInputOperation> operations, Input::WindowId window, uint64_t after)
{
    using Kind = Windowing::StandardTextEvent::Kind;
    for (const auto& operation : operations)
    {
        if (operation.sequence <= after || (window && operation.window && operation.window != window))
            continue;

        UIInputEvent event;
        event.timestamp = operation.sequence;
        event.device = UIInputDevice::Ime;
        switch (operation.kind)
        {
            case Kind::Commit:
                if (operation.text.empty())
                    continue;
                event.device = UIInputDevice::Text;
                event.type = UIEventType::TextInput;
                break;
            case Kind::CompositionUpdate:
                event.type = UIEventType::ImeCompositionUpdate;
                break;
            case Kind::Cancel:
            case Kind::SessionEnd:
                event.type = UIEventType::ImeCompositionCancel;
                break;
            case Kind::SessionStart:
                continue;
        }
        event.text = operation.text;
        m_events.push_back(std::move(event));
    }
}

bool UITextInput::WasFocused(const Input::InputSystem& input, Input::WindowId window, uint64_t after)
{
    const auto* state = input.GetWindowState(window);
    if (!state)
        return false;

    // WindowState is the final state. Text can precede a focus transfer in the same pump.
    for (const auto& raw : input.GetEvents())
    {
        if (raw.sequence > input.GetEventPumpSequence())
            break;
        if (raw.sequence <= after || raw.window != window)
            continue;
        if (raw.type == Input::InputEventType::FocusGained || raw.type == Input::InputEventType::FocusLost)
            return raw.type == Input::InputEventType::FocusLost;
    }
    return state->focused;
}
} // namespace NLS::UI
