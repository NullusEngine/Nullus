#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include "PhysicalInputCommon.h"

namespace NLS::Windowing
{
namespace
{
std::string Utf8(const std::wstring& value)
{
    const int length = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    std::string result(length, '\0');
    if (length) WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), result.data(), length, nullptr, nullptr);
    return result;
}
void* NativeOwner = nullptr;
}
struct PhysicalInputDevices::Impl : PhysicalState
{
    HWND target = nullptr;
    std::vector<std::byte> packet;
    std::vector<RAWINPUTDEVICE> registrations;
    std::unordered_map<uint64_t, Maths::Vector2> absolutePositions;
    Impl(Input::InputSystem& input, WindowQuery query, EventSink sink) : PhysicalState(input, std::move(query), std::move(sink), Input::InputEventSource::WindowsRawInput) { packet.reserve(512); }
    Input::DeviceId Discover(HANDLE device, DWORD hint = RIM_TYPEHID)
    {
        if (!device && hint != RIM_TYPEHID)
        {
            const auto kind = hint == RIM_TYPEKEYBOARD ? Input::DeviceKind::Keyboard : Input::DeviceKind::Mouse;
            return Add(~uintptr_t{0} - hint, kind, kind == Input::DeviceKind::Keyboard ? "Injected Keyboard" : "Injected Mouse",
                kind == Input::DeviceKind::Keyboard ? "win32:injected-keyboard" : "win32:injected-mouse");
        }
        const auto token = reinterpret_cast<uintptr_t>(device);
        if (const auto it = devices.find(token); it != devices.end()) return it->second;
        RID_DEVICE_INFO info{}; info.cbSize = sizeof(info); UINT length = sizeof(info);
        if (GetRawInputDeviceInfoW(device, RIDI_DEVICEINFO, &info, &length) == UINT(-1) ||
            (info.dwType != RIM_TYPEKEYBOARD && info.dwType != RIM_TYPEMOUSE)) return {};
        UINT units = 0; GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, nullptr, &units);
        std::wstring path(units, L'\0');
        if (units && GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, path.data(), &units) == UINT(-1)) path.clear();
        while (!path.empty() && !path.back()) path.pop_back();
        const auto kind = info.dwType == RIM_TYPEKEYBOARD ? Input::DeviceKind::Keyboard : Input::DeviceKind::Mouse;
        return Add(token, kind, kind == Input::DeviceKind::Keyboard ? "Physical Keyboard" : "Physical Mouse", "win32:" + Utf8(path));
    }
};
PhysicalInputDevices::PhysicalInputDevices(Input::InputSystem& system, WindowQuery query, EventSink sink) : m_impl(std::make_unique<Impl>(system, std::move(query), std::move(sink))) {}
PhysicalInputDevices::~PhysicalInputDevices() { Stop(); }
const PhysicalInputStatus& PhysicalInputDevices::GetStatus() const { return m_impl->status; }
bool PhysicalInputDevices::Start(uintptr_t mainWindow)
{
    auto& p = *m_impl; if (p.target) return true;
    if (NativeOwner && NativeOwner != &p) { p.status.diagnostic = "Another host owns physical input in this process"; return false; }
    auto hwnd = reinterpret_cast<HWND>(mainWindow);
    RAWINPUTDEVICE registrations[2]{{1,6,RIDEV_DEVNOTIFY,hwnd},{1,2,RIDEV_DEVNOTIFY,hwnd}};
    if (!hwnd || !RegisterRawInputDevices(registrations, 2, sizeof(RAWINPUTDEVICE)))
    { p.status.diagnostic = "Cannot register Windows Raw Input"; return false; }
    p.target = hwnd; NativeOwner = &p; p.status = {true, true, {}};
    p.Reset(Input::DeviceKind::Keyboard); p.Reset(Input::DeviceKind::Mouse);
    UINT count = 0; GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST));
    std::vector<RAWINPUTDEVICELIST> devices(count);
    if (GetRawInputDeviceList(devices.data(), &count, sizeof(RAWINPUTDEVICELIST)) != UINT(-1))
        for (UINT i = 0; i < count; ++i) if (devices[i].dwType != RIM_TYPEHID) p.Discover(devices[i].hDevice);
    return true;
}
void PhysicalInputDevices::Stop()
{
    auto& p = *m_impl;
    if (p.target && NativeOwner == &p)
    {
        UINT count = 0; GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE));
        p.registrations.resize(count);
        if (GetRegisteredRawInputDevices(p.registrations.data(), &count, sizeof(RAWINPUTDEVICE)) != UINT(-1))
            for (UINT i = 0; i < count; ++i)
            {
                const auto& entry = p.registrations[i];
                if (entry.usUsagePage == 1 && (entry.usUsage == 6 || entry.usUsage == 2) && entry.hwndTarget == p.target && (entry.dwFlags & RIDEV_DEVNOTIFY))
                { RAWINPUTDEVICE remove{1,entry.usUsage,RIDEV_REMOVE,nullptr}; RegisterRawInputDevices(&remove, 1, sizeof(remove)); }
            }
        NativeOwner = nullptr;
    }
    p.target = nullptr; p.Clear();
}
void PhysicalInputDevices::Poll()
{
    auto& p = *m_impl; if (!p.target) return;
    UINT count = 0; if (GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE)) == UINT(-1)) return;
    p.registrations.resize(count);
    if (GetRegisteredRawInputDevices(p.registrations.data(), &count, sizeof(RAWINPUTDEVICE)) == UINT(-1)) return;
    bool keyboard = false, mouse = false, haveKeyboard = false, haveMouse = false;
    for (UINT i = 0; i < count; ++i)
    {
        const auto& entry = p.registrations[i]; if (entry.usUsagePage != 1 || (entry.usUsage != 6 && entry.usUsage != 2)) continue;
        const bool owned = std::any_of(p.system.GetWindows().begin(), p.system.GetWindows().end(), [&](const auto& window)
        { return window.registered && window.nativeHandle == reinterpret_cast<uintptr_t>(entry.hwndTarget); });
        if (entry.usUsage == 6) { haveKeyboard = true; keyboard = owned; }
        else { haveMouse = true; mouse = owned; }
    }
    // Raw-mouse registration is temporarily changed during cursor capture.
    // Restore missing registrations, but never replace another host's target.
    if (!haveKeyboard) { RAWINPUTDEVICE entry{1,6,RIDEV_DEVNOTIFY,p.target}; keyboard = RegisterRawInputDevices(&entry,1,sizeof(entry)) != FALSE; }
    if (!haveMouse) { RAWINPUTDEVICE entry{1,2,RIDEV_DEVNOTIFY,p.target}; mouse = RegisterRawInputDevices(&entry,1,sizeof(entry)) != FALSE; }
    p.status.keyboard = keyboard; p.status.mouse = mouse;
    if (!keyboard || !mouse) p.status.diagnostic = "Raw Input registration belongs to another component; legacy input remains active for that kind";
    else p.status.diagnostic.clear();
}
void PhysicalInputDevices::PreparePoll() { Poll(); }
void PhysicalInputDevices::HandleMessage(unsigned int message, uintptr_t wparam, intptr_t lparam)
{
    auto& p = *m_impl; if (!p.target) return;
    if (message == WM_INPUT_DEVICE_CHANGE)
    {
        if (wparam == GIDC_REMOVAL)
        {
            if (auto it = p.devices.find(static_cast<uintptr_t>(lparam)); it != p.devices.end()) p.absolutePositions.erase(it->second.value);
            p.Remove(static_cast<uintptr_t>(lparam));
        }
        else p.Discover(reinterpret_cast<HANDLE>(lparam));
        return;
    }
    if (message == WM_KILLFOCUS) { p.absolutePositions.clear(); return; }
    if (message != WM_INPUT) return;
    UINT length = 0;
    const auto handle = reinterpret_cast<HRAWINPUT>(lparam);
    if (GetRawInputData(handle, RID_INPUT, nullptr, &length, sizeof(RAWINPUTHEADER)) == UINT(-1) || length < sizeof(RAWINPUTHEADER)) return;
    p.packet.resize(length);
    if (GetRawInputData(handle, RID_INPUT, p.packet.data(), &length, sizeof(RAWINPUTHEADER)) == UINT(-1)) return;
    const auto& raw = *reinterpret_cast<const RAWINPUT*>(p.packet.data());
    if (raw.header.dwSize > length ||
        (raw.header.dwType == RIM_TYPEKEYBOARD && length < sizeof(RAWINPUTHEADER) + sizeof(RAWKEYBOARD)) ||
        (raw.header.dwType == RIM_TYPEMOUSE && length < sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE))) return;
    const auto id = p.Discover(raw.header.hDevice, raw.header.dwType); if (!id) return;
    if (raw.header.dwType == RIM_TYPEKEYBOARD)
    {
        const auto& keyboard = raw.data.keyboard;
        UINT nativeScan = keyboard.MakeCode;
        if (!nativeScan) nativeScan = MapVirtualKeyW(keyboard.VKey, MAPVK_VK_TO_VSC_EX);
        int scan = int(nativeScan & 0xffu) | (((keyboard.Flags & RI_KEY_E0) || (nativeScan & 0xff00u) == 0xe000u) ? 0x100 : 0);
        if (scan < 0 || scan >= int(p.scanKeys.size()) || p.scanKeys[scan] < 0 || keyboard.VKey == 255) return;
        p.Button(id, static_cast<uint16_t>(p.scanKeys[scan]), (keyboard.Flags & RI_KEY_BREAK) == 0, scan);
    }
    else if (raw.header.dwType == RIM_TYPEMOUSE)
    {
        const auto& mouse = raw.data.mouse;
        const bool swap = GetSystemMetrics(SM_SWAPBUTTON) != 0;
        const uint16_t buttons[5]{uint16_t(swap ? 1 : 0),uint16_t(swap ? 0 : 1),2,3,4};
        const USHORT down[5]{RI_MOUSE_LEFT_BUTTON_DOWN,RI_MOUSE_RIGHT_BUTTON_DOWN,RI_MOUSE_MIDDLE_BUTTON_DOWN,RI_MOUSE_BUTTON_4_DOWN,RI_MOUSE_BUTTON_5_DOWN};
        const USHORT up[5]{RI_MOUSE_LEFT_BUTTON_UP,RI_MOUSE_RIGHT_BUTTON_UP,RI_MOUSE_MIDDLE_BUTTON_UP,RI_MOUSE_BUTTON_4_UP,RI_MOUSE_BUTTON_5_UP};
        for (int i = 0; i < 5; ++i) if (mouse.usButtonFlags & down[i]) p.Button(id, buttons[i], true);
        if (!(mouse.usFlags & MOUSE_MOVE_ABSOLUTE))
        { p.absolutePositions.erase(id.value); p.Motion(id, Input::InputEventType::PointerDelta, mouse.lLastX, mouse.lLastY); }
        else
        {
            const bool desktop = (mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
            const Maths::Vector2 point{float((desktop ? GetSystemMetrics(SM_XVIRTUALSCREEN) : 0) +
                double(mouse.lLastX) * ((desktop ? GetSystemMetrics(SM_CXVIRTUALSCREEN) : GetSystemMetrics(SM_CXSCREEN)) - 1) / 65535.0),
                float((desktop ? GetSystemMetrics(SM_YVIRTUALSCREEN) : 0) +
                double(mouse.lLastY) * ((desktop ? GetSystemMetrics(SM_CYVIRTUALSCREEN) : GetSystemMetrics(SM_CYSCREEN)) - 1) / 65535.0)};
            if (p.window(Input::DeviceKind::Mouse))
            {
                if (auto previous = p.absolutePositions.find(id.value); previous != p.absolutePositions.end())
                    p.Motion(id, Input::InputEventType::PointerDelta, point.x - previous->second.x, point.y - previous->second.y);
                p.absolutePositions[id.value] = point;
            }
            else p.absolutePositions.erase(id.value);
        }
        if (mouse.usButtonFlags & RI_MOUSE_WHEEL) p.Motion(id, Input::InputEventType::Wheel, 0, double(static_cast<SHORT>(mouse.usButtonData)) / WHEEL_DELTA);
        if (mouse.usButtonFlags & RI_MOUSE_HWHEEL) p.Motion(id, Input::InputEventType::Wheel, double(static_cast<SHORT>(mouse.usButtonData)) / WHEEL_DELTA, 0);
        for (int i = 0; i < 5; ++i) if (mouse.usButtonFlags & up[i]) p.Button(id, buttons[i], false);
    }
}
}
#endif
