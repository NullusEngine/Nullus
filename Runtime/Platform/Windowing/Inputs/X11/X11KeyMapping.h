#pragma once
#include "PlatformDef.h"

#include <cstdint>

// X11 key mapping into the engine's key numbering.
//
// Why a table and not the raw keysym
// ----------------------------------
// `NlsKeyCode.h` owns the numbering and its values are persisted in shipped `.inputactions`
// assets, so a backend's job is to translate the OS identity into that numbering -- never to
// forward the OS value. On Windows the identity is a hardware scan code; on X11 it is a keysym.
//
// X11 keysyms are not dense and not stable across layouts: a physical key produces a layout
// dependent keysym (AZERTY 'a' produces XK_q). The engine binds PHYSICAL keys, so the mapping
// uses the hardware keycode -- X11's `KeyCode`, the second value in an XKeyEvent -- and the
// keyboard mapping table. The keysym is used only to classify
// which of several keys sharing one hardware code is intended.
//
// This mirrors Win32KeyMapping deliberately: same three entry points, same contract, so
// PlatformInputBackend can treat both platforms the same way.

namespace NLS::Platform
{
// The engine key code for an X11 hardware keycode in the current keyboard mapping, or
// `Unknown` when the keycode has no engine key.
//
// `display` must be the connection the window was created on. It is passed in rather than fetched
// globally so the mapping can be tested against a connection the caller owns.
NLS_PLATFORM_API int16_t KeyFromX11Keycode(void* display, uint8_t keycode);

// The engine key code for an X11 keysym. Used for the number-pad and modifier keys whose keysym
// encodes the exact key rather than the layout character.
NLS_PLATFORM_API int16_t KeyFromKeysym(uint32_t keysym);

// Engine modifier bits (`InputEventFlags`-compatible) for the X11 modifier state mask.
NLS_PLATFORM_API uint32_t ModifiersFromX11State(uint16_t state);

// The engine key code for a keycode, cached per connection so the hot path does not call
// XGetKeyboardMapping for every event.
class NLS_PLATFORM_API X11KeyMap
{
public:
    // Builds (or rebuilds) the table from the connection's current keyboard mapping. Called once
    // at start-up and again on a MappingNotify event, which is how a layout switch reaches a
    // running client.
    void Rebuild(void* display);

    [[nodiscard]] bool IsValid() const { return m_valid; }
    [[nodiscard]] int16_t operator[](uint8_t keycode) const;

private:
    static constexpr uint8_t kMaxKeycode = 255u;
    bool m_valid = false;
    int16_t m_table[kMaxKeycode + 1u]{};
};

} // namespace NLS::Platform
