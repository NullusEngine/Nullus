#include "UI/Core/DisabledScope.h"
#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

// The disabled scope: one condition that makes a whole subtree unavailable.
//
// An element already carries an `enabled` flag, and the hit test already refuses a disabled element
// without descending through it -- so a subtree is covered by its root alone. What these tests pin
// is the scope that sets the flag for everything built inside it, and the difference between a
// subtree that is disabled and one whose parts merely have their own flags cleared.

namespace NLS::UI
{
namespace
{
    std::unique_ptr<UIElement> BuildButton(const std::string& name)
    {
        auto element = std::make_unique<UIElement>(UIElementType::Button, name);
        element->SetInteractive(true);
        return element;
    }

    // A two-level tree: a container with one child, both interactive.
    std::unique_ptr<UIElement> BuildPair(const std::string& parentName, const std::string& childName)
    {
        auto parent = std::make_unique<UIElement>(UIElementType::Panel, parentName);
        auto child = BuildButton(childName);
        parent->AddChild(std::move(child));
        return parent;
    }
} // namespace

TEST(DisabledScopeTests, AnElementBuiltInsideADisabledScopeIsDisabled)
{
    std::unique_ptr<UIElement> element;
    {
        DisabledScopeGuard guard;
        element = BuildButton("##inside");
    }
    ASSERT_NE(element, nullptr);
    EXPECT_FALSE(element->GetStyle().enabled);
}

TEST(DisabledScopeTests, AnElementBuiltOutsideADisabledScopeStaysEnabled)
{
    const auto element = BuildButton("##outside");
    ASSERT_NE(element, nullptr);
    EXPECT_TRUE(element->GetStyle().enabled);
}

TEST(DisabledScopeTests, TheScopeDoesNotLeakPastItsGuard)
{
    // A scope that leaked would disable every element built later in the frame, which is the failure
    // a host notices only as "everything stopped working" long after the fact.
    std::unique_ptr<UIElement> first;
    {
        DisabledScopeGuard guard;
        first = BuildButton("##inside");
    }
    const auto second = BuildButton("##after");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_FALSE(first->GetStyle().enabled);
    EXPECT_TRUE(second->GetStyle().enabled);
}

TEST(DisabledScopeTests, TheChildrenOfAnElementBuiltInsideTheScopeAreDisabledToo)
{
    // The scope reaches the subtree, not only the element created at the point of the build: a
    // container built inside it takes its children down with it, because the hit test never descends
    // through a refused parent.
    std::unique_ptr<UIElement> root;
    {
        DisabledScopeGuard guard;
        root = BuildPair("##parent", "##child");
    }
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(root->GetChildren().size(), 1u);
    EXPECT_FALSE(root->GetStyle().enabled);
    EXPECT_FALSE(root->GetChildren()[0]->GetStyle().enabled);
}

TEST(DisabledScopeTests, NestingCountsRatherThanToggles)
{
    // Two scopes open, one closes: the outer one is still disabling. A flag instead of a count would
    // re-enable here, and the bug would show up as a control that becomes available while an outer
    // condition still says it cannot be.
    DisabledScope::Begin();
    EXPECT_EQ(DisabledScope::Depth(), 1u);
    {
        DisabledScope::Begin();
        EXPECT_EQ(DisabledScope::Depth(), 2u);
        DisabledScope::End();
    }
    EXPECT_EQ(DisabledScope::Depth(), 1u);
    EXPECT_TRUE(DisabledScope::IsActive());
    DisabledScope::End();
    EXPECT_EQ(DisabledScope::Depth(), 0u);
    EXPECT_FALSE(DisabledScope::IsActive());
}

TEST(DisabledScopeTests, FewerEndsThanBeginsDoesNotUnderflow)
{
    DisabledScope::End();
    EXPECT_EQ(DisabledScope::Depth(), 0u);
    EXPECT_FALSE(DisabledScope::IsActive());
}

// ---- Applying to a tree that was already built -----------------------------

TEST(DisabledScopeTests, ApplyDisablesAnAlreadyBuiltTree)
{
    // A host that receives a finished subtree cannot open a scope around it, because the scope only
    // affects elements created while it is open. Apply is the equivalent for that case.
    auto root = BuildPair("##parent", "##child");
    ASSERT_NE(root, nullptr);
    DisabledScope::Apply(*root);
    EXPECT_FALSE(root->GetStyle().enabled);
    EXPECT_FALSE(root->GetChildren()[0]->GetStyle().enabled);
}

TEST(DisabledScopeTests, ApplyReachesANestedGrandchild)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "##root");
    auto middle = std::make_unique<UIElement>(UIElementType::Panel, "##middle");
    auto leaf = BuildButton("##leaf");
    middle->AddChild(std::move(leaf));
    root->AddChild(std::move(middle));
    DisabledScope::Apply(*root);
    EXPECT_FALSE(root->GetChildren()[0]->GetStyle().enabled);
    EXPECT_FALSE(root->GetChildren()[0]->GetChildren()[0]->GetStyle().enabled);
}

// ---- What "effectively enabled" means --------------------------------------

TEST(DisabledScopeTests, AChildOfADisabledParentIsNotEffectivelyEnabled)
{
    // The difference the query exists for: the child's own flag is true, and it is still unreachable,
    // because the hit test stopped at its parent. Asking the style alone would answer "enabled".
    auto root = BuildPair("##parent", "##child");
    ASSERT_NE(root, nullptr);
    root->SetEnabled(false);
    auto* child = root->GetChildren()[0].get();
    EXPECT_TRUE(child->GetStyle().enabled);
    EXPECT_FALSE(IsElementEffectivelyEnabled(*child));
}

TEST(DisabledScopeTests, AnEnabledChildOfAnEnabledParentIsEffectivelyEnabled)
{
    auto root = BuildPair("##parent", "##child");
    ASSERT_NE(root, nullptr);
    EXPECT_TRUE(IsElementEffectivelyEnabled(*root));
    EXPECT_TRUE(IsElementEffectivelyEnabled(*root->GetChildren()[0]));
}

TEST(DisabledScopeTests, DisabledIsNotHidden)
{
    // A disabled control is still drawn: the user has to be able to see that the command exists and
    // is unavailable, which an invisible control cannot communicate.
    const auto element = BuildButton("##button");
    ASSERT_NE(element, nullptr);
    element->SetEnabled(false);
    EXPECT_TRUE(element->GetStyle().visible);
}

// ---- Appearance ------------------------------------------------------------

TEST(DisabledScopeTests, TheDimFactorMakesDisabledContentDimmerAndVisible)
{
    const float factor = DisabledScope::GetDimFactor();
    EXPECT_GT(factor, 0.0f);
    EXPECT_LT(factor, 1.0f);
}
} // namespace NLS::UI
