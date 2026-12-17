#include "CocoaKeyMapping.h"

#include "Input/NlsKeyCode.h"

// This file is deliberately NOT Objective-C++: the AppKit virtual keycode constants are plain
// integer values from <HIToolbox/Events.h>, and hard-coding them here keeps the mapping testable
// without a GUI session and compiles identically under C++ and ObjC++. Each line below names the
// constant in a comment so the source of the number is checkable.

namespace NLS::Platform
{
namespace
{
KeycodeToKeyTable BuildTable()
{
    using namespace NLS::Platform;

    KeycodeToKeyTable table{};
    table.fill(static_cast<int16_t>(Unknown));

    auto set = [&table](int code, int16_t key)
    {
        if (code >= 0 && code < static_cast<int>(table.size()))
            table[static_cast<size_t>(code)] = key;
    };

    // --- letters (kVK_ANSI_*) ---
    set(0x00, A);   // kVK_ANSI_A
    set(0x0B, B);   // kVK_ANSI_B
    set(0x08, C);   // kVK_ANSI_C
    set(0x02, D);   // kVK_ANSI_D
    set(0x0E, E);   // kVK_ANSI_E
    set(0x03, F);   // kVK_ANSI_F
    set(0x05, G);   // kVK_ANSI_G
    set(0x04, H);   // kVK_ANSI_H
    set(0x22, I);   // kVK_ANSI_I
    set(0x26, J);   // kVK_ANSI_J
    set(0x28, K);   // kVK_ANSI_K
    set(0x25, L);   // kVK_ANSI_L
    set(0x2E, M);   // kVK_ANSI_M
    set(0x2D, N);   // kVK_ANSI_N
    set(0x1F, O);   // kVK_ANSI_O
    set(0x23, P);   // kVK_ANSI_P
    set(0x0C, Q);   // kVK_ANSI_Q
    set(0x0F, R);   // kVK_ANSI_R
    set(0x01, S);   // kVK_ANSI_S
    set(0x11, T);   // kVK_ANSI_T
    set(0x20, U);   // kVK_ANSI_U
    set(0x09, V);   // kVK_ANSI_V
    set(0x0D, W);   // kVK_ANSI_W
    set(0x07, X);   // kVK_ANSI_X
    set(0x10, Y);   // kVK_ANSI_Y
    set(0x06, Z);   // kVK_ANSI_Z

    // --- number row ---
    set(0x1D, Key0); // kVK_ANSI_0
    set(0x12, Key1); // kVK_ANSI_1
    set(0x13, Key2); // kVK_ANSI_2
    set(0x14, Key3); // kVK_ANSI_3
    set(0x15, Key4); // kVK_ANSI_4
    set(0x17, Key5); // kVK_ANSI_5
    set(0x16, Key6); // kVK_ANSI_6
    set(0x1A, Key7); // kVK_ANSI_7
    set(0x1C, Key8); // kVK_ANSI_8
    set(0x19, Key9); // kVK_ANSI_9

    // --- punctuation ---
    set(0x31, Space);      // kVK_Space
    set(0x27, Apostrophe); // kVK_ANSI_Quote
    set(0x2A, Backslash);  // kVK_ANSI_Backslash
    set(0x2B, Comma);      // kVK_ANSI_Comma
    set(0x18, Equal);      // kVK_ANSI_Equal
    set(0x32, GraveAccent);// kVK_ANSI_Grave
    set(0x21, LeftBracket);// kVK_ANSI_LeftBracket
    set(0x1B, Minus);      // kVK_ANSI_Minus
    set(0x2F, Period);     // kVK_ANSI_Period
    set(0x1E, RightBracket);// kVK_ANSI_RightBracket
    set(0x29, Semicolon);  // kVK_ANSI_Semicolon
    set(0x2C, Slash);      // kVK_ANSI_Slash

    // --- function row ---
    set(0x7A, F1);  // kVK_F1
    set(0x78, F2);  // kVK_F2
    set(0x63, F3);  // kVK_F3
    set(0x76, F4);  // kVK_F4
    set(0x60, F5);  // kVK_F5
    set(0x61, F6);  // kVK_F6
    set(0x62, F7);  // kVK_F7
    set(0x64, F8);  // kVK_F8
    set(0x65, F9);  // kVK_F9
    set(0x6D, F10); // kVK_F10
    set(0x67, F11); // kVK_F11
    set(0x6F, F12); // kVK_F12
    set(0x69, F13); // kVK_F13
    set(0x6B, F14); // kVK_F14
    set(0x71, F15); // kVK_F15
    set(0x6A, F16); // kVK_F16
    set(0x40, F17); // kVK_F17
    set(0x4F, F18); // kVK_F18
    set(0x50, F19); // kVK_F19
    set(0x5A, F20); // kVK_F20

    // --- editing block ---
    set(0x35, Escape);     // kVK_Escape
    set(0x24, Enter);      // kVK_Return
    set(0x30, Tab);        // kVK_Tab
    set(0x33, Backspace);  // kVK_Delete (the key labelled Delete on a Mac keyboard)
    set(0x75, Delete);     // kVK_ForwardDelete
    set(0x72, Insert);     // kVK_Help (the Insert key on a PC keyboard)
    set(0x73, Home);       // kVK_Home
    set(0x77, End);        // kVK_End
    set(0x74, PageUp);     // kVK_PageUp
    set(0x79, PageDown);   // kVK_PageDown
    set(0x7B, Left);       // kVK_LeftArrow
    set(0x7C, Right);      // kVK_RightArrow
    set(0x7E, Up);         // kVK_UpArrow
    set(0x7D, Down);       // kVK_DownArrow
    set(0x39, CapsLock);   // kVK_CapsLock
    set(0x47, NumLock);    // kVK_ANSI_KeypadClear is the closest equivalent

    // --- keypad ---
    set(0x52, Keypad0);        // kVK_ANSI_Keypad0
    set(0x53, Keypad1);        // kVK_ANSI_Keypad1
    set(0x54, Keypad2);        // kVK_ANSI_Keypad2
    set(0x55, Keypad3);        // kVK_ANSI_Keypad3
    set(0x56, Keypad4);        // kVK_ANSI_Keypad4
    set(0x57, Keypad5);        // kVK_ANSI_Keypad5
    set(0x58, Keypad6);        // kVK_ANSI_Keypad6
    set(0x59, Keypad7);        // kVK_ANSI_Keypad7
    set(0x5B, Keypad8);        // kVK_ANSI_Keypad8
    set(0x5C, Keypad9);        // kVK_ANSI_Keypad9
    set(0x41, KeypadDecimal);  // kVK_ANSI_KeypadDecimal
    set(0x4B, KeypadDivide);   // kVK_ANSI_KeypadDivide
    set(0x43, KeypadMultiply); // kVK_ANSI_KeypadMultiply
    set(0x4E, KeypadSubtract); // kVK_ANSI_KeypadMinus
    set(0x45, KeypadAdd);      // kVK_ANSI_KeypadPlus
    set(0x4C, KeypadEnter);    // kVK_ANSI_KeypadEnter
    set(0x51, KeypadEqual);    // kVK_ANSI_KeypadEquals

    // --- modifiers ---
    //
    // Left and right are distinct engine codes on purpose: the engine folds them into a 4-bit mask
    // at the consumption site, and reporting only "shift" would break "right shift" bindings.
    set(0x38, LeftShift);   // kVK_Shift
    set(0x3C, RightShift);  // kVK_RightShift
    set(0x3B, LeftControl); // kVK_Control
    set(0x3E, RightControl);// kVK_RightControl
    set(0x3A, LeftAlt);     // kVK_Option
    set(0x3D, RightAlt);    // kVK_RightOption
    set(0x37, LeftSuper);   // kVK_Command
    set(0x36, RightSuper);  // kVK_RightCommand

    return table;
}
} // namespace

const KeycodeToKeyTable& GetCocoaToKeyTable()
{
    // Built once: AppKit virtual keycodes are fixed constants, so the table cannot change while the
    // process runs -- unlike the Windows map, which depends on the active keyboard layout.
    static const KeycodeToKeyTable table = BuildTable();
    return table;
}

int16_t KeyFromCocoaKeycode(int keycode)
{
    const auto& table = GetCocoaToKeyTable();
    return keycode >= 0 && keycode < static_cast<int>(table.size())
        ? table[static_cast<size_t>(keycode)]
        : static_cast<int16_t>(NLS::Platform::Unknown);
}

int32_t CocoaKeycodeFromKey(int16_t keyCode)
{
    const auto& table = GetCocoaToKeyTable();
    for (size_t code = 0u; code < table.size(); ++code)
    {
        if (table[code] == keyCode)
            return static_cast<int32_t>(code);
    }
    return -1;
}

} // namespace NLS::Platform
