#pragma once

#include "InputDef.h"
#include <Math/Vector2.h>
#include <Reflection/Macros.h>
#if !defined(__REFLECTION_PARSER__) && !defined(NLS_INPUT_NO_REFLECTION)
#include "InputTypes.generated.h"
#endif
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace NLS::Input
{
inline constexpr size_t ButtonControlCount = 512;
inline constexpr size_t AxisControlCount = 64;
struct DeviceId
{
    uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
    friend bool operator==(DeviceId, DeviceId) = default;
};

struct WindowId
{
    uint64_t value = 0;
    explicit operator bool() const { return value != 0; }
    friend bool operator==(WindowId, WindowId) = default;
};

ENUM(DeviceKind) : uint8_t { Keyboard, Mouse, Gamepad };
// Which producer delivered an event. The numeric values are part of the replay format's
// validation (InputSerialization rejects anything above the last value), so new kinds are appended
// at the end and the bounds in InputSystem/InputSerialization are widened with them.
enum class IngressKind : uint8_t { Virtual, Legacy, Win32, X11, Cocoa };
enum class InputEventSource : uint8_t { Unspecified, Legacy, Win32, WindowsRawInput, LinuxEvdev, MacHid, X11, Cocoa };
enum class InputEventType : uint8_t
{
    DeviceAdded, DeviceRemoved, ButtonDown, ButtonUp, ButtonRepeat,
    Axis, PointerMove, PointerDelta, Wheel, FocusGained, FocusLost,
    CaptureLost, DeviceReset, Swipe
};
enum class InputEventFlags : uint8_t
{
    None = 0, Resynchronize = 1, PointerWarp = 2, ScreenPosition = 4, FocusReset = 8
};

struct InputEvent
{
    uint64_t sequence = 0;
    double timestamp = -1.0;
    DeviceId device;
    WindowId window;
    InputEventType type = InputEventType::ButtonDown;
    IngressKind ingress = IngressKind::Virtual;
    InputEventSource source = InputEventSource::Unspecified;
    InputEventFlags flags = InputEventFlags::None;
    uint16_t control = 0;
    int32_t scanCode = 0;
    uint32_t modifiers = 0;
    uint32_t logicalKey = 0;
    double x = 0.0;
    double y = 0.0;
    double screenX = 0.0;
    double screenY = 0.0;
    // Main-window image coordinates for pointer events that came from a child/secondary native
    // window. `x/y` stay source-window local for per-view UI dispatch; `hostX/hostY` let global
    // editor systems (camera, drag/drop, hover) share one coordinate space.
    double hostX = 0.0;
    double hostY = 0.0;
    bool hasHostPosition = false;
};

struct DeviceDescriptor
{
    DeviceKind kind = DeviceKind::Keyboard;
    std::string name;
    std::string layout;
    std::string hardwareGuid;
    bool rawPointerMotion = false;
    uint16_t buttonCount = 0;
    uint16_t axisCount = 0;
};

struct KeyIdentity
{
    uint16_t control = 0;
    uint32_t scanCode = 0;
    uint32_t logicalKey = 0;
};

struct DeviceState
{
    DeviceId id;
    DeviceDescriptor descriptor;
    bool connected = false;
    bool synchronized = true;
    bool hasPointerPosition = false;
    bool hasScreenPosition = false;
    std::array<bool, ButtonControlCount> buttons{};
    std::array<bool, ButtonControlCount> pressed{};
    std::array<bool, ButtonControlCount> released{};
    std::array<float, AxisControlCount> axes{};
    Maths::Vector2 position{};
    Maths::Vector2 hostPosition{};
    Maths::Vector2 screenPosition{};
    Maths::Vector2 delta{};
    Maths::Vector2 wheel{};
    bool hasHostPosition = false;
    std::vector<KeyIdentity> keyIdentities;
    std::vector<KeyIdentity> directKeyIdentities; // Legacy/virtual source of an aggregate keyboard.
};

struct GamepadState
{
    DeviceId id;
    bool connected = false;
    bool mapped = false;
    // Mapped controls retain the first 15 button / 6 axis indices. An
    // unmapped joystick exposes its native ordinals without trigger remapping.
    uint16_t buttonCount = 0;
    uint16_t axisCount = 0;
    std::array<bool, ButtonControlCount> buttons{};
    std::array<float, AxisControlCount> axes{};
};

struct WindowState
{
    WindowId id;
    uintptr_t nativeHandle = 0;
    IngressKind ingress = IngressKind::Virtual;
    bool registered = false;
    bool focused = false;
};
}
