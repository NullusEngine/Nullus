#include "X11KeyMapping.h"

#include "Input/NlsKeyCode.h"

#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <cstring>

namespace NLS::Platform
{
namespace
{
// Keysyms that identify a key by itself rather than by the character it produces under the current
// layout. Everything else is derived from the hardware keycode through the keyboard mapping table.
int16_t KeyFromKeysymImpl(uint32_t keysym)
{
    using namespace NLS::Platform;

    // Printable ASCII lines up exactly: X11 chose XK_space..XK_asciitilde to equal the ASCII codes,
    // and the engine numbering came from that same range, so digits and letters need no table.
    // Punctuation is spelled out because it is easy to mistrust a range check here.
    switch (keysym)
    {
    case XK_space: return Space;
    case XK_apostrophe: return Apostrophe;
    case XK_comma: return Comma;
    case XK_minus: return Minus;
    case XK_period: return Period;
    case XK_slash: return Slash;
    case XK_semicolon: return Semicolon;
    case XK_equal: return Equal;
    case XK_bracketleft: return LeftBracket;
    case XK_backslash: return Backslash;
    case XK_bracketright: return RightBracket;
    case XK_grave: return GraveAccent;
    case XK_0: return Key0;
    case XK_1: return Key1;
    case XK_2: return Key2;
    case XK_3: return Key3;
    case XK_4: return Key4;
    case XK_5: return Key5;
    case XK_6: return Key6;
    case XK_7: return Key7;
    case XK_8: return Key8;
    case XK_9: return Key9;
    case XK_a: return A;
    case XK_b: return B;
    case XK_c: return C;
    case XK_d: return D;
    case XK_e: return E;
    case XK_f: return F;
    case XK_g: return G;
    case XK_h: return H;
    case XK_i: return I;
    case XK_j: return J;
    case XK_k: return K;
    case XK_l: return L;
    case XK_m: return M;
    case XK_n: return N;
    case XK_o: return O;
    case XK_p: return P;
    case XK_q: return Q;
    case XK_r: return R;
    case XK_s: return S;
    case XK_t: return T;
    case XK_u: return U;
    case XK_v: return V;
    case XK_w: return W;
    case XK_x: return X;
    case XK_y: return Y;
    case XK_z: return Z;

    // Function row.
    case XK_F1: return F1;
    case XK_F2: return F2;
    case XK_F3: return F3;
    case XK_F4: return F4;
    case XK_F5: return F5;
    case XK_F6: return F6;
    case XK_F7: return F7;
    case XK_F8: return F8;
    case XK_F9: return F9;
    case XK_F10: return F10;
    case XK_F11: return F11;
    case XK_F12: return F12;
    case XK_F13: return F13;
    case XK_F14: return F14;
    case XK_F15: return F15;
    case XK_F16: return F16;
    case XK_F17: return F17;
    case XK_F18: return F18;
    case XK_F19: return F19;
    case XK_F20: return F20;

    // Editing block: these are named, not layout-dependent.
    case XK_Escape: return Escape;
    case XK_Return: return Enter;
    case XK_Tab: return Tab;
    case XK_BackSpace: return Backspace;
    case XK_Delete: return Delete;
    case XK_Insert: return Insert;
    case XK_Home: return Home;
    case XK_End: return End;
    case XK_Page_Up: return PageUp;
    case XK_Page_Down: return PageDown;
    case XK_Left: return Left;
    case XK_Right: return Right;
    case XK_Up: return Up;
    case XK_Down: return Down;
    case XK_Print: return PrintScreen;
    case XK_Pause: return Pause;
    case XK_Menu: return Menu;
    case XK_Caps_Lock: return CapsLock;
    case XK_Num_Lock: return NumLock;
    case XK_Scroll_Lock: return ScrollLock;

    // Keypad.
    case XK_KP_0: return Keypad0;
    case XK_KP_1: return Keypad1;
    case XK_KP_2: return Keypad2;
    case XK_KP_3: return Keypad3;
    case XK_KP_4: return Keypad4;
    case XK_KP_5: return Keypad5;
    case XK_KP_6: return Keypad6;
    case XK_KP_7: return Keypad7;
    case XK_KP_8: return Keypad8;
    case XK_KP_9: return Keypad9;
    case XK_KP_Decimal: return KeypadDecimal;
    case XK_KP_Divide: return KeypadDivide;
    case XK_KP_Multiply: return KeypadMultiply;
    case XK_KP_Subtract: return KeypadSubtract;
    case XK_KP_Add: return KeypadAdd;
    case XK_KP_Enter: return KeypadEnter;
    case XK_KP_Equal: return KeypadEqual;

    // Modifiers. Left and right are distinct engine codes on purpose: the engine folds them into a
    // 4-bit mask at the consumption site, and a backend that reported only "shift" would break
    // "right shift" bindings.
    case XK_Shift_L: return LeftShift;
    case XK_Shift_R: return RightShift;
    case XK_Control_L: return LeftControl;
    case XK_Control_R: return RightControl;
    case XK_Alt_L: return LeftAlt;
    case XK_Alt_R: return RightAlt;
    case XK_Super_L: return LeftSuper;
    case XK_Super_R: return RightSuper;
    case XK_Meta_L: return LeftSuper;
    case XK_Meta_R: return RightSuper;

    default: return Unknown;
    }
}

uint32_t ModifiersFromKeysym(uint32_t keysym)
{
    switch (keysym)
    {
    case XK_Shift_L:
    case XK_Shift_R: return 1u << 0u;
    case XK_Control_L:
    case XK_Control_R: return 1u << 1u;
    case XK_Alt_L:
    case XK_Alt_R: return 1u << 2u;
    case XK_Super_L:
    case XK_Super_R:
    case XK_Meta_L:
    case XK_Meta_R: return 1u << 3u;
    default: return 0u;
    }
}
} // namespace

int16_t KeyFromKeysym(uint32_t keysym)
{
    return KeyFromKeysymImpl(keysym);
}

int16_t KeyFromX11Keycode(void* displayHandle, uint8_t keycode)
{
    Display* display = static_cast<Display*>(displayHandle);
    if (display == nullptr)
        return NLS::Platform::Unknown;

    // The keysym in the first column of the keycode's mapping is the unshifted one, which is what
    // identifies a physical key independent of whether shift is held.
    int keysymsPerKeycode = 0;
    KeySym* mapping = XGetKeyboardMapping(display, static_cast<KeyCode>(keycode), 1, &keysymsPerKeycode);
    if (mapping == nullptr || keysymsPerKeycode <= 0)
    {
        if (mapping != nullptr)
            XFree(mapping);
        return NLS::Platform::Unknown;
    }

    const KeySym keysym = mapping[0];
    XFree(mapping);
    return KeyFromKeysymImpl(static_cast<uint32_t>(keysym));
}

uint32_t ModifiersFromX11State(uint16_t state)
{
    // X11's modifier mask, folded into the engine's 4 bits. ShiftMask/ControlMask/Mod1Mask/Mod4Mask
    // are the conventional bindings for shift/control/alt/super; Mod4 is what most window managers
    // use for the Windows/Super key.
    uint32_t modifiers = 0u;
    if ((state & ShiftMask) != 0u)
        modifiers |= 1u << 0u;
    if ((state & ControlMask) != 0u)
        modifiers |= 1u << 1u;
    if ((state & Mod1Mask) != 0u)
        modifiers |= 1u << 2u;
    if ((state & Mod4Mask) != 0u)
        modifiers |= 1u << 3u;
    return modifiers;
}

void X11KeyMap::Rebuild(void* displayHandle)
{
    Display* display = static_cast<Display*>(displayHandle);
    m_valid = false;
    if (display == nullptr)
        return;

    for (uint8_t keycode = 0u; keycode <= kMaxKeycode; ++keycode)
        m_table[keycode] = NLS::Platform::Unknown;

    // min..max keycodes come from the server so the table only covers codes that can be produced.
    int minimumKeycode = 0, maximumKeycode = 0;
    XDisplayKeycodes(display, &minimumKeycode, &maximumKeycode);
    if (maximumKeycode > static_cast<int>(kMaxKeycode))
        maximumKeycode = static_cast<int>(kMaxKeycode);
    if (minimumKeycode < 0)
        minimumKeycode = 0;
    if (maximumKeycode <= minimumKeycode)
        return;

    const int count = maximumKeycode - minimumKeycode + 1;
    int keysymsPerKeycode = 0;
    KeySym* mapping = XGetKeyboardMapping(display, static_cast<KeyCode>(minimumKeycode), count, &keysymsPerKeycode);
    if (mapping == nullptr || keysymsPerKeycode <= 0)
    {
        if (mapping != nullptr)
            XFree(mapping);
        return;
    }

    for (int index = 0; index < count; ++index)
    {
        // Column 0 is the unshifted (or lowercase) keysym, which is the stable identity of a
        // physical key. Later columns carry the shifted/caps variants and must not be preferred,
        // or "a" would become "A" whenever shift was held.
        const KeySym keysym = mapping[index * keysymsPerKeycode];
        m_table[static_cast<uint8_t>(minimumKeycode + index)] = KeyFromKeysymImpl(static_cast<uint32_t>(keysym));
    }
    XFree(mapping);
    m_valid = true;
}

int16_t X11KeyMap::operator[](uint8_t keycode) const
{
    if (!m_valid || keycode > kMaxKeycode)
        return NLS::Platform::Unknown;
    return m_table[keycode];
}

} // namespace NLS::Platform
