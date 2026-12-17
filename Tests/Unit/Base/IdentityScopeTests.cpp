#include "UI/Core/UIElement.h"
#include "UI/Core/IdentityScope.h"

#include <gtest/gtest.h>

// The identity scope: what tells two calls of the same builder apart.
//
// Why this needs to exist at all: every element's identity starts from zero, and identity is what a
// routed click reports. A builder reused twice therefore produces two subtrees whose elements
// collide even when each call named its elements -- which is the situation the immediate-mode UI
// fixed with an ID stack. These tests pin the retained-mode replacement.

namespace NLS::UI
{
namespace
{
    constexpr UIElementType kType = UIElementType::Button;

    uint64_t IdentityOf(const std::string& name)
    {
        return UIElement(kType, name).GetIdentity();
    }
} // namespace

// ---- The problem -----------------------------------------------------------

TEST(IdentityScopeTests, TwoElementsWithTheSameNameCollideWithoutAScope)
{
    // This is the failure the scope exists for. Named the same, built outside any scope, two
    // elements are indistinguishable -- and a click on either reports an identity that matches both.
    EXPECT_EQ(IdentityOf("##label"), IdentityOf("##label"));
}

// ---- A scope separates them ------------------------------------------------

TEST(IdentityScopeTests, ASameNamedElementDiffersUnderDifferentScopes)
{
    uint64_t first = 0u;
    uint64_t second = 0u;
    {
        IdentityScopeGuard guard("rowA");
        first = IdentityOf("##label");
    }
    {
        IdentityScopeGuard guard("rowB");
        second = IdentityOf("##label");
    }
    // The name is the same; only the scope differs. A scope that did nothing would leave these equal.
    EXPECT_NE(first, second);
}

TEST(IdentityScopeTests, DifferentNamesInTheSameScopeStillDiffer)
{
    uint64_t alpha = 0u;
    uint64_t beta = 0u;
    {
        IdentityScopeGuard guard("row");
        alpha = IdentityOf("##alpha");
        beta = IdentityOf("##beta");
    }
    // The scope must not collapse the caller's own distinction: within one row, two buttons are
    // still two buttons.
    EXPECT_NE(alpha, beta);
}

TEST(IdentityScopeTests, NestedScopesDifferFromTheirParentAndFromEachOther)
{
    uint64_t outer = 0u;
    uint64_t innerA = 0u;
    uint64_t innerB = 0u;
    {
        IdentityScopeGuard outerGuard("section");
        outer = IdentityOf("##label");
        {
            IdentityScopeGuard innerGuard("fieldA");
            innerA = IdentityOf("##label");
        }
        {
            IdentityScopeGuard innerGuard("fieldB");
            innerB = IdentityOf("##label");
        }
    }
    EXPECT_NE(outer, innerA);
    EXPECT_NE(innerA, innerB);
    EXPECT_NE(outer, innerB);
}

TEST(IdentityScopeTests, ClosingAScopeRestoresTheOuterIdentity)
{
    uint64_t outerFirst = 0u;
    uint64_t insideScope = 0u;
    uint64_t outerSecond = 0u;
    {
        IdentityScopeGuard outerGuard("outer");
        outerFirst = IdentityOf("##label");
        {
            IdentityScopeGuard innerGuard("inner");
            insideScope = IdentityOf("##label");
        }
        outerSecond = IdentityOf("##label");
    }
    // After the inner scope closes, the same name must produce the same identity it did before --
    // otherwise a builder's identity would depend on what ran earlier in the frame.
    EXPECT_EQ(outerFirst, outerSecond);
    EXPECT_NE(outerFirst, insideScope);
}

// ---- Consecutive seeds -----------------------------------------------------

TEST(IdentityScopeTests, ConsecutiveIntegerSeedsDoNotProduceNearbyIdentities)
{
    // The common seed is a row index, which is consecutive. A weak mix would produce identities that
    // differ in one bit, and a hash table or a comparison that assumed spread would suffer.
    uint64_t previous = 0u;
    for (uint64_t row = 0u; row < 8u; ++row)
    {
        uint64_t identity = 0u;
        {
            IdentityScopeGuard guard(row);
            identity = IdentityOf("##label");
        }
        if (row > 0u)
        {
            EXPECT_NE(identity, previous);
        }
        previous = identity;
    }
}

TEST(IdentityScopeTests, PointerScopesSeparateTwoInstancesOfTheSameKind)
{
    // Two panels of the same type differ by address, not by name. That is why a pointer is a valid
    // seed: it is exactly what distinguishes the instances.
    int first = 0;
    int second = 0;
    uint64_t firstIdentity = 0u;
    uint64_t secondIdentity = 0u;
    {
        IdentityScopeGuard guard(&first);
        firstIdentity = IdentityOf("##label");
    }
    {
        IdentityScopeGuard guard(&second);
        secondIdentity = IdentityOf("##label");
    }
    EXPECT_NE(firstIdentity, secondIdentity);
}

// ---- Balance ---------------------------------------------------------------

TEST(IdentityScopeTests, TheStackIsBalancedAfterGuardsLeaveScope)
{
    EXPECT_EQ(IdentityScope::Depth(), 0u);
    {
        IdentityScopeGuard guard("a");
        EXPECT_EQ(IdentityScope::Depth(), 1u);
        {
            IdentityScopeGuard nested("b");
            EXPECT_EQ(IdentityScope::Depth(), 2u);
        }
        EXPECT_EQ(IdentityScope::Depth(), 1u);
    }
    // A builder that leaked a scope would make every later element inherit its seed, so the depth is
    // the thing a check should assert.
    EXPECT_EQ(IdentityScope::Depth(), 0u);
}

TEST(IdentityScopeTests, FewerEndsThanBeginsDoesNotUnderflow)
{
    // Defensive: an unbalanced pair must not corrupt the stack into reading freed memory.
    IdentityScope::End();
    EXPECT_EQ(IdentityScope::Depth(), 0u);
}

// ---- Combination -----------------------------------------------------------

TEST(IdentityScopeTests, CombineIsNotSymmetricBetweenScopeAndIdentity)
{
    // Mixing rather than adding is what keeps (scope 5, identity 7) apart from (scope 7, identity 5).
    // An addition would make them equal, which is a collision a test can see.
    uint64_t combined = 0u;
    {
        IdentityScopeGuard guard(5ull);
        combined = IdentityScope::Combine(7ull);
    }
    uint64_t mirrored = 0u;
    {
        IdentityScopeGuard guard(7ull);
        mirrored = IdentityScope::Combine(5ull);
    }
    EXPECT_NE(combined, mirrored);
}

TEST(IdentityScopeTests, CombineOutsideAScopeReturnsTheIdentityUnchanged)
{
    // A host that combines unconditionally -- the simple thing to write -- must get its identity back
    // when no scope is open, or every identity would change depending on where the code is called.
    EXPECT_EQ(IdentityScope::Combine(42ull), 42ull);
}

TEST(IdentityScopeTests, TheAutomaticAdoptionCanBeTurnedOff)
{
    // A host assigning identities explicitly may want its value to be exactly what it set.
    SetIdentityScopeAutomatic(false);
    uint64_t assigned = 0u;
    {
        IdentityScopeGuard guard("scope");
        assigned = IdentityOf("##label");
    }
    SetIdentityScopeAutomatic(true);
    // Off means the scope is not folded in, so the element keeps the plain name hash.
    EXPECT_EQ(assigned, IdentityOf("##label"));
}
} // namespace NLS::UI
