#include "Win32KeyMapping.h"

#include "Platform/Input/NlsKeyCode.h"

namespace NLS::Platform
{
namespace
{
namespace Keys = Platform;

// Transcribed from the Win32 keycode assignments.
// Kept as an in-place fill so the mapping is auditable against the original line by line.
ScanToKeyTable BuildTable()
{
    ScanToKeyTable table;
    table.fill(static_cast<int16_t>(UnknownKey));

    const auto set = [&table](uint32_t scan, int16_t key)
    {
        if (scan < table.size())
            table[scan] = key;
    };

    // --- number row ---
    set(0x00B, Key0);
    set(0x002, Key1);
    set(0x003, Key2);
    set(0x004, Key3);
    set(0x005, Key4);
    set(0x006, Key5);
    set(0x007, Key6);
    set(0x008, Key7);
    set(0x009, Key8);
    set(0x00A, Key9);

    // --- letters ---
    set(0x01E, A);
    set(0x030, B);
    set(0x02E, C);
    set(0x020, D);
    set(0x012, E);
    set(0x021, F);
    set(0x022, G);
    set(0x023, H);
    set(0x017, I);
    set(0x024, J);
    set(0x025, K);
    set(0x026, L);
    set(0x032, M);
    set(0x031, N);
    set(0x018, O);
    set(0x019, P);
    set(0x010, Q);
    set(0x013, R);
    set(0x01F, S);
    set(0x014, T);
    set(0x016, U);
    set(0x02F, V);
    set(0x011, W);
    set(0x02D, X);
    set(0x015, Y);
    set(0x02C, Z);

    // --- punctuation ---
    set(0x028, Apostrophe);
    set(0x02B, Backslash);
    set(0x033, Comma);
    set(0x00D, Equal);
    set(0x029, GraveAccent);
    set(0x01A, LeftBracket);
    set(0x00C, Minus);
    set(0x034, Period);
    set(0x01B, RightBracket);
    set(0x027, Semicolon);
    set(0x035, Slash);
    set(0x056, World2);

    // --- editing / navigation ---
    set(0x00E, Backspace);
    set(0x153, Delete);
    set(0x14F, End);
    set(0x01C, Enter);
    set(0x001, Escape);
    set(0x147, Home);
    set(0x152, Insert);
    set(0x15D, Menu);
    set(0x151, PageDown);
    set(0x149, PageUp);
    set(0x045, Pause);
    set(0x039, Space);
    set(0x00F, Tab);
    set(0x03A, CapsLock);
    set(0x145, NumLock);
    set(0x046, ScrollLock);

    // --- function row ---
    set(0x03B, F1);
    set(0x03C, F2);
    set(0x03D, F3);
    set(0x03E, F4);
    set(0x03F, F5);
    set(0x040, F6);
    set(0x041, F7);
    set(0x042, F8);
    set(0x043, F9);
    set(0x044, F10);
    set(0x057, F11);
    set(0x058, F12);
    set(0x064, F13);
    set(0x065, F14);
    set(0x066, F15);
    set(0x067, F16);
    set(0x068, F17);
    set(0x069, F18);
    set(0x06A, F19);
    set(0x06B, F20);
    set(0x06C, F21);
    set(0x06D, F22);
    set(0x06E, F23);
    set(0x076, F24);

    // --- modifiers ---
    set(0x038, LeftAlt);
    set(0x01D, LeftControl);
    set(0x02A, LeftShift);
    set(0x15B, LeftSuper);
    set(0x137, PrintScreen);
    set(0x138, RightAlt);
    set(0x11D, RightControl);
    set(0x036, RightShift);
    set(0x15C, RightSuper);

    // --- arrow keys ---
    set(0x150, Down);
    set(0x14B, Left);
    set(0x14D, Right);
    set(0x148, Up);

    // --- keypad ---
    set(0x052, Keypad0);
    set(0x04F, Keypad1);
    set(0x050, Keypad2);
    set(0x051, Keypad3);
    set(0x04B, Keypad4);
    set(0x04C, Keypad5);
    set(0x04D, Keypad6);
    set(0x047, Keypad7);
    set(0x048, Keypad8);
    set(0x049, Keypad9);
    set(0x04E, KeypadAdd);
    set(0x053, KeypadDecimal);
    set(0x135, KeypadDivide);
    set(0x11C, KeypadEnter);
    set(0x059, KeypadEqual);
    set(0x037, KeypadMultiply);
    set(0x04A, KeypadSubtract);

    return table;
}
}

int16_t KeyFromScanCode(const uint32_t scanCode, const bool extended)
{
    // The message's scan-code field is one byte (lParam bits 16-23); the E0 prefix is delivered
    // separately as bit 24. Callers therefore pass the BARE scan code plus `extended`.
    //
    // The lookup must use the combined 0x1xx form because that is how the table stores the
    // extended-only keys (0x14B = Left, 0x11D = RightCtrl...). Truncating to the bare byte would
    // silently return the non-extended meaning: 0x4B is keypad 4, so a Left-arrow press would
    // arrive as Keypad4. That is what the first version of this function did.
    const uint32_t base = scanCode & 0xFFu;
    const uint32_t combined = extended ? (0x100u | base) : base;

    // Keys that share a bare scan code but differ by the prefix: resolve by the flag.
    //
    // Note the table already encodes the extended form under the 0x1xx index, so these cases are
    // redundant with the table lookup below -- they are kept as explicit documentation of the
    // shared-scan-code pairs (0x1D/0x11D, 0x38/0x138, 0x5B/0x15B...). Removing them changes
    // nothing; keeping them makes the pairs auditable.
    if (extended)
    {
        switch (base)
        {
        case 0x1D: return static_cast<int16_t>(RightControl);
        case 0x38: return static_cast<int16_t>(RightAlt);
        case 0x5B: return static_cast<int16_t>(LeftSuper);
        case 0x5C: return static_cast<int16_t>(RightSuper);
        case 0x5D: return static_cast<int16_t>(Menu);
        default: break;
        }
    }

    const auto& table = GetScanToKeyTable();
    if (combined < table.size())
        return table[combined];

    // Do NOT fall back to the bare byte when the extended form is out of range or unmapped: an
    // E0-prefixed scan code that has no table entry must report Unknown rather than inheriting the
    // non-extended meaning. The earlier version fell back here, so 0x13F resolved to 0x3F (F5)
    // and an unhandled extended key looked like a function key.
    if (extended)
        return static_cast<int16_t>(UnknownKey);

    if (base < table.size())
        return table[base];
    return static_cast<int16_t>(UnknownKey);
}

const ScanToKeyTable& GetScanToKeyTable()
{
    static const ScanToKeyTable table = BuildTable();
    return table;
}

int32_t ScanCodeFromKey(const int16_t keyCode)
{
    if (keyCode == static_cast<int16_t>(Unknown))
        return -1;

    const auto& table = GetScanToKeyTable();
    for (uint32_t scan = 0; scan < table.size(); ++scan)
    {
        if (table[scan] == keyCode)
            return static_cast<int32_t>(scan);
    }
    return -1;
}

} // namespace NLS::Platform
