#pragma once
#include "NativeTextMaterial.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace NLS::Windowing
{
// Who handled the native IME messages for one window, and what that implies about duplication.
//
// This exists because the plan's earlier `selfHandledResultStr` scope was wrong: it was written
// during one message and read during a later one. The fix is not a longer-lived flag -- it is
// deciding IME ownership once and then never having to guess.
//
// Two policies are representable, and both are honest about what they can and cannot do:
//
//   Owned    -- the engine reads GCS_RESULTSTR itself and does NOT call DefWindowProc for that
//               message. Because DefWindowProc never runs for the result, Windows never emits the
//               derived WM_IME_CHAR/WM_CHAR for it. There is nothing to deduplicate; a duplicate
//               arriving anyway means some other component forwarded it, and that is a bug worth
//               reporting rather than silently dropping.
//
//   Delegated-- the engine forwards WM_IME_COMPOSITION to DefWindowProc. The default procedure
//               produces the characters, which arrive as WM_IME_CHAR/WM_CHAR. The engine must not
//               also read GCS_RESULTSTR, or it would commit the same text twice.
//
// The policy is per-window, chosen at start-up, and never mixed. Mixing is what produced the
// contradictions in review rounds four and five.
enum class ImeOwnership : uint8_t
{
    // Engine extracts results; DefWindowProc is not called for IME messages.
    Owned,
    // Engine forwards IME messages; the default procedure produces the characters.
    Delegated,
};

// What the handler should do with one incoming native message. Returned by Decide() so the Win32
// layer has no IME logic of its own: it asks, then obeys.
enum class ImeMessageAction : uint8_t
{
    // Not an IME text message; the window procedure handles it normally.
    NotIme,
    // Engine must call ImmGetCompositionStringW and produce material; do NOT call DefWindowProc.
    ExtractResult,
    ExtractComposition,
    // Engine must call DefWindowProc and produce nothing; characters arrive separately.
    ForwardToDefault,
    // Engine must produce a char commit from this message's units.
    CommitUnit,
    // Engine must ignore this message: it is a default-procedure artefact that the chosen policy
    // does not use.
    Ignore,
};

// A window's IME contract. Stateless across calls by design: every decision depends only on the
// incoming message and the fixed policy, never on what a previous message saw.
class NLS_PLATFORM_API ImeOwnershipPolicy
{
public:
    explicit ImeOwnershipPolicy(ImeOwnership ownership) : m_ownership(ownership) {}

    [[nodiscard]] ImeOwnership GetOwnership() const { return m_ownership; }

    // Decide what to do with `message`. `hasResultString`/`hasCompositionString` describe the
    // lParam flags of WM_IME_COMPOSITION; they are ignored for other messages.
    //
    // This is a pure function of (policy, message, flags). That purity is the point: it removes the
    // cross-message state that made the previous design unsound.
    [[nodiscard]] ImeMessageAction Decide(uint32_t message, bool hasResultString,
        bool hasCompositionString) const;

    // True when a WM_IME_CHAR/WM_CHAR arriving under this policy is a genuine character that must
    // be committed, rather than an artefact the policy chose not to consume.
    //
    // Delegated: these messages ARE the text, so they commit.
    // Owned: Windows would only emit them if something forwarded a result the engine already
    //        committed, so they are reported as duplication instead of committed again.
    [[nodiscard]] bool CharacterMessagesAreAuthoritative() const
    {
        return m_ownership == ImeOwnership::Delegated;
    }

private:
    ImeOwnership m_ownership;
};

// Diagnostic counters a handler must publish so the ownership decision can be verified on real
// hardware rather than assumed.
struct NLS_PLATFORM_API ImeDiagnostics
{
    uint64_t resultsExtracted = 0u;
    uint64_t compositionsExtracted = 0u;
    uint64_t charMessagesCommitted = 0u;
    // Non-zero means an IME forwarded a result the engine already committed. Under `Owned` this
    // indicates a bug in the handler chain, not something to swallow silently.
    uint64_t charMessagesAfterOwnedResult = 0u;
    uint64_t unpairedSurrogates = 0u;
};

} // namespace NLS::Windowing

