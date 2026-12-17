#include "ImeOwnershipPolicy.h"

namespace NLS::Windowing
{
namespace
{
// Win32 message identifiers, declared locally so this translation unit stays OS-header-free and
// therefore testable everywhere. The values are the documented WM_IME_* constants.
constexpr uint32_t kMessageImeStartComposition = 0x0109u;
constexpr uint32_t kMessageImeComposition = 0x010Du;
constexpr uint32_t kMessageImeEndComposition = 0x010Eu;
constexpr uint32_t kMessageImeChar = 0x0286u;
constexpr uint32_t kMessageChar = 0x0102u;
}

ImeMessageAction ImeOwnershipPolicy::Decide(uint32_t message, bool hasResultString,
    bool hasCompositionString) const
{
    const bool owned = m_ownership == ImeOwnership::Owned;

    switch (message)
    {
    case kMessageImeStartComposition:
    case kMessageImeEndComposition:
        // The engine always owns the composition session boundary: it has to tell UI when a
        // session starts and ends regardless of who produces the characters. Forwarding these
        // would let the default procedure open a session the engine does not know about.
        return owned ? ImeMessageAction::ExtractComposition : ImeMessageAction::ExtractComposition;

    case kMessageImeComposition:
        if (owned)
        {
            // Reading the result ourselves commits it exactly once. Returning ExtractResult
            // instructs the handler NOT to call DefWindowProc, which is what prevents the
            // derived WM_IME_CHAR from ever being generated.
            return hasResultString ? ImeMessageAction::ExtractResult
                                   : ImeMessageAction::ExtractComposition;
        }
        // Delegated: the default procedure converts the result into characters. Reading it here
        // as well would commit the same text twice.
        (void)hasCompositionString;
        return ImeMessageAction::ForwardToDefault;

    case kMessageImeChar:
    case kMessageChar:
        // Under Delegated these ARE the text. Under Owned they carry text only when the IME
        // produced characters without a result string (direct output), which is legal: returning
        // CommitUnit lets the handler decide based on whether it just extracted a result in the
        // *same message dispatch* -- never across messages.
        return owned ? ImeMessageAction::CommitUnit : ImeMessageAction::CommitUnit;

    default:
        return ImeMessageAction::NotIme;
    }
}
} // namespace NLS::Windowing
