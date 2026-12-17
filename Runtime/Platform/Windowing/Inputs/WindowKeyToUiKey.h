#pragma once

#include "Windowing/Inputs/EKey.h"
#include <cstdint>

namespace NLS::Windowing
{
// Win32 messages already carry the UI's virtual-key values. Do not run them
// through the physical/platform-key table (VK_RIGHT is also apostrophe there).
constexpr uint32_t Win32VirtualKeyToUiKey(uint32_t virtualKey)
{
    return virtualKey == 0x2eu ? 127u : virtualKey;
}

constexpr uint32_t WindowKeyToUiKey(uint32_t control)
{
    // Preserve the runtime UI's existing virtual-key/ASCII control contract at
    // this adapter boundary. Physical control ordinals stay in Input Core.
    using Key = EKey;
    if (control >= uint32_t(Key::KEY_F1) && control <= uint32_t(Key::KEY_F25)) return 112 + control - uint32_t(Key::KEY_F1);
    if (control >= uint32_t(Key::KEY_KP_0) && control <= uint32_t(Key::KEY_KP_9)) return 96 + control - uint32_t(Key::KEY_KP_0);
    switch (static_cast<Key>(control))
    {
    case Key::KEY_BACKSPACE: return 8;
    case Key::KEY_TAB: return 9;
    case Key::KEY_ENTER: case Key::KEY_KP_ENTER: return 13;
    case Key::KEY_ESCAPE: return 27;
    case Key::KEY_PAGE_UP: return 33;
    case Key::KEY_PAGE_DOWN: return 34;
    case Key::KEY_END: return 35;
    case Key::KEY_HOME: return 36;
    case Key::KEY_LEFT: return 37;
    case Key::KEY_UP: return 38;
    case Key::KEY_RIGHT: return 39;
    case Key::KEY_DOWN: return 40;
    case Key::KEY_PRINT_SCREEN: return 44;
    case Key::KEY_INSERT: return 45;
    case Key::KEY_DELETE: return 127;
    case Key::KEY_LEFT_SHIFT: case Key::KEY_RIGHT_SHIFT: return 16;
    case Key::KEY_LEFT_CONTROL: case Key::KEY_RIGHT_CONTROL: return 17;
    case Key::KEY_LEFT_ALT: case Key::KEY_RIGHT_ALT: return 18;
    case Key::KEY_PAUSE: return 19;
    case Key::KEY_CAPS_LOCK: return 20;
    case Key::KEY_LEFT_SUPER: return 91;
    case Key::KEY_RIGHT_SUPER: return 92;
    case Key::KEY_MENU: return 93;
    case Key::KEY_KP_MULTIPLY: return 106;
    case Key::KEY_KP_ADD: return 107;
    case Key::KEY_KP_SUBTRACT: return 109;
    case Key::KEY_KP_DECIMAL: return 110;
    case Key::KEY_KP_DIVIDE: return 111;
    case Key::KEY_NUM_LOCK: return 144;
    case Key::KEY_SCROLL_LOCK: return 145;
    case Key::KEY_SEMICOLON: return 186;
    case Key::KEY_EQUAL: case Key::KEY_KP_EQUAL: return 187;
    case Key::KEY_COMMA: return 188;
    case Key::KEY_MINUS: return 189;
    case Key::KEY_PERIOD: return 190;
    case Key::KEY_SLASH: return 191;
    case Key::KEY_GRAVE_ACCENT: return 192;
    case Key::KEY_LEFT_BRACKET: return 219;
    case Key::KEY_BACKSLASH: return 220;
    case Key::KEY_RIGHT_BRACKET: return 221;
    case Key::KEY_APOSTROPHE: return 222;
    default: return control;
    }
}
}
