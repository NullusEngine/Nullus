#include "LinuxJoystick.h"

#include <linux/joystick.h>
#include <linux/input-event-codes.h>

#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <set>

namespace NLS::Platform
{
namespace
{
// A standard gamepad's controls, as the kernel reports them through JSIOCGAXMAP/JSIOCGBTNMAP.
//
// The element order here is what ControllerInput expects (the same 15 button / 6 axis layout the
// XInput and the mapped-gamepad layout produce), so a pad the kernel recognises maps onto it
// without the caller having to know which physical pad it is.
constexpr std::array<uint16_t, AxisCount> kGamepadAxes = {
    ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ
};

constexpr std::array<uint16_t, ButtonCount> kGamepadButtons = {
    BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST,
    BTN_TL, BTN_TR,
    BTN_START, BTN_SELECT,
    BTN_THUMBL, BTN_THUMBR,
    BTN_MODE,
    BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT
};

// The axis value the kernel reports for a stick at rest and at full deflection. The joystick
// interface reports signed 16-bit ranges, so scaling by 32767 puts the rest point at ~0 and the
// extremes at ~+-1 -- the range ControllerInput expects.
constexpr float kAxisScale = 1.0f / 32767.0f;

// How often to look for newly attached pads, in milliseconds. Scanning opens/closes every
// /dev/input/js* node, which is cheap but not free, so it is not done every poll.
constexpr uint64_t kScanIntervalMs = 2000u;

uint64_t NowMilliseconds()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool HasStandardGamepadLayout(const uint8_t* axisMap, size_t axisMapSize,
    const uint16_t* buttonMap, size_t buttonMapSize)
{
    // "Mapped" means the kernel's element map covers every control the engine's gamepad layout
    // names. A pad that only exposes some of them still works (unmapped), but it cannot use the
    // fixed layout, which is exactly the distinction ControllerInput draws.
    if (axisMap == nullptr || buttonMap == nullptr)
        return false;

    for (uint16_t wanted : kGamepadAxes)
    {
        bool found = false;
        for (size_t index = 0u; index < axisMapSize; ++index)
        {
            if (axisMap[index] == wanted)
            {
                found = true;
                break;
            }
        }
        if (!found)
            return false;
    }

    for (uint16_t wanted : kGamepadButtons)
    {
        bool found = false;
        for (size_t index = 0u; index < buttonMapSize; ++index)
        {
            if (buttonMap[index] == wanted)
            {
                found = true;
                break;
            }
        }
        if (!found)
            return false;
    }
    return true;
}
} // namespace

Poller::~Poller()
{
    for (auto& slot : m_slots)
    {
        if (slot.fd >= 0)
            close(slot.fd);
    }
}

bool Poller::HasJoystickSupport() const
{
    return m_probed ? m_support : std::filesystem::exists("/dev/input");
}

void Poller::Poll(std::vector<State>& outSlots)
{
    if (!m_probed)
    {
        m_probed = true;
        m_support = std::filesystem::exists("/dev/input");
        m_nextScan = 0u;
    }

    // Adding a pad means opening a device, which is why the scan is throttled rather than run
    // every poll. Reading an already-open pad is just a non-blocking read.
    const uint64_t now = NowMilliseconds();
    if (now >= m_nextScan)
    {
        Scan();
        m_nextScan = now + kScanIntervalMs;
    }

    for (auto& slot : m_slots)
        ReadSlot(slot);

    outSlots.clear();
    outSlots.reserve(m_slots.size());
    for (const auto& slot : m_slots)
        outSlots.push_back(slot.state);
}

void Poller::Scan()
{
    // Devices are matched by path so a pad that is unplugged and plugged back in keeps its slot.
    std::vector<std::string> paths;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/dev/input", error))
    {
        const std::string name = entry.path().filename().string();
        // js0, js1, ... -- the joystick interface, not the evdev event nodes.
        if (name.size() > 2u && name.rfind("js", 0u) == 0u
            && name.find_first_not_of("0123456789", 2u) == std::string::npos)
        {
            paths.push_back(entry.path().string());
        }
    }

    // Drop slots whose device is gone.
    for (auto& slot : m_slots)
    {
        if (std::find(paths.begin(), paths.end(), slot.path) == paths.end())
        {
            if (slot.fd >= 0)
                close(slot.fd);
            slot.fd = -1;
            slot.state = State{};
            slot.state.connected = false;
        }
    }

    // Open devices that are not open yet.
    for (const auto& path : paths)
    {
        const bool known = std::any_of(m_slots.begin(), m_slots.end(),
            [&path](const Slot& slot) { return slot.path == path; });
        if (known)
            continue;

        const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd < 0)
            continue;

        Slot slot{};
        slot.fd = fd;
        slot.path = path;
        slot.state.connected = true;

        // Name: JSIOCGNAME needs a buffer and its ioctl encodes the length, so the size is fixed
        // rather than a pointer argument.
        char nameBuffer[128]{};
        if (ioctl(fd, JSIOCGNAME(sizeof(nameBuffer)), nameBuffer) >= 0)
        {
            nameBuffer[sizeof(nameBuffer) - 1u] = '\0';
            slot.state.name = nameBuffer;
        }
        if (slot.state.name.empty())
            slot.state.name = "Joystick";

        // Axis/button maps decide whether the pad can use the fixed gamepad layout.
        std::array<uint8_t, ABS_CNT> axisMap{};
        std::array<uint16_t, KEY_MAX - BTN_MISC + 1> buttonMap{};
        const bool haveMaps = ioctl(fd, JSIOCGAXMAP, axisMap.data()) >= 0
            && ioctl(fd, JSIOCGBTNMAP, buttonMap.data()) >= 0;
        slot.state.mapped = haveMaps
            && HasStandardGamepadLayout(axisMap.data(), axisMap.size(),
                buttonMap.data(), buttonMap.size());

        // The guid is not exposed by this interface; the device name is what the engine shows and
        // the path is the stable identity, so the path stands in for the guid.
        slot.state.hardwareGuid = path;

        m_slots.push_back(std::move(slot));
    }

