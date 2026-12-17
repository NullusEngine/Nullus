#include "UI/Controls/PanelTreeBuilders.h"
#include "UI/Core/IdentityScope.h"
#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

// Row identity in a selectable list.
//
// A list is rebuilt every frame, so the element pointers a router reports are new each frame; a host
// that wants to remember "this row is selected" or "this row is being renamed" has to key off
// something stable. That is what a row identity is. These tests pin that a spec's identity reaches
// the built element, and that two rows do not share one by accident.

namespace NLS::UI
{
namespace
{
    PanelTreeSizes Sizes()
    {
        PanelTreeSizes sizes;
        sizes.surfaceWidth = 400.0f;
        sizes.surfaceHeight = 300.0f;
        sizes.inset = 4.0f;
        sizes.gap = 4.0f;
        sizes.labelHeight = 20.0f;
        sizes.buttonWidth = 80.0f;
        sizes.buttonHeight = 24.0f;
        return sizes;
    }

    // The builder returns the tree that owns the rows, so the caller has to keep it alive for as
    // long as it reads the row pointers. Returning only the pointers would leave them dangling as
    // soon as the local tree went out of scope -- which is what the first version of this test did,
    // and why two scopes appeared to produce the same identity: it was reading freed memory twice.
    struct BuiltList
    {
        std::unique_ptr<UIElement> root;
        std::vector<UIElement*> rows;
    };

    BuiltList Build(const std::vector<SelectableRowSpec>& rows)
    {
        BuiltList built;
        built.root = BuildSelectableListTree(Sizes(), {}, rows, &built.rows, nullptr);
        return built;
    }

    SelectableRowSpec Row(const std::string& label, const uint64_t identity)
    {
        SelectableRowSpec spec;
        spec.label = label;
        spec.identity = identity;
        return spec;
    }
} // namespace

TEST(SelectableRowIdentityTests, ARowKeepsTheIdentityItsSpecAskedFor)
{
    // The point of the field: whatever the caller wrote into the spec is what the router will
    // report for the row, so the caller can key its own state on a number it chose.
    const auto built = Build({Row("first", 7u), Row("second", 9u)});
    ASSERT_EQ(built.rows.size(), 2u);
    EXPECT_EQ(built.rows[0]->GetIdentity(), 7u);
    EXPECT_EQ(built.rows[1]->GetIdentity(), 9u);
}

TEST(SelectableRowIdentityTests, RowsWithDifferentSpecsDifferEvenWithTheSameLabel)
{
    // Two entity rows can honestly carry the same label -- the same component count, the same name
    // after a rename. Their identities still have to differ, or a click on one selects the other.
    const auto built = Build({Row("entity", 11u), Row("entity", 12u)});
    ASSERT_EQ(built.rows.size(), 2u);
    EXPECT_NE(built.rows[0]->GetIdentity(), built.rows[1]->GetIdentity());
}

TEST(SelectableRowIdentityTests, AListBuiltUnderAScopeCombinesTheRowIdentities)
{
    // A list is often one section of a larger surface. Without the scope, a row identity could equal
    // the identity of something else built on the same surface, and a click would resolve to the
    // wrong element.
    uint64_t insideScope = 0u;
    uint64_t outsideScope = 0u;
    {
        const auto built = Build({Row("row", 3u)});
        ASSERT_EQ(built.rows.size(), 1u);
        outsideScope = built.rows[0]->GetIdentity();
    }
    {
        IdentityScopeGuard guard("sectionA");
        const auto built = Build({Row("row", 3u)});
        ASSERT_EQ(built.rows.size(), 1u);
        insideScope = built.rows[0]->GetIdentity();
    }
    EXPECT_NE(insideScope, outsideScope);
}

TEST(SelectableRowIdentityTests, TwoListsUnderDifferentScopesStayDistinct)
{
    // Both lists are kept alive past their guards: the identity is read from the row after the
    // scope has closed, and a tree that expired with the guard would leave the read pointing at
    // memory the next build had already reused.
    BuiltList sectionA;
    {
        IdentityScopeGuard guard("sectionA");
        sectionA = Build({Row("row", 3u)});
    }
    BuiltList sectionB;
    {
        IdentityScopeGuard guard("sectionB");
        sectionB = Build({Row("row", 3u)});
    }
    ASSERT_EQ(sectionA.rows.size(), 1u);
    ASSERT_EQ(sectionB.rows.size(), 1u);
    EXPECT_NE(sectionA.rows[0]->GetIdentity(), sectionB.rows[0]->GetIdentity());
}

TEST(SelectableRowIdentityTests, ARowWithoutASpecIdentityStaysAtZero)
{
    // Zero means "no identity of its own". A caller that only needs the clicked element pointer
    // leaves it unset, and that must not be turned into a scope-derived value behind its back --
    // a list that asked for nothing would otherwise start reporting identities nobody chose.
    SelectableRowSpec spec;
    spec.label = "plain";
    const auto built = Build({spec});
    ASSERT_EQ(built.rows.size(), 1u);
    EXPECT_EQ(built.rows[0]->GetIdentity(), 0u);
}
} // namespace NLS::UI
