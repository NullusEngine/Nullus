#pragma once
#include "PhysicalInputDevices.h"
// Key mapping is native on every platform now: Win32KeyMapping / ToUnicodeEx on Windows,
// LinuxKeyMapping / XLookupString on Linux, CocoaKeyMapping / AppKit virtual keycodes on macOS.
// No third-party windowing header is needed here.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include "Win32/Win32KeyMapping.h"
#endif
#if defined(__linux__)
#include <X11/Xlib.h>
// XLookupString is declared in Xutil.h, not Xlib.h; without this include the logical-key branch
// fails to compile on Linux.
#include <X11/Xutil.h>
#include "Windowing/Backends/X11/X11Window.h"
// evdev KEY_* -> engine key code, the Linux counterpart of Win32KeyMapping.
#include "Windowing/Inputs/Linux/LinuxKeyMapping.h"
#endif
#if defined(__APPLE__)
// AppKit virtual keycode -> engine key code, the macOS counterpart of Win32KeyMapping. Plain C++:
// the keycode table is integer constants, so no AppKit header is needed here.
#include "Windowing/Inputs/Cocoa/CocoaKeyMapping.h"
#endif
#include <algorithm>
#include <array>
#include <unordered_map>

namespace NLS::Windowing
{
inline bool KeyControl(int key)
{
    return key == 32 || key == 39 || (key >= 44 && key <= 57) || key == 59 || key == 61 ||
        (key >= 65 && key <= 93) || key == 96 || key == 161 || key == 162 ||
        (key >= 256 && key <= 269) || (key >= 280 && key <= 284) || (key >= 290 && key <= 314) ||
        (key >= 320 && key <= 336) || (key >= 340 && key <= 348);
}
inline int HidKey(uint32_t usage)
{
    if (usage >= 4 && usage <= 29) return 65 + int(usage - 4);
    if (usage >= 30 && usage <= 38) return 49 + int(usage - 30);
    if (usage >= 58 && usage <= 69) return 290 + int(usage - 58);
    if (usage >= 104 && usage <= 115) return 302 + int(usage - 104);
    if (usage >= 89 && usage <= 97) return 321 + int(usage - 89);
    if (usage >= 224 && usage <= 231) return std::array<int,8>{341,340,342,343,345,344,346,347}[usage-224];
    switch (usage)
    {
    case 39:return 48; case 40:return 257; case 41:return 256; case 42:return 259; case 43:return 258; case 44:return 32;
    case 45:return 45;case 46:return 61;case 47:return 91;case 48:return 93;case 49:return 92;case 50:return 162;
    case 51:return 59;case 52:return 39;case 53:return 96;case 54:return 44;case 55:return 46;case 56:return 47;
    case 57:return 280;case 70:return 283;case 71:return 281;case 72:return 284;case 73:return 260;case 74:return 268;
    case 75:return 266;case 76:return 261;case 77:return 269;case 78:return 267;case 79:return 262;case 80:return 263;
    case 81:return 264;case 82:return 265;case 83:return 282;case 84:return 331;case 85:return 332;case 86:return 333;
    case 87:return 334;case 88:return 335;case 98:return 320;case 99:return 330;case 100:return 161;case 101:return 348;case 103:return 336;
    default:return -1;
    }
}
inline uint32_t LogicalKey(int key, int scan)
{
#ifdef _WIN32
    // S1: derive the printable character from Win32 directly instead of a library lookup (which
    // resolves a key+scancode to a layout-dependent name string). ToUnicodeEx is the same source
    // that library uses on this platform.
    //
    // `scan` arrives as the packed form (bit 0x100 marks an extended key), which maps onto the
    // E0 prefix that MapVirtualKeyExW expects.
    if (key < 0)
        return 0;
    const UINT nativeScan = (scan & 0x100) ? (0xe000u | (scan & 0xffu)) : static_cast<UINT>(scan & 0xff);
    const UINT virtualKey = MapVirtualKeyExW(nativeScan, MAPVK_VSC_TO_VK_EX, GetKeyboardLayout(0));
    if (!virtualKey)
        return 0;

    wchar_t buffer[8]{};
    const int produced = ToUnicodeEx(static_cast<UINT>(virtualKey), nativeScan, nullptr,
        buffer, static_cast<int>(sizeof(buffer) / sizeof(buffer[0])), 0, GetKeyboardLayout(0));
    if (produced <= 0)
        return 0;

    const wchar_t first = buffer[0];
    if (first < 0x20 || first == 0x7f)
        return 0;
    if (first >= 0xd800 && first <= 0xdfff)
    {
        // A surrogate pair: combine it when the second unit was produced too.
        if (produced >= 2 && buffer[1] >= 0xdc00 && buffer[1] <= 0xdfff)
        {
            return 0x10000u + ((static_cast<uint32_t>(first) - 0xd800u) << 10)
                + (static_cast<uint32_t>(buffer[1]) - 0xdc00u);
        }
        return 0;
    }
    return static_cast<uint32_t>(first);
#elif defined(__linux__)
    // X11: the printable character for a key+keycode is what XLookupString answers, which is the
    // same source the platform uses. The engine needs this only for its logical-key path
    // (shortcut display), so a failure to resolve means "no printable character", not an error.
    //
    // No Display argument is exposed here, so this uses the backend's shared connection. That is
    // also why this branch is only compiled on Linux: it keeps PhysicalInputCommon free of a
    // platform connection parameter while still not reaching into a library for a window it no longer
    // owns.
    Display* display = static_cast<Display*>(NLS::Platform::GetSharedConnection());
    if (display == nullptr || scan <= 0)
        return 0;

    // XLookupString needs a key event; only the keycode and the effective modifiers matter for
    // resolving the character, so an otherwise empty event is enough.
    XKeyEvent event{};
    event.display = display;
    event.keycode = static_cast<unsigned char>(scan);
    event.state = 0u;
    char buffer[8]{};
    const int produced = XLookupString(&event, buffer, static_cast<int>(sizeof(buffer)), nullptr, nullptr);
    if (produced <= 0)
        return 0;
    const unsigned char first = static_cast<unsigned char>(buffer[0]);
    if (first < 0x20 || first == 0x7f)
        return 0;
    // Multi-byte UTF-8 input is reported as a Character event by the backend instead; here only a
    // single printable code point is meaningful.
    if (produced > 1 && (first & 0x80) != 0)
        return 0;
    return static_cast<uint32_t>(first);
#elif defined(__APPLE__)
    // macOS: AppKit does not expose a "logical key for a virtual keycode" query, and the character
    // a key produces is already delivered separately as a Character event by the Cocoa backend. The
    // engine uses logicalKey only for shortcut display, so returning 0 here means "no printable
    // character" -- the same answer the Linux branch gives when XLookupString finds none.
    (void)key;
    (void)scan;
    return 0;
#else
    // No platform with a native key map: there is no character to resolve.
    (void)key;
    (void)scan;
    return 0;
#endif
}
struct PhysicalState
{
    Input::InputSystem& system;
    PhysicalInputDevices::WindowQuery window;
    PhysicalInputDevices::EventSink sink;
    PhysicalInputStatus status;
    Input::InputEventSource source;
    std::unordered_map<uintptr_t, Input::DeviceId> devices;
    std::unordered_map<uint64_t, std::array<bool,Input::ButtonControlCount>> held;
    std::array<int,512> scanKeys{};
    PhysicalState(Input::InputSystem& input, PhysicalInputDevices::WindowQuery query, PhysicalInputDevices::EventSink output, Input::InputEventSource origin)
        : system(input), window(std::move(query)), sink(std::move(output)), source(origin)
    {
        scanKeys.fill(-1);
        for (int key = 32; key <= 348; ++key) if (KeyControl(key))
        {
#ifdef _WIN32
            // S1: the scan-code table is Nullus-owned now (Win32KeyMapping), so this no longer needs
            // a library initialisation to have run, and no longer keeps it in the link closure.
            const int scan = static_cast<int>(NLS::Platform::ScanCodeFromKey(static_cast<int16_t>(key)));
#elif defined(__linux__)
            // Linux: the table is indexed by the raw evdev KEY_* code the kernel reports, so the
            // reverse lookup answers in the same number space PhysicalInputLinux reads from.
            const int scan = static_cast<int>(NLS::Platform::EvdevCodeFromKey(static_cast<int16_t>(key)));
#elif defined(__APPLE__)
            // macOS: the reverse lookup answers in AppKit's virtual keycode space, which is what
            // PhysicalInputMac receives through IOHID and what the Cocoa window backend reports.
            const int scan = static_cast<int>(NLS::Platform::CocoaKeycodeFromKey(static_cast<int16_t>(key)));
#else
            const int scan = -1;
#endif
            if (scan >= 0 && scan < int(scanKeys.size())) scanKeys[scan] = key;
        }
    }
    Input::DeviceId Add(uintptr_t token, Input::DeviceKind kind, std::string name, std::string guid)
    {
        if (const auto it = devices.find(token); it != devices.end()) return it->second;
        auto id = system.RegisterDevice({kind, std::move(name), kind == Input::DeviceKind::Keyboard ? "Keyboard" : "Mouse",
            std::move(guid), kind == Input::DeviceKind::Mouse, static_cast<uint16_t>(kind == Input::DeviceKind::Keyboard ? Input::ButtonControlCount : 8), 0});
        devices.emplace(token, id); held.emplace(id.value, std::array<bool,Input::ButtonControlCount>{}); return id;
    }
    void Remove(uintptr_t token)
    { if (auto it = devices.find(token); it != devices.end()) { held.erase(it->second.value); system.RemoveDevice(it->second); devices.erase(it); } }
    void Clear()
    { for (const auto& [token,id] : devices) system.RemoveDevice(id); devices.clear(); held.clear(); status.keyboard = status.mouse = false; }
    void Reset(Input::DeviceKind kind)
    { Input::InputEvent event; event.type = Input::InputEventType::DeviceReset; event.device = kind == Input::DeviceKind::Keyboard ? system.GetKeyboard() : system.GetMouse(); system.SubmitEvent(event); }
    void Send(Input::InputEvent event)
    {
        const auto* device = system.FindDevice(event.device); if (!device || !device->connected) return;
        event.window = window(device->descriptor.kind); event.source = source;
        if (!event.window)
        {
            if (event.type != Input::InputEventType::ButtonUp || !system.IsButtonDown(event.device, event.control)) return;
            event.flags = Input::InputEventFlags::Resynchronize;
        }
        if (const auto* target = system.GetWindowState(event.window)) event.ingress = target->ingress;
        if (device->descriptor.kind == Input::DeviceKind::Keyboard)
            event.logicalKey = LogicalKey(event.control, event.scanCode);
        if (sink) sink(event); else system.SubmitEvent(event);
    }
    void Button(Input::DeviceId id, uint16_t control, bool down, int scan = 0)
    {
        if (control >= Input::ButtonControlCount) return;
        auto key = held.find(id.value); if (key == held.end()) return;
        const bool previous = key->second[control]; key->second[control] = down;
        const auto* device = system.FindDevice(id);
        if (previous == down && (!down || !device || device->descriptor.kind == Input::DeviceKind::Mouse)) return;
        Input::InputEvent event; event.device = id; event.control = control; event.scanCode = scan;
        event.type = down ? (previous ? Input::InputEventType::ButtonRepeat : Input::InputEventType::ButtonDown) : Input::InputEventType::ButtonUp;
        Send(event);
    }
    void Motion(Input::DeviceId id, Input::InputEventType type, double x, double y)
    { if (x || y) { Input::InputEvent event; event.device = id; event.type = type; event.x = x; event.y = y; Send(event); } }
};
}
