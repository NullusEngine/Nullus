#pragma once
#include "PlatformDef.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace NLS::Windowing
{
// Which native message produced this material. The value describes the *observed source*, not a
// guess about duplication: the OS-side extraction already decided what the message means.
enum class NativeTextSourceKind : uint8_t
{
    // WM_IME_COMPOSITION carrying GCS_RESULTSTR, read by the engine itself.
    CompositionResult,
    // WM_IME_COMPOSITION carrying only GCS_COMPSTR (pre-edit), read by the engine itself.
    CompositionUpdate,
    // WM_IME_CHAR. Only reaches the engine when something other than our own handler produced it.
    ImeChar,
    // WM_CHAR. Ordinary character input; also what DefWindowProc emits after an IME result.
    Char,
    // WM_IME_STARTCOMPOSITION / WM_IME_ENDCOMPOSITION collapsed into intent.
    CompositionStart,
    CompositionEnd,
    // Focus or session boundary that must terminate pending text work.
    Cancelled,
};

// One unit of text material extracted from the OS, before any session/owner policy is applied.
//
// This type deliberately holds **decoded UTF-32 code points**, not UTF-16 units and not UTF-8
// bytes. Two consequences matter:
//   * Surrogate pairing has already happened (or failed) at extraction time, so the standardised
//     layer never has to reason about unpaired halves.
//   * Byte offsets in the UI contract are produced by the layer below, once, from real code
//     points -- they are not recomputed from a re-encoded string.
struct NativeTextMaterial
{
    NativeTextSourceKind kind = NativeTextSourceKind::Char;
    // Decoded code points for this material unit. Empty for Start/End/Cancelled.
    std::vector<char32_t> codepoints;
    // Composition caret, in code points from the start of `codepoints`, when the source provided it.
    int32_t compositionCursor = -1;
    // True when the OS delivered a high surrogate that has no low surrogate yet. Extraction keeps
    // the half pending instead of emitting U+FFFD, so a following low surrogate can complete it.
    bool surrogatePending = false;
};

// A native message reduced to what the framework can act on, with no OS handles inside.
//
// Recording and replay use exactly this shape, which is what makes deterministic replay possible
// without a live HIMC or a real IME installed.
struct NLS_PLATFORM_API NativeTextStep
{
    NativeTextMaterial material {};
    // Monotonic sequence assigned by the producer; replay preserves relative order only.
    uint64_t sequence = 0u;
};

// ---------------------------------------------------------------------------------------------
// Extraction: native message -> material
// ---------------------------------------------------------------------------------------------
//
// These are pure functions over already-decoded input. They exist so the surrogate state machine
// is testable without any Win32 message, and so the Win32 handler has exactly one place to get the
// pairing wrong.

struct NLS_PLATFORM_API SurrogateAccumulator
{
    char16_t high = 0u;
    // A BMP unit deferred because it arrived while a high surrogate was still unresolved.
    char16_t pendingBmp = 0u;
    bool hasPendingBmp = false;

    // Feed one UTF-16 unit. Returns true when `out` received a complete code point.
    // A lone low surrogate, or a high surrogate replaced by another high surrogate, yields U+FFFD
    // for the abandoned half exactly once so text is never silently lost.
    bool Feed(char16_t unit, char32_t& out);

    // Call at a material boundary. If a half or deferred unit is still pending, emits it.
    bool FlushPending(char32_t& out);

    void Reset() { high = 0u; pendingBmp = 0u; hasPendingBmp = false; }
    [[nodiscard]] bool HasPending() const { return high != 0u || hasPendingBmp; }
};

// Decode a UTF-16 run (as returned by ImmGetCompositionStringW / WM_CHAR's wParam) into code
// points, carrying surrogate state across calls. `pending` is updated in place.
// Returns the number of code points written.
NLS_PLATFORM_API size_t DecodeUtf16(std::span<const char16_t> units, SurrogateAccumulator& pending,
    std::span<char32_t> out);

// Decode a single WM_CHAR wParam. `pending` lets a low surrogate complete a previously stored high
// surrogate; pass the same accumulator between consecutive WM_CHAR messages for one window.
NLS_PLATFORM_API size_t DecodeSingleCharUnit(char16_t unit, SurrogateAccumulator& pending,
    std::span<char32_t> out);

// ---------------------------------------------------------------------------------------------
// Standardisation: material -> framework events
// ---------------------------------------------------------------------------------------------
//
// A decoded-code-point view of one material unit, ready for session/owner policy. Kept separate
// from the service so policy can be tested without constructing a service.
struct NLS_PLATFORM_API StandardTextEvent
{
    enum class Kind : uint8_t
    {
        SessionStart,
        CompositionUpdate,
        Commit,
        SessionEnd,
        Cancel,
    } kind = Kind::Commit;

    // Committed/composed text as UTF-8. For Commit this is the authoritative text exactly once.
    std::string utf8;
    // Replacement window in **UTF-8 bytes**, already aligned to code-point boundaries.
    uint32_t replaceBeforeBytes = 0u;
    uint32_t replaceAfterBytes = 0u;
    int32_t  compositionCursor = -1;
};

// Convert one material unit into zero or more standard events.
//
// The zero case matters: CompositionStart/End produce no text event, and a material carrying only
// an incomplete surrogate produces none until FlushPending completes it.
NLS_PLATFORM_API size_t Standardize(const NativeTextMaterial& material, std::span<StandardTextEvent> out);

// Encode decoded code points to UTF-8, returning the byte count. `codePointBoundaryOffsets`
// receives the UTF-8 byte offset of each input code point (size = codepoints.size() + 1), which is
// what the UI contract's replaceBefore/replaceAfter must align to.
NLS_PLATFORM_API size_t EncodeUtf8(std::span<const char32_t> codepoints, std::span<char> out,
    std::span<uint32_t> codePointBoundaryOffsets);

} // namespace NLS::Windowing
