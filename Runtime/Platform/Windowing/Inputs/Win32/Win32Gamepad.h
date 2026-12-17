#pragma once
#include "PlatformDef.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace NLS::Platform
{
// S1: a native XInput gamepad backend.
//
// Why XInput rather than DirectInput or Raw Input
// ----------------------------------------------
// The consumer (`PlatformInputBackend::PollDevices`) reads a slot-indexed array of button states and
// axis values, and `ControllerInput::Update` requires EXACTLY 15 buttons and 6 axes when the device
// reports as a "mapped gamepad" (ControllerInput.cpp:11). That is the standard gamepad layout, which is
// itself the XInput layout:
//
//   buttons 0..14 = A, B, X, Y, LB, RB, Back, Start, Guide, LS, RS, Up, Right, Down, Left
//   axes 0..5    = LS X, LS Y, RS X, RS Y, LT, RT
//
// XInput provides exactly those, normalized, with no HID descriptor parsing. DirectInput would need
// a full HID report parser to reach parity; Raw Input would too. XInput is therefore the smallest
// change that preserves the existing consumer's expectations.
//
// What this does NOT do yet: rumble, touchpads, >4 players, non-XInput DInput devices, hot-plug
// notifications. Treating them as absent rather than
// pretending they work is deliberate.

inline constexpr uint32_t MaxGamepads = 4u;
// The contract ControllerInput expects for `mapped == true`.
inline constexpr uint32_t GamepadButtonCount = 15u;
inline constexpr uint32_t GamepadAxisCount = 6u;

enum class GamepadButton : uint8_t
{
    A = 0, B = 1, X = 2, Y = 3,
    LeftBumper = 4, RightBumper = 5,
    Back = 6, Start = 7, Guide = 8,
    LeftStick = 9, RightStick = 10,
    DpadUp = 11, DpadRight = 12, DpadDown = 13, DpadLeft = 14,
};

enum class GamepadAxis : uint8_t
{
    LeftStickX = 0, LeftStickY = 1,
    RightStickX = 2, RightStickY = 3,
    LeftTrigger = 4, RightTrigger = 5,
};

// One sampled gamepad.
struct GamepadState
{
    bool connected = false;
    // The XInput user index (0..3), stable while the device stays connected.
    uint32_t slot = 0u;
    // Human-readable controller type, e.g. "Xbox 360 Controller".
    std::string name;
    // Stable identity across frames, so a reconnect is distinguishable from a different pad.
    std::string hardwareGuid;
    std::array<uint8_t, GamepadButtonCount> buttons{};
    // Sticks in [-1,1]; triggers in [0,1] -- this is the layout ControllerInput normalizes for
    // indices >= 4 (ControllerInput.cpp:38 maps them to [0,1] again, so raw XInput trigger values
    // (0..255) must be converted here, not passed through).
    std::array<float, GamepadAxisCount> axes{};
};

// Sample every XInput slot. Slots that are not connected report `connected == false`.
//
// Pure with respect to engine types: it returns plain data, so the mapping from XInput's bitmask
// and trigger ranges to the 15/6 layout is testable without a physical pad.
NLS_PLATFORM_API std::array<GamepadState, MaxGamepads> PollGamepads();

// Convert an XInput trigger byte (0..255) to the normalized [0,1] value the axis layout expects.
NLS_PLATFORM_API float NormalizeTrigger(uint8_t value);

// Convert an XInput thumbstick short (-32768..32767) to [-1,1], correctly handling the asymmetric
// negative range (-32768) which a naive divide-by-32767 would push past -1.
NLS_PLATFORM_API float NormalizeThumbstick(int16_t value);

// Convert XInput's button bitmask into the 15-entry layout. Exposed so the bit-to-index mapping is
// assertable directly rather than only observable through a real controller.
NLS_PLATFORM_API std::array<uint8_t, GamepadButtonCount> MapButtonMask(uint16_t xinputButtons);

// A stable identity string for a slot, so ControllerInput's reconnect detection works. XInput has
// no GUID, so the identity is derived from the capability flags plus the slot index -- stable for
// the lifetime of one controller in one slot, which is what the consumer needs.
NLS_PLATFORM_API std::string MakeHardwareGuid(uint32_t slot, uint32_t capabilityFlags);

} // namespace NLS::Platform
