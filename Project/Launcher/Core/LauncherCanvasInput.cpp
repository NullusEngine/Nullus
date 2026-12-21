#include "Core/LauncherCanvasInput.h"

#include <Input/InputSystem.h>
#include <UI/Panels/GUIView.h>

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
    if (!m_input.Pointer())
        m_input.SetPointer(viewScale.ToPoints(initialPointer));
    const auto deliver = [&](const UI::UIInputEvent& event)
    {
        if (dispatchUiEvent(event))
        {
            if (event.device == UI::UIInputDevice::Mouse)
                m_consumedPointer = true;
            else if (event.device == UI::UIInputDevice::Keyboard && event.type != UI::UIEventType::KeyUp)
                m_consumedKeyboard = true;
        }
        return true;
    };
    const auto stateChange = [&](Input::InputEventType type, uint64_t)
    {
        if (type != Input::InputEventType::FocusGained)
        {
            view.CancelInput();
            result.redraw = true;
        }
        return true;
    };
    const float scale = 1.0f / viewScale.clientPerPoint;
    UI::UIWindowMapping mapping{{scale, scale}, {}, clientOrigin};
    mapping.allowUnfocusedPointer = false;
    mapping.acceptUnaddressed = true;
    m_input.Dispatch(input, text, window, mapping, deliver, stateChange);
    return result;
}
}
