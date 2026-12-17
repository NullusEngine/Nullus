#include "UI/Rendering/UiPaintContext.h"

#include <gtest/gtest.h>

// The state a paint walk carries down a tree.
//
// The reason this exists as a type rather than as arguments is that every piece of ancestor state used to add a
// parameter to every call, and the pieces multiply: clip, depth, opacity, and whatever comes next. What the tests
// pin down is that each piece composes correctly down the tree -- a clip intersects with its parent's rather than
// replacing it, and an opacity multiplies rather than overwriting.

namespace NLS::UI
{
namespace
{
    UIClipRect MakeClip(const float left, const float top, const float right, const float bottom)
    {
        UIClipRect clip;
        clip.left = left;
        clip.top = top;
        clip.right = right;
        clip.bottom = bottom;
        return clip;
    }
}

TEST(UiPaintContextTests, ARootContextHasNoInheritedClipAndFullOpacity)
{
    // The root inherits nothing: nothing above it clipped, nothing above it faded it out. Distinguishing "no clip"
    // from "clipped to the whole surface" matters because a child that adds its own clip intersects differently.
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);

    EXPECT_EQ(context.GetInheritedClip(), nullptr);
    EXPECT_EQ(context.GetDepth(), 0u);
    EXPECT_FLOAT_EQ(context.GetInheritedOpacity(), 1.0f);
    EXPECT_TRUE(context.IsValid());
}

TEST(UiPaintContextTests, AChildIsOneLevelDeeper)
{
    // Depth drives the sort key, so a child has to paint after its parent. A parent that skipped a level would
    // put two siblings in the same bucket.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);
    const auto child = root.ForChild(nullptr, 1.0f);

    EXPECT_EQ(child.GetDepth(), 1u);
    EXPECT_EQ(child.ForChild(nullptr, 1.0f).GetDepth(), 2u);
}

TEST(UiPaintContextTests, AChildClipIntersectsWithItsParentsRatherThanReplacingIt)
{
    // A nested scroll container clips to its own rect AND to its parent's. Replacing would let the inner list paint
    // outside the panel that contains it.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);

    const auto outer = MakeClip(0.0f, 0.0f, 100.0f, 100.0f);
    const auto child = root.ForChild(&outer, 1.0f);
    ASSERT_NE(child.GetInheritedClip(), nullptr);
    EXPECT_FLOAT_EQ(child.GetInheritedClip()->right, 100.0f);

    const auto inner = MakeClip(50.0f, 50.0f, 200.0f, 200.0f);
    const auto grandchild = child.ForChild(&inner, 1.0f);
    ASSERT_NE(grandchild.GetInheritedClip(), nullptr);
    // The intersection: the inner clip's origin, the outer clip's extent.
    EXPECT_FLOAT_EQ(grandchild.GetInheritedClip()->left, 50.0f);
    EXPECT_FLOAT_EQ(grandchild.GetInheritedClip()->top, 50.0f);
    EXPECT_FLOAT_EQ(grandchild.GetInheritedClip()->right, 100.0f);
    EXPECT_FLOAT_EQ(grandchild.GetInheritedClip()->bottom, 100.0f);
}

TEST(UiPaintContextTests, DisjointClipsCollapseToAnEmptyRectRatherThanANegativeOne)
{
    // Two clips that do not overlap paint nothing. A rect whose right edge crossed its left would make every later
    // intersection compute from something claiming to extend backwards.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);

    const auto small = MakeClip(0.0f, 0.0f, 10.0f, 10.0f);
    const auto first = root.ForChild(&small, 1.0f);
    const auto far = MakeClip(50.0f, 50.0f, 60.0f, 60.0f);
    const auto second = first.ForChild(&far, 1.0f);

    const auto* clip = second.GetInheritedClip();
    ASSERT_NE(clip, nullptr);
    EXPECT_LE(clip->right, clip->left);
    EXPECT_LE(clip->bottom, clip->top);
}

TEST(UiPaintContextTests, OpacityMultipliesDownTheTree)
{
    // A container at 50% has to composite its children at 50% too, or a half-transparent panel shows opaque rows
    // inside it.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);

    const auto half = root.ForChild(nullptr, 0.5f);
    EXPECT_FLOAT_EQ(half.GetInheritedOpacity(), 0.5f);

    const auto quarter = half.ForChild(nullptr, 0.5f);
    EXPECT_FLOAT_EQ(quarter.GetInheritedOpacity(), 0.25f);
}

TEST(UiPaintContextTests, AFullOpacityChildKeepsTheInheritedValue)
{
    // An opaque element inside a faded container is still faded: the container's opacity is the container's.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);

    const auto half = root.ForChild(nullptr, 0.5f);
    const auto opaqueChild = half.ForChild(nullptr, 1.0f);
    EXPECT_FLOAT_EQ(opaqueChild.GetInheritedOpacity(), 0.5f);
}

TEST(UiPaintContextTests, DescendingDoesNotChangeTheParent)
{
    // A parent paints itself after its children, so descending must not mutate the context it descends from.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);

    const auto wide = MakeClip(0.0f, 0.0f, 100.0f, 100.0f);
    const auto first = root.ForChild(&wide, 0.5f);
    const auto narrow = MakeClip(0.0f, 0.0f, 50.0f, 50.0f);
    const auto second = root.ForChild(&narrow, 1.0f);

    // The second child descends from the same parent, so it must not inherit the first child's clip or opacity.
    EXPECT_FLOAT_EQ(second.GetInheritedOpacity(), 1.0f);
    ASSERT_NE(second.GetInheritedClip(), nullptr);
    EXPECT_FLOAT_EQ(second.GetInheritedClip()->right, 50.0f);
}

