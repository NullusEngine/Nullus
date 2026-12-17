#include "UI/Core/UIElement.h"
#include "UI/Core/VisualElementHandle.h"
#include "UI/Core/VisualTree.h"

#include <gtest/gtest.h>

// The tree's registry and the handle that reads it.
//
// A handle exists because an element pointer goes stale: a list that rebuilds its rows destroys and recreates
// them constantly, so a panel that kept a pointer to the selected row would hold memory belonging to a
// different row after one rebuild. The classic symptom is acting on the wrong row rather than crashing, which
// is worse, so the cases below are about that -- a handle resolving to the right element, resolving to nothing
// once the element is gone, and not resolving across trees.

namespace NLS::UI
{
namespace
{
    std::unique_ptr<UIElement> MakeElement(const uint64_t identity, const char* name)
    {
        auto element = std::make_unique<UIElement>(UIElementType::Panel, name);
        element->SetIdentity(identity);
        return element;
    }
}

TEST(VisualTreeTests, AnEmptyTreeHasNoRootAndNoElements)
{
    VisualTree tree;
    EXPECT_TRUE(tree.IsEmpty());
    EXPECT_EQ(tree.GetRoot(), nullptr);
    EXPECT_EQ(tree.GetElementCount(), 0u);
}

TEST(VisualTreeTests, SettingARootRegistersEveryElementInIt)
{
    auto root = MakeElement(1u, "root");
    root->AddChild(MakeElement(2u, "a"));
    root->AddChild(MakeElement(3u, "b"));

    VisualTree tree;
    tree.SetRoot(std::move(root));

    EXPECT_FALSE(tree.IsEmpty());
    EXPECT_EQ(tree.GetElementCount(), 3u);
    EXPECT_NE(tree.FindByIdentity(1u), nullptr);
    EXPECT_NE(tree.FindByIdentity(2u), nullptr);
    EXPECT_NE(tree.FindByIdentity(3u), nullptr);
}

TEST(VisualTreeTests, AnElementWithoutIdentityIsNotRegistered)
{
    // Identity 0 means "not identified". Registering it would make every unidentified element collide under one
    // key and attribute a handle to whichever happened to be visited last.
    auto root = MakeElement(1u, "root");
    root->AddChild(std::make_unique<UIElement>(UIElementType::Panel, "anonymous"));

    VisualTree tree;
    tree.SetRoot(std::move(root));

    EXPECT_EQ(tree.GetElementCount(), 1u);
    EXPECT_EQ(tree.FindByIdentity(0u), nullptr);
}

TEST(VisualTreeTests, ReplacingTheRootRebuildsTheRegistry)
{
    // The wholesale path: a caller that rebuilds its content each frame hands over a new root. Lookups have to
    // follow it, or a handle would keep resolving to an element that is no longer in the tree.
    VisualTree tree;
    {
        auto first = MakeElement(1u, "first");
        first->AddChild(MakeElement(2u, "onlyInFirst"));
        tree.SetRoot(std::move(first));
    }
    EXPECT_NE(tree.FindByIdentity(2u), nullptr);

    auto second = MakeElement(1u, "second");
    second->AddChild(MakeElement(3u, "onlyInSecond"));
    tree.SetRoot(std::move(second));

    EXPECT_NE(tree.FindByIdentity(3u), nullptr);
    EXPECT_EQ(tree.FindByIdentity(2u), nullptr);
}

TEST(VisualTreeTests, AHandleResolvesToTheElementItWasMadeFrom)
{
    auto root = MakeElement(1u, "root");
    auto* child = &root->AddChild(MakeElement(7u, "target"));

    VisualTree tree;
    tree.SetRoot(std::move(root));

    const auto handle = tree.MakeHandle(*child);
    ASSERT_TRUE(handle.IsValid());
    EXPECT_EQ(handle.Resolve(), child);
}

TEST(VisualTreeTests, AHandleSurvivesARebuildOfTheSameIdentity)
{
    // This is the whole point: the row is a different object with the same identity, and a panel that kept the
    // handle still refers to the right row rather than to whatever was allocated in its place.
    VisualTree tree;

    auto first = MakeElement(1u, "root");
    first->AddChild(MakeElement(9u, "selected"));
    tree.SetRoot(std::move(first));

    const auto handle = tree.MakeHandle(*tree.FindByIdentity(9u));
    ASSERT_TRUE(handle.IsValid());

    auto second = MakeElement(1u, "root");
    auto* rebuilt = &second->AddChild(MakeElement(9u, "selected"));
    tree.SetRoot(std::move(second));

    ASSERT_EQ(handle.Resolve(), rebuilt);
}

TEST(VisualTreeTests, AHandleResolvesToNullOnceTheIdentityIsGone)
{
    // A row that was removed must not leave a handle pointing at memory that now belongs to another row.
    VisualTree tree;

    auto first = MakeElement(1u, "root");
    first->AddChild(MakeElement(9u, "removed"));
    tree.SetRoot(std::move(first));

    const auto handle = tree.MakeHandle(*tree.FindByIdentity(9u));
    ASSERT_TRUE(handle.IsValid());

    auto second = MakeElement(1u, "root");
    tree.SetRoot(std::move(second));

    EXPECT_EQ(handle.Resolve(), nullptr);
}

TEST(VisualTreeTests, AHandleToAnUnidentifiedElementIsInvalid)
{
    VisualTree tree;
    auto root = MakeElement(1u, "root");
    auto* anonymous = &root->AddChild(std::make_unique<UIElement>(UIElementType::Panel, "anonymous"));
    tree.SetRoot(std::move(root));

    // Both an unidentified element and an identified one that is in this tree.
    EXPECT_FALSE(tree.MakeHandle(*anonymous).IsValid());
    EXPECT_TRUE(tree.MakeHandle(*tree.FindByIdentity(1u)).IsValid());
}

TEST(VisualTreeTests, AHandleToAnElementInAnotherTreeIsInvalid)
{
    // An element from another tree that happens to share an identity would otherwise produce a handle that
    // resolves here and finds something else.
    VisualTree tree;
    tree.SetRoot(MakeElement(1u, "mine"));

    auto foreign = MakeElement(1u, "theirs");
    EXPECT_FALSE(tree.MakeHandle(*foreign).IsValid());
}

TEST(VisualTreeTests, TwoHandlesToTheSameElementCompareEqual)
{
    VisualTree tree;
    auto root = MakeElement(1u, "root");
    auto* element = tree.FindByIdentity(0u);   // null, before the root is set
    tree.SetRoot(std::move(root));

    const auto first = tree.MakeHandle(*tree.FindByIdentity(1u));
    const auto second = tree.MakeHandle(*tree.FindByIdentity(1u));
    EXPECT_EQ(first, second);

    (void)element;
}

TEST(VisualTreeTests, HandlesFromDifferentTreesAreNotEqual)
{
    VisualTree treeA;
    treeA.SetRoot(MakeElement(1u, "a"));

    VisualTree treeB;
    treeB.SetRoot(MakeElement(1u, "b"));

    const auto handleA = treeA.MakeHandle(*treeA.FindByIdentity(1u));
    const auto handleB = treeB.MakeHandle(*treeB.FindByIdentity(1u));
    EXPECT_NE(handleA, handleB);
}

TEST(VisualTreeTests, AnInvalidHandleResolvesToNothingRatherThanCrashing)
{
    // A default-constructed handle is what a panel holds before anything is selected. It has to be safe to
    // resolve, because every use site reads it without a separate null check on the handle itself.
    const VisualElementHandle empty;
    EXPECT_FALSE(empty.IsValid());
    EXPECT_EQ(empty.Resolve(), nullptr);
}
} // namespace NLS::UI
