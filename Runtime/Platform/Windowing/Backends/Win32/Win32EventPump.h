#pragma once
#include "PlatformDef.h"

#include "Platform/Windowing/Inputs/WindowInputEvent.h"
#include "Platform/Windowing/Inputs/Win32/Win32KeyMapping.h"

#include <array>
#include <cstdint>

namespace NLS::Platform
{
// S1: the Win32 EventPump's message -> engine-event translation, extracted as a pure function.
//
// Why extracted rather than left inside the window procedure
// ----------------------------------------------------------
// The translation already exists inline in `PlatformInputBackend::Registration::WindowProc`
// (PlatformInputBackend.cpp:745+), but inside the WndProc it can only be exercised by creating a
// real window and posting real messages. That made it untestable in CI and left the surrogate,
// modifier and wheel logic unverified.
//
// Pulling the mapping into a pure function over (message, wParam, lParam, table, state) has two
// effects: the production WndProc can call it (so there is still exactly ONE implementation), and
// a test can drive it with recorded message values without a window, a GPU or an IME.
//
// Provenance: the semantics below are transcribed from the existing WndProc so behaviour is
// identical; the differences are only that the modifier bits became
// `Input::InputEventFlags`-compatible bit values and the surrogate state became explicit.

// Engine modifier bits, matching Input::InputEventFlags' modifier values.
enum ModifierBits : uint32_t
{
    ModifierShift = 1u << 0u,
    ModifierControl = 1u << 1u,
    ModifierAlt = 1u << 2u,
    ModifierSuper = 1u << 3u,
};

// Per-window surrogate state. WM_CHAR delivers a UTF-16 surrogate pair as two messages, so the
// high half must survive between calls; holding it on the window (not in a local) is what makes
// emoji input work.
struct TextSurrogateState
{
    char16_t high = 0u;
    [[nodiscard]] bool HasPending() const { return high != 0u; }
    void Clear() { high = 0u; }
};

// Everything the translation needs from the caller, so the function stays pure.
struct MessageTranslateInput
{
    uint32_t message = 0u;
    uint64_t wParam = 0u;
    int64_t lParam = 0u;
    // Modifier state sampled by the caller via GetKeyState, because the WndProc cannot rely on
    // lParam for Ctrl/Alt (Windows does not report them there).
    uint32_t modifiers = 0u;
    // scan code -> engine key code; -1 for unmapped. Shares the type the Win32 mapper publishes,
    // so a caller cannot accidentally pass a differently-typed array.
    const NLS::Platform::ScanToKeyTable* scanToKey = nullptr;
};

// Result of translating one message.
struct MessageTranslateResult
{
    // False when the message is not a text/pointer message we consume: the caller must forward it
    // to the original window procedure (this is the handled/LRESULT decision).
    bool consumed = false;
    // False when the message produced no engine event (e.g. an unpaired high surrogate).
    bool hasEvent = false;
    NLS::Windowing::WindowInputEvent event {};
    // True when this message was a high surrogate that was stored rather than emitted.
    bool storedHighSurrogate = false;
    // Non-zero when a BMP character displaced a dangling high surrogate: the abandoned half, so a
    // caller can report the loss without suppressing the current character.
    uint32_t abandonedHighSurrogate = 0u;
};

// Translate one Win32 message into at most one engine input event, updating the surrogate state.
//
// `state` is read and written so a caller can keep one per window. The function performs no Win32
// calls, which is what makes it testable: the caller supplies modifiers and the scan table.
NLS_PLATFORM_API MessageTranslateResult TranslateMessage(
    const MessageTranslateInput& input, TextSurrogateState& state);

// Which surrogate unit (if any) a WM_CHAR wParam contributes. Exposed so the pairing rules can be
// asserted directly rather than inferred from a full message.
enum class CharUnitKind : uint8_t
{
    // A complete BMP character.
    Bmp,
    // A high surrogate; no code point emitted yet.
    HighSurrogate,
    // A low surrogate that completed the stored high half.
    LowSurrogateCompleted,
    // A low surrogate with no stored high half; reports U+FFFD.
    LowSurrogateOrphan,
    // A BMP character that arrived after a dangling high half. `outCodePoint` is the BMP character
    // (emitted now, matching the previous inline implementation) and `outAbandoned` names the half
    // that was dropped so a caller can report it without losing the keystroke.
    BmpAfterAbandonedHigh,
};

// Classify one WM_CHAR wParam. `outCodePoint` receives the code point to emit (0xFFFD for an
// orphan low half). `outAbandoned` receives the abandoned high surrogate when a BMP unit
// displaces it, or 0 otherwise.
NLS_PLATFORM_API CharUnitKind ClassifyCharUnit(char16_t unit, TextSurrogateState& state,
    uint32_t& outCodePoint, uint32_t& outAbandoned);

} // namespace NLS::Platform



