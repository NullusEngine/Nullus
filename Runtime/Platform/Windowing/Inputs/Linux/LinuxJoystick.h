#pragma once
#include "PlatformDef.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Linux joystick backend.
//
// What this replaces
// ------------------
// Linux used to read gamepads through a library joystick API (present, gamepad-state,
// ...), which kept those symbols in the Platform library's import list even after the window and
// input paths went native. Linux has its own joystick interface in <linux/joystick.h>, so the pads
// can be read directly.
//
// Why not evdev (the path PhysicalInputLinux uses for keyboards and mice)
// -----------------------------------------------------------------------
// evdev delivers keys and relative motion for HID devices, but a gamepad's identity -- which axis is
// the left stick, which button is the face button -- is exactly what the joystick API's
// JSIOCGAXMAP/JSIOCGBTNMAP describe. Reading pads through evdev would mean re-deriving that mapping
// from raw ABS_/BTN_ codes, which is what this abstraction already gets from the kernel.

namespace NLS::Platform
{
// The controller layout ControllerInput expects: 15 buttons and 6 axes, matching the
// "mapped gamepad" shape. A pad that reports fewer is padded; a pad that reports more is truncated.
inline constexpr size_t ButtonCount = 15u;
inline constexpr size_t AxisCount = 6u;
inline constexpr size_t MaxSlots = 16u;

struct State
{
    bool connected = false;
    // Padded/truncated to the arrays below.
    std::array<unsigned char, ButtonCount> buttons{};
    std::array<float, AxisCount> axes{};
    std::string name;
    std::string hardwareGuid;
    // True when the device's axis/button maps identify it as a standard gamepad layout.
    bool mapped = false;
};

// One poll over /dev/input/js*. Slots are stable while a device stays connected; a slot whose device
// disappears reports connected=false for that poll so ControllerInput can disconnect it.
//
// The first call opens the devices; later calls only read. No-throw: a missing /dev/input/js*
// directory means "no joysticks", which is a normal headless/CI case, not an error.
class NLS_PLATFORM_API Poller
{
public:
    Poller() = default;
    ~Poller();

    Poller(const Poller&) = delete;
    Poller& operator=(const Poller&) = delete;

    // Fills `outSlots` with the state of every slot, up to MaxSlots entries. Slots without a device
    // are present with connected=false so the caller can disconnect them.
    void Poll(std::vector<State>& outSlots);

    // True when this process may open joystick devices (the directory exists). Exposed so a caller
    // can distinguish "no pads attached" from "no joystick support".
    [[nodiscard]] bool HasJoystickSupport() const;

private:
    struct Slot
    {
        int fd = -1;
        std::string path;
        State state;
    };

    void Scan();
    void ReadSlot(Slot& slot);

    std::vector<Slot> m_slots;
    uint64_t m_nextScan = 0u;
    bool m_support = false;
    bool m_probed = false;
};
} // namespace NLS::Platform
