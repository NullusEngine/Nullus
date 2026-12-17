#pragma once
#include "PlatformDef.h"

#include <array>
#include <cstdint>

namespace NLS::Platform
{
// S1: the Win32 scan-code -> key-code table, owned by Nullus.
//
// Why this exists
// ---------------
// `PlatformInputBackend::RegisterWin32Window` builds a scan-code -> key map so that a
// WM_KEYDOWN's `lParam` bits 16-23 (the hardware scan code) can be translated into the engine's
// key numbering. It used to be built by looping over the engine's key range and calling
// range and calling an external accessor, which:
//
//   * required that library to have been initialised first, and
//
//   * is a pure table lookup with no state behind it -- it just fills
//     two arrays. There is no reason for the Win32 input path to depend on a library for a constant
//     table, and it is the single thing keeping `PlatformInputBackend.cpp` from compiling
//     on it.
//
// The values below are transcribed from the Win32 keycode table so behaviour is
// bit-identical to the path being replaced. They are NOT arbitrary: `NlsKeyCode.h` already froze
// this numbering because shipped `.inputactions` assets use it (see that header), so changing a
// value here would silently break saved bindings.
//
// This table is the Win32 hardware scan code, NOT a VK_* code. WM_KEYDOWN's lParam carries the
// former; WM_CHAR carries characters. Feeding VK_* values into this table would mis-map every
// punctuation key, which is the same hazard `NlsKeyCode.h` documents for the reverse direction.

inline constexpr int UnknownKey = -1;

// Scan code -> engine key code. Index is the scan code (0..511), value is the key code from
// `NlsKeyCode.h`, or UnknownKey when the scan code has no engine key.
using ScanToKeyTable = std::array<int16_t, 512>;

// The engine key code for a hardware scan code, or UnknownKey.
//
// `extended` matters because several keys share a scan code and are distinguished only by the
// E0 prefix: 0x1D is LeftCtrl, 0x11D is RightCtrl; 0x38 is LeftAlt, 0x138 is RightAlt; 0x2A is
// LeftShift, 0x36 is RightShift; 0x5B/0x5C are Super keys. The caller must pass whether the
// message had the extended flag (bit 24 of WM_KEYDOWN lParam); passing false for an E0 key would
// report the wrong modifier and break "right shift" style bindings.
NLS_PLATFORM_API int16_t KeyFromScanCode(uint32_t scanCode, bool extended);

// The populated table, for callers that want to copy it once rather than call per message.
NLS_PLATFORM_API const ScanToKeyTable& GetScanToKeyTable();

// Reverse lookup: the scan code for an engine key code, or -1 when the key has no Win32 scan code.
// Used by the Win32 backend to answer the scan-code query.
NLS_PLATFORM_API int32_t ScanCodeFromKey(int16_t keyCode);

} // namespace NLS::Platform
