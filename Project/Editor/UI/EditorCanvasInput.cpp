#include "UI/EditorCanvasInput.h"

#include <Input/InputSystem.h>
#include "UI/EditorViewHost.h"

#include <algorithm>

namespace NLS::Editor
{
namespace
{
bool CanMergeHover(const Input::InputSystem& input, const EditorViewHost& host)
{
    const auto* mouse = input.FindDevice(input.GetMouse());
    // The final button state alone misses a drag that ended during this pump.
    return mouse && std::find(mouse->buttons.begin(), mouse->buttons.end(), true) == mouse->buttons.end() &&
           std::find(mouse->released.begin(), mouse->released.end(), true) == mouse->released.end() &&
           !host.HasActivePointerInteraction(0u);
}
}

void EditorCanvasInput::Dispatch(EditorViewHost& host, const Input::InputSystem& input,
                                 std::span<const Windowing::TextInputOperation> text, Input::WindowId window,
                                 const Maths::Vector2 positionOffset, const float positionScale, NLS::UI::DockArea* area,
                                 const bool cancelOnUnfocused)
{
    m_consumedKeyboard = false;
    m_consumedPointer = false;
    if (!m_input.Pointer())
        m_input.SetPointer(input.GetMousePosition());
    const auto deliver = [&](const UI::UIInputEvent& event)
    {
        const bool handled = area ? host.DispatchNativeDockArea(*area, event) : host.Dispatch(event);
        if (handled && event.device == UI::UIInputDevice::Mouse)
            m_consumedPointer = true;
        if (handled && event.device == UI::UIInputDevice::Keyboard && event.type != UI::UIEventType::KeyUp && (event.type == UI::UIEventType::Navigation || host.WasLastKeyConsumed()))
            m_consumedKeyboard = true;
        return true;
    };
    const auto stateChange = [&](Input::InputEventType type, uint64_t)
    {
        if (type == Input::InputEventType::FocusGained)
            return true;
        if (area)
        {
            if (auto* selected = area->GetSelected())
                selected->CancelInput();
        }
        else if (cancelOnUnfocused)
            host.CancelInput(false);
        return true;
    };
    UI::UIWindowMapping mapping{{positionScale, positionScale}, positionOffset};
    mapping.acceptUnaddressed = area == nullptr;
    m_input.Dispatch(input, text, window, mapping, deliver, stateChange, [&]
                     { return CanMergeHover(input, host); });
}

void EditorCanvasInput::SetPointerPosition(const Maths::Vector2 position)
{
    m_input.SetPointer(position);
}
}