TEST(UiPaintContextTests, TheSnapshotIsTheSameObjectThroughoutTheWalk)
{
    // The context carries the walk's state, not a copy of the surface: a child painting into a copy would produce
    // geometry nobody sees.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);
    const auto child = root.ForChild(nullptr, 1.0f);

    EXPECT_EQ(&root.Snapshot(), &snapshot);
    EXPECT_EQ(&child.Snapshot(), &snapshot);
}

// --- the canvas transform ----------------------------------------------------------------------------------------

TEST(UiPaintContextTests, AContextWithNoTransformPassesRectanglesThroughUnchanged)
{
    // The case every tree that is not a canvas takes. It has to cost a branch and no copy, and it has to be exactly
    // the identity -- a transform that shifted a non-canvas tree by a rounding step would move every panel.
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);

    EXPECT_EQ(context.GetTransform(), nullptr);

    NLS::Maths::Rect rect;
    rect.x = 12.5f;
    rect.y = 30.25f;
    rect.width = 100.0f;
    rect.height = 40.0f;

    const NLS::Maths::Rect surface = context.ToSurface(rect);
    EXPECT_FLOAT_EQ(surface.x, rect.x);
    EXPECT_FLOAT_EQ(surface.y, rect.y);
    EXPECT_FLOAT_EQ(surface.width, rect.width);
    EXPECT_FLOAT_EQ(surface.height, rect.height);
}

TEST(UiPaintContextTests, ATransformScalesAndOffsets)
{
    // canvas point 0,0 lands at the surface origin; a canvas unit is `zoom` pixels. Stated as the arithmetic a graph
    // canvas depends on, not as a formula.
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);

    UiPaintContext::Transform transform;
    transform.origin = { 10.0f, 20.0f };
    transform.zoom = 2.0f;
    context.SetActiveTransform(transform);

    NLS::Maths::Rect rect;
    rect.x = 10.0f;   // the canvas point at the origin
    rect.y = 20.0f;
    rect.width = 5.0f;
    rect.height = 5.0f;

    const NLS::Maths::Rect surface = context.ToSurface(rect);
    EXPECT_FLOAT_EQ(surface.x, 0.0f);
    EXPECT_FLOAT_EQ(surface.y, 0.0f);
    // Five canvas units at double zoom is ten surface pixels.
    EXPECT_FLOAT_EQ(surface.width, 10.0f);
    EXPECT_FLOAT_EQ(surface.height, 10.0f);
}

TEST(UiPaintContextTests, TheTransformIsInheritedByChildren)
{
    // The property that makes it a view transform rather than a per-element one: an element ten levels down a
    // canvas's tree is placed by the same mapping as the one at the top, without any of the levels in between
    // passing it along explicitly.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);

    UiPaintContext::Transform transform;
    transform.origin = { -100.0f, 0.0f };
    transform.zoom = 1.5f;
    root.SetActiveTransform(transform);

    UiPaintContext child = root.ForChild(nullptr, 1.0f);
    UiPaintContext grandchild = child.ForChild(nullptr, 1.0f);

    ASSERT_NE(grandchild.GetTransform(), nullptr);
    EXPECT_FLOAT_EQ(grandchild.GetTransform()->origin.x, -100.0f);
    EXPECT_FLOAT_EQ(grandchild.GetTransform()->zoom, 1.5f);
}

TEST(UiPaintContextTests, AChildTransformReplacesRatherThanComposes)
{
    // A nested canvas would otherwise apply a mapping to coordinates another mapping had already produced, and
    // neither was expressed in terms of the other's space.
    UIDrawSnapshot snapshot;
    UiPaintContext root(snapshot);

    UiPaintContext::Transform outer;
    outer.origin = { 5.0f, 5.0f };
    outer.zoom = 2.0f;
    root.SetActiveTransform(outer);

    UiPaintContext::Transform inner;
    inner.origin = { 0.0f, 0.0f };
    inner.zoom = 1.0f;

    const UiPaintContext child = root.ForChild(nullptr, 1.0f, true, &inner);
    ASSERT_NE(child.GetTransform(), nullptr);
    EXPECT_FLOAT_EQ(child.GetTransform()->zoom, 1.0f);
    EXPECT_FLOAT_EQ(child.GetTransform()->origin.x, 0.0f);
}

TEST(UiPaintContextTests, AZoomedRectangleKeepsItsEdgesInOrder)
{
    // Both corners are mapped rather than the origin plus a scaled size. Under a positive zoom the two agree; this
    // checks the rectangle is rebuilt from the corners so a future transform that flips an axis cannot produce a
    // negative size.
    UIDrawSnapshot snapshot;
    UiPaintContext context(snapshot);

    UiPaintContext::Transform transform;
    transform.origin = { 50.0f, 50.0f };
    transform.zoom = 0.5f;
    context.SetActiveTransform(transform);

    NLS::Maths::Rect rect;
    rect.x = 100.0f;
    rect.y = 100.0f;
    rect.width = 40.0f;
    rect.height = 20.0f;

    const NLS::Maths::Rect surface = context.ToSurface(rect);
    EXPECT_GE(surface.width, 0.0f);
    EXPECT_GE(surface.height, 0.0f);
    EXPECT_FLOAT_EQ(surface.width, 20.0f);
    EXPECT_FLOAT_EQ(surface.height, 10.0f);
}

} // namespace NLS::UI
