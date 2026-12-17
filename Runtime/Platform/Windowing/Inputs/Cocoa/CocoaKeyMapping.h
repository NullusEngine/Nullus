#pragma once
#include "PlatformDef.h"

#include <array>
#include <cstdint>

// macOS Cocoa virtual keycode mapping into the engine's key numbering.
//
// Why a table and not the character
// ---------------------------------
// `NlsKeyCode.h` owns the numbering and its values are persisted in shipped `.inputactions` assets,
// so a backend translates the OS identity into that numbering rather than forwarding the OS value.
// On macOS the identity is AppKit's virtual keycode (`NSEvent.keyCode`), which is a stable
// hardware-ish index: it is layout independent (the same physical key reports the same code on a
// US and a French layout), which is exactly what binding physical keys needs. The produced character
// arrives separately through `NSEvent.characters`.
//
// This mirrors Win32KeyMapping and LinuxKeyMapping deliberately: same three entry points, same
// contract.

namespace NLS::Platform
{
// AppKit virtual keycodes run 0..0x7f; the table is the standard ANSI layout's codes.
inline constexpr size_t KeycodeTableSize = 128u;

using KeycodeToKeyTable = std::array<int16_t, KeycodeTableSize>;

// The engine key code for an AppKit virtual keycode, or `Unknown` when it has none.
NLS_PLATFORM_API int16_t KeyFromCocoaKeycode(int keycode);

// The populated table, for callers that want to copy it once rather than query per event.
NLS_PLATFORM_API const KeycodeToKeyTable& GetCocoaToKeyTable();

// Reverse lookup: the AppKit virtual keycode for an engine key code, or -1 when it has none.
NLS_PLATFORM_API int32_t CocoaKeycodeFromKey(int16_t keyCode);
} // namespace NLS::Platform