    // Slots must stay contiguous from 0 for ControllerInput's slot indexing, so empty slots are
    // reported rather than compacted: a pad at slot 1 must not become slot 0 when slot 0 is empty.
    while (m_slots.size() < MaxSlots)
    {
        Slot placeholder{};
        placeholder.state.connected = false;
        m_slots.push_back(std::move(placeholder));
    }
}

void Poller::ReadSlot(Slot& slot)
{
    if (slot.fd < 0)
    {
        slot.state.connected = false;
        return;
    }

    // Drain what the kernel has queued; the last event for each control wins.
    for (;;)
    {
        js_event event{};
        const ssize_t read = ::read(slot.fd, &event, sizeof(event));
        if (read < static_cast<ssize_t>(sizeof(event)))
        {
            if (read < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
            {
                // The device went away mid-read. Report it disconnected rather than throwing from a
                // poll path.
                close(slot.fd);
                slot.fd = -1;
                slot.state = State{};
                return;
            }
            break;
        }

        // JS_EVENT_INIT carries the state at open time: it is applied rather than skipped so a pad
        // that is already deflected when the engine starts reports that position.
        const uint8_t type = event.type & static_cast<uint8_t>(~JS_EVENT_INIT);
        if (type == JS_EVENT_AXIS && event.number < AxisCount)
        {
            const float value = static_cast<float>(event.value) * kAxisScale;
            // The engine's stick axes are y-down; the kernel's ABS_Y points up. Inverting here keeps
            // "stick forward" meaning the same thing it does on the XInput path.
            slot.state.axes[event.number] = event.number == 1u ? -value : value;
        }
        else if (type == JS_EVENT_BUTTON && event.number < ButtonCount)
        {
            slot.state.buttons[event.number] = event.value != 0 ? 1u : 0u;
        }
    }
}

} // namespace NLS::Platform
