#include <gtest/gtest.h>

#include "Math/Transform.h"


using namespace NLS::Maths;  // Transform is declared in NLS::Maths, not in Animation
namespace NLS::Tests
{





// A mutation used to recompute the whole subtree immediately: moving a root
// walked every descendant's matrix on the spot. The subtree is now only flagged
// stale, and reads bring it current. These cases pin the observable behaviour,
// because a lazy flush is only correct if a read never sees a stale matrix.
TEST(TransformWorldMatrixTests, LocalMutationIsVisibleOnTheNextRead)
{
    Transform transform;
    transform.SetLocalPosition({1.0f, 0.0f, 0.0f});

    EXPECT_EQ(transform.GetWorldPosition(), (Vector3 {1.0f, 0.0f, 0.0f}));
}

TEST(TransformWorldMatrixTests, WorldPositionSetterLeavesLocalConsistent)
{
    Transform parent;
    parent.SetLocalPosition({10.0f, 0.0f, 0.0f});

    Transform child;
    child.SetParent(parent);
    child.SetWorldPosition({13.0f, 0.0f, 0.0f});

    // The world position is authoritative; local is derived from it.
    EXPECT_EQ(child.GetWorldPosition(), (Vector3 {13.0f, 0.0f, 0.0f}));
    EXPECT_EQ(child.GetLocalPosition(), (Vector3 {3.0f, 0.0f, 0.0f}));
}

TEST(TransformWorldMatrixTests, ParentMoveReachesAChildThatHasNotBeenRead)
{
    Transform parent;
    Transform child;
    child.SetParent(parent);

    // First read establishes a current child matrix.
    EXPECT_EQ(child.GetWorldPosition(), Vector3::Zero);

    parent.SetLocalPosition({5.0f, 2.0f, 0.0f});

    // The child was flagged stale when the parent moved; reading it has to flush
    // against the parent's new matrix rather than the previous one.
    EXPECT_EQ(child.GetWorldPosition(), (Vector3 {5.0f, 2.0f, 0.0f}));
}

TEST(TransformWorldMatrixTests, DeepChainFlushesFromTheTopDown)
{
    Transform root;
    Transform middle;
    Transform leaf;
    middle.SetParent(root);
    leaf.SetParent(middle);

    root.SetLocalPosition({7.0f, 0.0f, 0.0f});
    EXPECT_EQ(middle.GetWorldPosition(), (Vector3 {7.0f, 0.0f, 0.0f}));

    middle.SetLocalPosition({1.0f, 3.0f, 0.0f});
    EXPECT_EQ(leaf.GetWorldPosition(), (Vector3 {8.0f, 3.0f, 0.0f}));

    leaf.SetLocalPosition({0.0f, 0.0f, 2.0f});
    EXPECT_EQ(leaf.GetWorldPosition(), (Vector3 {8.0f, 3.0f, 2.0f}));

    root.SetLocalPosition({0.0f, 0.0f, 0.0f});
    EXPECT_EQ(leaf.GetWorldPosition(), (Vector3 {1.0f, 3.0f, 2.0f}));
}

TEST(TransformWorldMatrixTests, DetachedTransformFallsBackToItsLocalMatrix)
{
    Transform parent;
    parent.SetLocalPosition({4.0f, 0.0f, 0.0f});

    Transform child;
    child.SetParent(parent);
    EXPECT_EQ(child.GetWorldPosition(), (Vector3 {4.0f, 0.0f, 0.0f}));

    // Detaching keeps the local matrix and derives the world from it, which is
    // the existing contract: the child was never given a local offset, so its
    // world position becomes the origin rather than the inherited one.
    child.RemoveParent();
    EXPECT_EQ(child.GetWorldPosition(), child.GetLocalPosition());
    EXPECT_EQ(child.GetWorldPosition(), Vector3::Zero);
}
} // namespace NLS::Tests
