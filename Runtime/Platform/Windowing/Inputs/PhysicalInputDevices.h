#pragma once
#include "PlatformDef.h"
#include <Input/InputSystem.h>
#include <functional>
#include <memory>

namespace NLS::Windowing
{
struct PhysicalInputStatus
{
    bool keyboard = false, mouse = false;
    std::string diagnostic;
};
// Native device identities inside the existing host collector. Legacy window
// messages continue to ImGui; the host selects one core ingress per device kind.
class NLS_PLATFORM_API PhysicalInputDevices final
{
public:
    using WindowQuery = std::function<Input::WindowId(Input::DeviceKind)>;
    using EventSink = std::function<void(Input::InputEvent)>;
    PhysicalInputDevices(Input::InputSystem& system, WindowQuery window, EventSink sink = {});
    ~PhysicalInputDevices();
    bool Start(uintptr_t mainWindow);
    void Stop();
    void PreparePoll();
    void Poll();
    const PhysicalInputStatus& GetStatus() const;
#ifdef _WIN32
    void HandleMessage(unsigned int message, uintptr_t wparam, intptr_t lparam);
#endif
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
