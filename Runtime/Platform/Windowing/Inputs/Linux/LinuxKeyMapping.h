#pragma once
#include "PlatformDef.h"

#include <array>
#include <cstdint>

// Linux evdev key code mapping into the engine's key numbering.
//
// Why a table at all
// ------------------
// `NlsKeyCode.h` owns the numbering and its values are persisted in shipped `.inputactions` assets,
// so a backend translates the OS identity into that numbering rather than forwarding the OS value.
// On Windows the identity is a hardware scan code; on Linux it is an evdev KEY_* code. The two are
// unrelated number spaces -- KEY_A is 30 while X11's KeyCode for 'a' is 38 -- which is why this
// cannot be a range check.
//
// What this replaces
// ------------------
// Linux used to build its table from a library accessor (that library's evdev normalisation, which
// happens to add 8 to the raw code). That kept the library in the Platform link closure for a value that
// is simply "evdev code minus 8", so the table is now built from the kernel's KEY_* constants
// directly and the offset disappears.
//
// This mirrors Win32KeyMapping deliberately: same three entry points, same contract.

namespace NLS::Platform
{
// evdev KEY_* codes run 0..KEY_MAX (0x2ff). The table is indexed by the raw code the kernel
// reports, so no offset is applied anywhere.
inline constexpr size_t KeyCodeTableSize = 512u;

using KeyCodeToKeyTable = std::array<int16_t, KeyCodeTableSize>;

// The engine key code for an evdev KEY_* code, or `Unknown` when the code has no engine key.
NLS_PLATFORM_API int16_t KeyFromEvdevCode(uint32_t code);

// The populated table, for callers that want to copy it once rather than query per event.
NLS_PLATFORM_API const KeyCodeToKeyTable& GetEvdevToKeyTable();

// Reverse lookup: the evdev code for an engine key code, or -1 when the engine key has no evdev
// code. Used where the engine knows the bound key and needs the hardware identity of it.
NLS_PLATFORM_API int32_t EvdevCodeFromKey(int16_t keyCode);
} // namespace NLS::Platform
