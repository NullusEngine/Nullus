#pragma once
#include <Input/InputTypes.h>

namespace NLS::Windowing
{
// A missed release in a focused window is a control transition, not a global
// focus reset. Keeping the window also preserves other held controls/actions.
inline Input::InputEvent MakeReconciledButtonRelease(Input::DeviceId device,
    Input::WindowId window, uint16_t control, int scanCode = 0,
    Input::IngressKind ingress = Input::IngressKind::Legacy)
{
    Input::InputEvent event;
    event.type = Input::InputEventType::ButtonUp;
    event.device = device;
    event.window = window;
    event.control = control;
    event.scanCode = scanCode;
    event.flags = Input::InputEventFlags::Resynchronize;
    event.ingress = ingress;
    return event;
}
}
