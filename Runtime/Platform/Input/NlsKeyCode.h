#pragma once
#include "PlatformDef.h"

#include <cstdint>

namespace NLS::Platform
{
// The stable serialisation code for a physical key.
//
// These integers are written into `.inputactions` assets and therefore cannot change once shipped
// without migrating every user's project. Two rules follow from that and are enforced by the
// compatibility tests:
//
//   1. Values are frozen. `NlsKeyCodeTests` pins them; changing one is not a refactor.
//   2. The numeric space historically came from an external key table, but that origin is
//      incidental. From this header onward Nullus owns the numbering, and a backend's job is to
//      translate OS key identities into it -- not to expose the OS numbering directly.
//
// Why the origin matters: `PlatformInputBackend` forwards the key code from the event
// straight into `InputEvent::control`, and 154 shipped editor-shortcut entries carry those values.
// Replacing the windowing backend must therefore preserve the numbers while changing who produces
// them.

// The value a backend emits when it cannot map a key. Never persisted: assets must not contain
// "unknown", so a binding to it is rejected by the loader.
inline constexpr uint16_t Unknown = 0xFFFFu;

// --- Printable keys: ASCII-identical, which is why the legacy table lined up for this range ---
inline constexpr uint16_t Space = 32u;
inline constexpr uint16_t Apostrophe = 39u;
inline constexpr uint16_t Comma = 44u;
inline constexpr uint16_t Minus = 45u;
inline constexpr uint16_t Period = 46u;
inline constexpr uint16_t Slash = 47u;
inline constexpr uint16_t Key0 = 48u;
inline constexpr uint16_t Key1 = 49u;
inline constexpr uint16_t Key2 = 50u;
inline constexpr uint16_t Key3 = 51u;
inline constexpr uint16_t Key4 = 52u;
inline constexpr uint16_t Key5 = 53u;
inline constexpr uint16_t Key6 = 54u;
inline constexpr uint16_t Key7 = 55u;
inline constexpr uint16_t Key8 = 56u;
inline constexpr uint16_t Key9 = 57u;
inline constexpr uint16_t Semicolon = 59u;
inline constexpr uint16_t Equal = 61u;
inline constexpr uint16_t A = 65u;
inline constexpr uint16_t B = 66u;
inline constexpr uint16_t C = 67u;
inline constexpr uint16_t D = 68u;
inline constexpr uint16_t E = 69u;
inline constexpr uint16_t F = 70u;
inline constexpr uint16_t G = 71u;
inline constexpr uint16_t H = 72u;
inline constexpr uint16_t I = 73u;
inline constexpr uint16_t J = 74u;
inline constexpr uint16_t K = 75u;
inline constexpr uint16_t L = 76u;
inline constexpr uint16_t M = 77u;
inline constexpr uint16_t N = 78u;
inline constexpr uint16_t O = 79u;
inline constexpr uint16_t P = 80u;
inline constexpr uint16_t Q = 81u;
inline constexpr uint16_t R = 82u;
inline constexpr uint16_t S = 83u;
inline constexpr uint16_t T = 84u;
inline constexpr uint16_t U = 85u;
inline constexpr uint16_t V = 86u;
inline constexpr uint16_t W = 87u;
inline constexpr uint16_t X = 88u;
inline constexpr uint16_t Y = 89u;
inline constexpr uint16_t Z = 90u;
inline constexpr uint16_t LeftBracket = 91u;
inline constexpr uint16_t Backslash = 92u;
inline constexpr uint16_t RightBracket = 93u;
inline constexpr uint16_t GraveAccent = 96u;
// These two share values with Equal and Key2 in the legacy table. Preserved as-is: an asset
// already written against 61 or 62 keeps meaning what it meant, and no asset in the repository
// uses WOULD-be world keys.
inline constexpr uint16_t World1 = 61u;
inline constexpr uint16_t World2 = 62u;

// --- Function and navigation keys: 256+ block, deliberately not Win32 VK values ---
//
// Note for implementers: these are NOT `VK_*`. `VK_ESCAPE` is 0x1B, `VK_F1` is 0x70,
// `VK_LSHIFT` is 0xA0. A Win32 backend must translate; forwarding `wParam` verbatim would
// invalidate every punctuation and function-key binding in the shipped assets.
inline constexpr uint16_t Escape = 256u;
inline constexpr uint16_t Enter = 257u;
inline constexpr uint16_t Tab = 258u;
inline constexpr uint16_t Backspace = 259u;
inline constexpr uint16_t Insert = 260u;
inline constexpr uint16_t Delete = 261u;
inline constexpr uint16_t Right = 262u;
inline constexpr uint16_t Left = 263u;
inline constexpr uint16_t Down = 264u;
inline constexpr uint16_t Up = 265u;
inline constexpr uint16_t PageUp = 266u;
inline constexpr uint16_t PageDown = 267u;
inline constexpr uint16_t Home = 268u;
inline constexpr uint16_t End = 269u;
inline constexpr uint16_t CapsLock = 280u;
inline constexpr uint16_t ScrollLock = 281u;
inline constexpr uint16_t NumLock = 282u;
inline constexpr uint16_t PrintScreen = 283u;
inline constexpr uint16_t Pause = 284u;

inline constexpr uint16_t F1 = 290u;
inline constexpr uint16_t F2 = 291u;
inline constexpr uint16_t F3 = 292u;
inline constexpr uint16_t F4 = 293u;
inline constexpr uint16_t F5 = 294u;
inline constexpr uint16_t F6 = 295u;
inline constexpr uint16_t F7 = 296u;
inline constexpr uint16_t F8 = 297u;
inline constexpr uint16_t F9 = 298u;
inline constexpr uint16_t F10 = 299u;
inline constexpr uint16_t F11 = 300u;
inline constexpr uint16_t F12 = 301u;
inline constexpr uint16_t F13 = 302u;
inline constexpr uint16_t F14 = 303u;
inline constexpr uint16_t F15 = 304u;
inline constexpr uint16_t F16 = 305u;
inline constexpr uint16_t F17 = 306u;
inline constexpr uint16_t F18 = 307u;
inline constexpr uint16_t F19 = 308u;
inline constexpr uint16_t F20 = 309u;
inline constexpr uint16_t F21 = 310u;
inline constexpr uint16_t F22 = 311u;
inline constexpr uint16_t F23 = 312u;
inline constexpr uint16_t F24 = 313u;
inline constexpr uint16_t F25 = 314u;

// --- Keypad: a separate block so keypad digits cannot collide with the main row ---
//
// `Key0`..`Key9` are 48..57; keypad keys start at 320. A backend that maps keypad input to the
// main-row digits silently merges two distinct bindings, so this separation is load-bearing.
inline constexpr uint16_t Keypad0 = 320u;
inline constexpr uint16_t Keypad1 = 321u;
inline constexpr uint16_t Keypad2 = 322u;
inline constexpr uint16_t Keypad3 = 323u;
inline constexpr uint16_t Keypad4 = 324u;
inline constexpr uint16_t Keypad5 = 325u;
inline constexpr uint16_t Keypad6 = 326u;
inline constexpr uint16_t Keypad7 = 327u;
inline constexpr uint16_t Keypad8 = 328u;
inline constexpr uint16_t Keypad9 = 329u;
inline constexpr uint16_t KeypadDecimal = 330u;
inline constexpr uint16_t KeypadDivide = 331u;
inline constexpr uint16_t KeypadMultiply = 332u;
inline constexpr uint16_t KeypadSubtract = 333u;
inline constexpr uint16_t KeypadAdd = 334u;
inline constexpr uint16_t KeypadEnter = 335u;
inline constexpr uint16_t KeypadEqual = 336u;

// --- Modifiers: left and right are distinct codes, not one "shift" code ---
//
// The legacy table kept them separate and `InputUser` folds them into a 4-bit mask at the
// consumption site (`InputUser.cpp:266-267`). A backend that reports only "shift" loses the
// ability to bind "right shift" and breaks that fold, so both halves must be emitted.
inline constexpr uint16_t LeftShift = 340u;
inline constexpr uint16_t RightShift = 344u;
inline constexpr uint16_t LeftControl = 341u;
inline constexpr uint16_t RightControl = 345u;
inline constexpr uint16_t LeftAlt = 342u;
inline constexpr uint16_t RightAlt = 346u;
inline constexpr uint16_t LeftSuper = 343u;
inline constexpr uint16_t RightSuper = 347u;
inline constexpr uint16_t Menu = 348u;

// Highest defined key code, i.e. the inclusive upper bound of the numbering.
//
// Backends that enumerate "every key the engine can report" need a bound; making it explicit here
// keeps them from borrowing the windowing library's constant for a value Nullus now owns. It is
// Menu because that is the last code above, not because the old table happened to agree.
inline constexpr uint16_t Last = Menu;

// Schema version of the persisted `control` numbering. Written into assets so a future change
// can migrate rather than guess.
inline constexpr uint32_t SchemaVersion = 1u;

// True when a value is a real, persistable key code. Used by asset validation to reject bindings
// that could never fire.
constexpr bool IsPersistable(uint16_t code)
{
    return code != Unknown && code != 0u;
}
} // namespace NLS::Platform
