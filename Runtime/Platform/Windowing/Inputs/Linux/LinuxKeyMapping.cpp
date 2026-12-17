#include "LinuxKeyMapping.h"

#include "Input/NlsKeyCode.h"

#include <linux/input-event-codes.h>

namespace NLS::Platform
{
namespace
{
KeyCodeToKeyTable BuildTable()
{
    using namespace NLS::Platform;

    KeyCodeToKeyTable table{};
    table.fill(static_cast<int16_t>(Unknown));

    auto set = [&table](uint32_t code, int16_t key)
    {
        if (code < table.size())
            table[code] = key;
    };

    // --- number row ---
    set(KEY_1, Key1); set(KEY_2, Key2); set(KEY_3, Key3); set(KEY_4, Key4);
    set(KEY_5, Key5); set(KEY_6, Key6); set(KEY_7, Key7); set(KEY_8, Key8);
    set(KEY_9, Key9); set(KEY_0, Key0);

    // --- letters ---
    set(KEY_A, A); set(KEY_B, B); set(KEY_C, C); set(KEY_D, D);
    set(KEY_E, E); set(KEY_F, F); set(KEY_G, G); set(KEY_H, H);
    set(KEY_I, I); set(KEY_J, J); set(KEY_K, K); set(KEY_L, L);
    set(KEY_M, M); set(KEY_N, N); set(KEY_O, O); set(KEY_P, P);
    set(KEY_Q, Q); set(KEY_R, R); set(KEY_S, S); set(KEY_T, T);
    set(KEY_U, U); set(KEY_V, V); set(KEY_W, W); set(KEY_X, X);
    set(KEY_Y, Y); set(KEY_Z, Z);

    // --- punctuation ---
    set(KEY_SPACE, Space);
    set(KEY_APOSTROPHE, Apostrophe);
    set(KEY_COMMA, Comma);
    set(KEY_MINUS, Minus);
    set(KEY_DOT, Period);
    set(KEY_SLASH, Slash);
    set(KEY_SEMICOLON, Semicolon);
    set(KEY_EQUAL, Equal);
    set(KEY_LEFTBRACE, LeftBracket);
    set(KEY_BACKSLASH, Backslash);
    set(KEY_RIGHTBRACE, RightBracket);
    set(KEY_GRAVE, GraveAccent);

    // --- function row ---
    set(KEY_F1, F1); set(KEY_F2, F2); set(KEY_F3, F3); set(KEY_F4, F4);
    set(KEY_F5, F5); set(KEY_F6, F6); set(KEY_F7, F7); set(KEY_F8, F8);
    set(KEY_F9, F9); set(KEY_F10, F10); set(KEY_F11, F11); set(KEY_F12, F12);
    set(KEY_F13, F13); set(KEY_F14, F14); set(KEY_F15, F15); set(KEY_F16, F16);
    set(KEY_F17, F17); set(KEY_F18, F18); set(KEY_F19, F19); set(KEY_F20, F20);

    // --- editing block ---
    set(KEY_ESC, Escape);
    set(KEY_ENTER, Enter);
    set(KEY_TAB, Tab);
    set(KEY_BACKSPACE, Backspace);
    set(KEY_DELETE, Delete);
    set(KEY_INSERT, Insert);
    set(KEY_HOME, Home);
    set(KEY_END, End);
    set(KEY_PAGEUP, PageUp);
    set(KEY_PAGEDOWN, PageDown);
    set(KEY_LEFT, Left);
    set(KEY_RIGHT, Right);
    set(KEY_UP, Up);
    set(KEY_DOWN, Down);
    set(KEY_SYSRQ, PrintScreen);
    set(KEY_PAUSE, Pause);
    set(KEY_MENU, Menu);
    set(KEY_CAPSLOCK, CapsLock);
    set(KEY_NUMLOCK, NumLock);
    set(KEY_SCROLLLOCK, ScrollLock);

    // --- keypad ---
    set(KEY_KP0, Keypad0); set(KEY_KP1, Keypad1); set(KEY_KP2, Keypad2); set(KEY_KP3, Keypad3);
    set(KEY_KP4, Keypad4); set(KEY_KP5, Keypad5); set(KEY_KP6, Keypad6); set(KEY_KP7, Keypad7);
    set(KEY_KP8, Keypad8); set(KEY_KP9, Keypad9);
    set(KEY_KPDOT, KeypadDecimal);
    set(KEY_KPSLASH, KeypadDivide);
    set(KEY_KPASTERISK, KeypadMultiply);
    set(KEY_KPMINUS, KeypadSubtract);
    set(KEY_KPPLUS, KeypadAdd);
    set(KEY_KPENTER, KeypadEnter);
    set(KEY_KPEQUAL, KeypadEqual);

    // --- modifiers ---
    //
    // Left and right are distinct engine codes on purpose: the engine folds them into a 4-bit mask
    // at the consumption site, and reporting only "shift" would break "right shift" bindings.
    set(KEY_LEFTSHIFT, LeftShift);
    set(KEY_RIGHTSHIFT, RightShift);
    set(KEY_LEFTCTRL, LeftControl);
    set(KEY_RIGHTCTRL, RightControl);
    set(KEY_LEFTALT, LeftAlt);
    set(KEY_RIGHTALT, RightAlt);
    set(KEY_LEFTMETA, LeftSuper);
    set(KEY_RIGHTMETA, RightSuper);

    return table;
}
} // namespace

const KeyCodeToKeyTable& GetEvdevToKeyTable()
{
    // Built once. The kernel's KEY_* constants are compile-time values, so the table cannot change
    // while the process runs -- unlike the Windows key map, which depends on the active layout.
    static const KeyCodeToKeyTable table = BuildTable();
    return table;
}

int16_t KeyFromEvdevCode(uint32_t code)
{
    const auto& table = GetEvdevToKeyTable();
    return code < table.size() ? table[code] : static_cast<int16_t>(NLS::Platform::Unknown);
}

int32_t EvdevCodeFromKey(int16_t keyCode)
{
    const auto& table = GetEvdevToKeyTable();
    for (size_t code = 0u; code < table.size(); ++code)
    {
        if (table[code] == keyCode)
            return static_cast<int32_t>(code);
    }
    return -1;
}

} // namespace NLS::Platform
