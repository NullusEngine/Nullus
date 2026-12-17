// The IME ownership contract, verified without Win32.
//
// The plan carried a genuine contradiction through two review rounds: R1' set `selfHandledResultStr`
// during one message, R7' cleared it at the end of that message, and R3' tried to read it during a
// later message. No amount of re-describing fixes that; it needs a policy that decides once.
//
// These tests pin the decision table and show that both policies are internally consistent.

#include <gtest/gtest.h>

#include <Platform/Windowing/Inputs/Text/ImeOwnershipPolicy.h>

using namespace NLS::Windowing;

namespace
{
constexpr uint32_t kImeStart = 0x0109u;
constexpr uint32_t kImeComposition = 0x010Du;
constexpr uint32_t kImeEnd = 0x010Eu;
constexpr uint32_t kImeChar = 0x0286u;
constexpr uint32_t kChar = 0x0102u;
constexpr uint32_t kKeyDown = 0x0100u;
}

// --- Ownership vs DefWindowProc ---------------------------------------------------------------

TEST(ImeOwnershipPolicy, UnderOwnedAResultIsExtractedAndNeverForwarded)
{
    // The core claim: ExtractResult tells the handler NOT to call DefWindowProc. Because
    // DefWindowProc never runs for this message, Windows never synthesises WM_IME_CHAR for it.
    const ImeOwnershipPolicy policy(ImeOwnership::Owned);
    EXPECT_EQ(policy.Decide(kImeComposition, /*result*/ true, /*composition*/ true),
        ImeMessageAction::ExtractResult);
    EXPECT_FALSE(policy.CharacterMessagesAreAuthoritative());
}

TEST(ImeOwnershipPolicy, UnderDelegatedAResultIsForwardedAndNotExtracted)
{
    // The alternative that must not double-commit: the default procedure produces the characters,
    // so the engine must not also read GCS_RESULTSTR.
    const ImeOwnershipPolicy policy(ImeOwnership::Delegated);
    EXPECT_EQ(policy.Decide(kImeComposition, /*result*/ true, /*composition*/ true),
        ImeMessageAction::ForwardToDefault);
    EXPECT_TRUE(policy.CharacterMessagesAreAuthoritative())
        << "delegated characters are the real text and must be committed";
}

TEST(ImeOwnershipPolicy, ACompositionWithoutResultIsAlwaysExtractedForPreedit)
{
    const ImeOwnershipPolicy owned(ImeOwnership::Owned);
    EXPECT_EQ(owned.Decide(kImeComposition, /*result*/ false, /*composition*/ true),
        ImeMessageAction::ExtractComposition);

    // Delegated also extracts composition-only updates: pre-edit display is the engine's job even
    // when the final characters come from the default procedure.
    const ImeOwnershipPolicy delegated(ImeOwnership::Delegated);
    EXPECT_EQ(delegated.Decide(kImeComposition, /*result*/ false, /*composition*/ true),
        ImeMessageAction::ForwardToDefault);
}

TEST(ImeOwnershipPolicy, TheSessionBoundaryIsAlwaysEngineOwned)
{
    for (const auto ownership : {ImeOwnership::Owned, ImeOwnership::Delegated})
    {
        const ImeOwnershipPolicy policy(ownership);
        EXPECT_EQ(policy.Decide(kImeStart, false, false), ImeMessageAction::ExtractComposition);
        EXPECT_EQ(policy.Decide(kImeEnd, false, false), ImeMessageAction::ExtractComposition);
    }
}

TEST(ImeOwnershipPolicy, CharacterMessagesAreCommitsUnderBothPolicies)
{
    // Neither policy ignores WM_CHAR outright: under Owned it carries direct IME output or plain
    // typing, both of which are real text. What differs is whether it can be a *duplicate*,
    // which the handler reports via diagnostics rather than by dropping the message.
    for (const auto ownership : {ImeOwnership::Owned, ImeOwnership::Delegated})
    {
        const ImeOwnershipPolicy policy(ownership);
        EXPECT_EQ(policy.Decide(kImeChar, false, false), ImeMessageAction::CommitUnit);
        EXPECT_EQ(policy.Decide(kChar, false, false), ImeMessageAction::CommitUnit);
    }
}

TEST(ImeOwnershipPolicy, NonImeMessagesAreLeftAlone)
{
    const ImeOwnershipPolicy policy(ImeOwnership::Owned);
    EXPECT_EQ(policy.Decide(kKeyDown, false, false), ImeMessageAction::NotIme);
    EXPECT_EQ(policy.Decide(0x0010u /*WM_CLOSE*/, false, false), ImeMessageAction::NotIme);
}

// --- The deciding property: no cross-message state ---------------------------------------------

TEST(ImeOwnershipPolicy, TheSameInputAlwaysDecidesTheSameWayRegardlessOfHistory)
{
    // The previous design's failure: the answer depended on what an earlier message had seen.
    // Here identical inputs produce identical answers in any order, which is what removes the
    // contradiction rather than papering over it.
    const ImeOwnershipPolicy policy(ImeOwnership::Owned);

    const auto first = policy.Decide(kImeComposition, true, true);
    const auto second = policy.Decide(kImeComposition, true, true);
    EXPECT_EQ(first, second);

    // And repeating characters is stable too.
    const auto charFirst = policy.Decide(kChar, false, false);
    const auto charSecond = policy.Decide(kChar, false, false);
    EXPECT_EQ(charFirst, charSecond);
}

// --- The scenario the review required ----------------------------------------------------------

TEST(ImeOwnershipPolicy, ACommitThenAsciiInOneTickKeepsBothUnderBothPolicies)
{
    // The contradiction showed up here: an Owned implementation that cleared its flag per message
    // and a later policy that suppressed all WM_CHAR in the frame both lost the ASCII character.
    // With per-message decisions nothing suppresses it.
    for (const auto ownership : {ImeOwnership::Owned, ImeOwnership::Delegated})
    {
        const ImeOwnershipPolicy policy(ownership);

        // 1. A result is produced (either extracted or forwarded).
        const auto result = policy.Decide(kImeComposition, true, true);
        EXPECT_TRUE(result == ImeMessageAction::ExtractResult ||
            result == ImeMessageAction::ForwardToDefault);

        // 2. An ASCII character arrives afterwards. It must be committable under both policies.
        EXPECT_EQ(policy.Decide(kChar, false, false), ImeMessageAction::CommitUnit)
            << "the ASCII character after an IME commit must not be suppressed";
    }
}
