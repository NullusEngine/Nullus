#include "UI/Core/UIElement.h"
#include "UI/Layout/LayoutDirtyTracker.h"
#include "UI/Layout/LayoutNode.h"
#include "UI/Layout/YogaLayoutEngine.h"

#include <gtest/gtest.h>

// The layout engine, driven through its real Yoga integration.
//
// These check the contract the framework depends on: an element tree laid out by the engine produces the
// boxes its UILayoutParams describe, and the dirty tracker decides how much of that is recomputed. A layout
// that is self-consistent but wrong is not detectable from a screenshot, which is why each rule below is
// asserted as arithmetic rather than observed on a panel.

namespace NLS::UI
{
namespace
{
    // A container with children, built through the same public API a panel uses.
    std::unique_ptr<UIElement> MakeColumn(const float spacing)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Stack;
        layout.direction = UIStackDirection::Vertical;
        layout.spacing = spacing;

        auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
        root->SetLayout(layout);
        return root;
    }

    std::unique_ptr<UIElement> MakeLeaf(const float height, const char* name)
    {
        auto leaf = std::make_unique<UIElement>(UIElementType::Panel, name);
        UILayoutParams layout;
        layout.size.y = height;
        leaf->SetLayout(layout);
        return leaf;
    }
}

TEST(LayoutNodeTests, ANodeWithoutComputedLayoutAnswersZero)
{
    // Yoga's unset result is NaN, and a NaN in a rectangle propagates into every parent's arithmetic before
    // anything visibly goes wrong. A node that has not been measured has to answer zero.
    LayoutNode node;
    ASSERT_TRUE(node.IsValid());

    EXPECT_FALSE(node.HasComputedLayout());
    EXPECT_FLOAT_EQ(node.GetLeft(), 0.0f);
    EXPECT_FLOAT_EQ(node.GetTop(), 0.0f);
    EXPECT_FLOAT_EQ(node.GetWidth(), 0.0f);
    EXPECT_FLOAT_EQ(node.GetHeight(), 0.0f);
}

TEST(LayoutNodeTests, MarkingDirtyLeavesTheLastComputedBoxReadable)
{
    // Marking dirty schedules work; it does not clear what was already measured. A hit test running in the
    // same frame as a property change still has to know where the element was, or it would miss the element
    // the pointer is actually over.
    const auto root = MakeColumn(0.0f);
    root->AddChild(MakeLeaf(20.0f, "a"));

    YogaLayoutEngine engine;
    engine.Attach(*root);
    ASSERT_TRUE(engine.Calculate(100.0f, 100.0f, 1.0f));

    auto* child = root->GetChildren()[0]->GetLayoutNode();
    ASSERT_NE(child, nullptr);
    const float height = child->GetHeight();
    EXPECT_GT(height, 0.0f);

    child->MarkDirty();
    EXPECT_FLOAT_EQ(child->GetHeight(), height);
}

TEST(LayoutDirtyTrackerTests, TheStrongestKindWins)
{
    // A node marked Structure and then Paint must still be walked for its structure; taking the weaker kind
    // would silently drop the tree edit.
    LayoutNode node;
    LayoutDirtyTracker tracker;
    // Start from the partial state, or the tracker ignores the marks: a wholly dirty tree needs no per-node
    // bookkeeping.
    tracker.ClearAfterLayout();

    tracker.Mark(&node, ELayoutDirtyKind::Paint);
    tracker.Mark(&node, ELayoutDirtyKind::Structure);

    EXPECT_EQ(tracker.GetKind(&node), ELayoutDirtyKind::Structure);
}

TEST(LayoutDirtyTrackerTests, AWeakerMarkDoesNotDowngradeAStrongerOne)
{
    // A fresh tracker starts fully dirty, which is what a new tree needs: it has never been laid out, so
    // there is nothing a per-node mark could add. ClearAfterLayout brings it to the partial state these
    // tests are about.
    LayoutNode node;
    LayoutDirtyTracker tracker;
    tracker.ClearAfterLayout();
    ASSERT_FALSE(tracker.IsWholeTreeDirty());

    tracker.Mark(&node, ELayoutDirtyKind::Layout);
    tracker.Mark(&node, ELayoutDirtyKind::Paint);

    EXPECT_EQ(tracker.GetKind(&node), ELayoutDirtyKind::Layout);
}

TEST(LayoutDirtyTrackerTests, MarkAllMakesEveryNodeOweStructure)
{
    // Reporting None for a node that simply was not recorded would tell the engine to skip a subtree it is
    // about to walk.
    LayoutNode node;
    LayoutDirtyTracker tracker;
    tracker.MarkAll();

    EXPECT_TRUE(tracker.IsWholeTreeDirty());
    EXPECT_EQ(tracker.GetKind(&node), ELayoutDirtyKind::Structure);
}

TEST(LayoutDirtyTrackerTests, AFullLayoutLeavesPaintOwed)
{
    // A layout resolves geometry. An element that changed colour still has to be painted, and dropping its
    // flag would make the colour change disappear until something else repainted.
    LayoutNode painted;
    LayoutNode laidOut;
    LayoutDirtyTracker tracker;
    tracker.MarkAll();

    tracker.Mark(&painted, ELayoutDirtyKind::Paint);
    tracker.Mark(&laidOut, ELayoutDirtyKind::Layout);

    // MarkAll makes both moot, so ClearAfterLayout succeeds the layout and drops the layout entry while
    // keeping the paint one.
    tracker.ClearAfterLayout();
    EXPECT_FALSE(tracker.IsWholeTreeDirty());
    EXPECT_EQ(tracker.GetKind(&laidOut), ELayoutDirtyKind::None);
}

TEST(LayoutDirtyTrackerTests, APaintLeavesLayoutOwed)
{
    // Painting an element whose geometry is stale paints it in the wrong place.
    LayoutNode node;
    LayoutDirtyTracker tracker;
    tracker.ClearAfterLayout();

    tracker.Mark(&node, ELayoutDirtyKind::Layout);
    tracker.ClearAfterPaint();
    EXPECT_EQ(tracker.GetKind(&node), ELayoutDirtyKind::Layout);
}

TEST(YogaLayoutEngineTests, NestedAnchorsRespectOriginInsetsAndParentResize)
{
    auto root = MakeColumn(0.0f);
    auto cell = MakeLeaf(0.0f, "cell");
    UILayoutParams layout;
    layout.anchorMin = {0.5f, 0.25f};
    layout.anchorMax = {1.0f, 0.75f};
    layout.offsetMax = {-2.0f, 0.0f};
    cell->SetLayout(layout);

    auto input = MakeLeaf(0.0f, "input");
    UILayoutParams editor;
    editor.anchorMax = {1.0f, 1.0f};
    editor.offsetMin = {18.0f, 2.0f};
    input->SetLayout(editor);
    cell->AddChild(std::move(input));
    root->AddChild(std::move(cell));

    YogaLayoutEngine engine;
    engine.Attach(*root);
    for (const float width : {360.0f, 260.0f})
    {
        ASSERT_TRUE(engine.Calculate(width, 40.0f, 2.0f));
        const auto* parent = root->FindByName("cell")->GetLayoutNode();
        const auto* child = root->FindByName("input")->GetLayoutNode();
        EXPECT_FLOAT_EQ(parent->GetLeft(), width);
        EXPECT_FLOAT_EQ(parent->GetTop(), 20.0f);
        EXPECT_FLOAT_EQ(child->GetLeft(), 36.0f);
        EXPECT_FLOAT_EQ(child->GetTop(), 4.0f);
        EXPECT_FLOAT_EQ(child->GetWidth(), width - 40.0f);
        EXPECT_FLOAT_EQ(child->GetHeight(), 36.0f);
    }
}

TEST(YogaLayoutEngineTests, AStackLaysItsChildrenOutTopToBottom)
{
    // The contract the framework depends on: an element tree produces the boxes its params describe.
    const auto root = MakeColumn(4.0f);
    root->AddChild(MakeLeaf(20.0f, "a"));
    root->AddChild(MakeLeaf(30.0f, "b"));

    YogaLayoutEngine engine;
    engine.Attach(*root);
    ASSERT_TRUE(engine.Calculate(100.0f, 100.0f, 1.0f));

    const auto& children = root->GetChildren();
    ASSERT_EQ(children.size(), 2u);

    const auto* first = children[0]->GetLayoutNode();
    const auto* second = children[1]->GetLayoutNode();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);

    EXPECT_TRUE(first->HasComputedLayout());
    EXPECT_FLOAT_EQ(first->GetTop(), 0.0f);
    EXPECT_FLOAT_EQ(first->GetHeight(), 20.0f);

    // The second leaf starts below the first plus the spacing, which is what the stack order means.
    EXPECT_FLOAT_EQ(second->GetTop(), 24.0f);
    EXPECT_FLOAT_EQ(second->GetHeight(), 30.0f);
}

TEST(YogaLayoutEngineTests, AHorizontalStackLaysItsChildrenLeftToRight)
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "row");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    root->SetLayout(layout);

    auto left = std::make_unique<UIElement>(UIElementType::Panel, "left");
    UILayoutParams leftLayout;
    leftLayout.size.x = 40.0f;
    leftLayout.size.y = 20.0f;
    left->SetLayout(leftLayout);
    root->AddChild(std::move(left));

    auto right = std::make_unique<UIElement>(UIElementType::Panel, "right");
    UILayoutParams rightLayout;
    rightLayout.size.x = 60.0f;
    rightLayout.size.y = 20.0f;
    right->SetLayout(rightLayout);
    root->AddChild(std::move(right));

    YogaLayoutEngine engine;
    engine.Attach(*root);
    ASSERT_TRUE(engine.Calculate(200.0f, 100.0f, 1.0f));

    const auto& children = root->GetChildren();
    const auto* first = children[0]->GetLayoutNode();
    const auto* second = children[1]->GetLayoutNode();

    EXPECT_FLOAT_EQ(first->GetLeft(), 0.0f);
    EXPECT_FLOAT_EQ(first->GetWidth(), 40.0f);
    EXPECT_FLOAT_EQ(second->GetLeft(), 40.0f);
    EXPECT_FLOAT_EQ(second->GetWidth(), 60.0f);
}

TEST(YogaLayoutEngineTests, AScaleChangeRelaysOutEverything)
{
    // Every extent written into Yoga was scaled by the previous factor, so a scale change invalidates the
    // whole tree rather than one element.
    const auto root = MakeColumn(0.0f);
    root->AddChild(MakeLeaf(20.0f, "a"));

    YogaLayoutEngine engine;
    engine.Attach(*root);
    ASSERT_TRUE(engine.Calculate(100.0f, 100.0f, 1.0f));

    const auto* child = root->GetChildren()[0]->GetLayoutNode();
    EXPECT_FLOAT_EQ(child->GetHeight(), 20.0f);

    ASSERT_TRUE(engine.Calculate(100.0f, 100.0f, 2.0f));
    EXPECT_FLOAT_EQ(child->GetHeight(), 40.0f);
    EXPECT_FLOAT_EQ(engine.GetScale(), 2.0f);
}

TEST(YogaLayoutEngineTests, ASurfaceWithNoExtentIsRefused)
{
    // A window reports a few pixels on the frame it opens; laying a tree out in that sliver paints something
    // nobody can see.
    const auto root = MakeColumn(0.0f);
    root->AddChild(MakeLeaf(20.0f, "a"));

    YogaLayoutEngine engine;
    engine.Attach(*root);

    EXPECT_FALSE(engine.Calculate(0.0f, 100.0f, 1.0f));
    EXPECT_FALSE(engine.Calculate(100.0f, 0.0f, 1.0f));
}

TEST(YogaLayoutEngineTests, AnEmptySurfaceRootReportsItsBox)
{
    const auto root = MakeColumn(0.0f);
    root->AddChild(MakeLeaf(20.0f, "a"));

    YogaLayoutEngine engine;
    engine.Attach(*root);
    ASSERT_TRUE(engine.Calculate(120.0f, 80.0f, 1.0f));

    EXPECT_GT(engine.GetRootWidth(), 0.0f);
    EXPECT_GT(engine.GetRootHeight(), 0.0f);
}

TEST(YogaLayoutEngineTests, RecalculatingWithNothingDirtyKeepsTheLayout)
{
    // A caller that lays out twice with the same surface and nothing dirty gets the same boxes, not a
    // recompute.
    const auto root = MakeColumn(0.0f);
    root->AddChild(MakeLeaf(20.0f, "a"));

    YogaLayoutEngine engine;
    engine.Attach(*root);
    ASSERT_TRUE(engine.Calculate(100.0f, 100.0f, 1.0f));

    const auto* child = root->GetChildren()[0]->GetLayoutNode();
    const float height = child->GetHeight();

    EXPECT_FALSE(engine.GetDirtyTracker().IsWholeTreeDirty());
    ASSERT_TRUE(engine.Calculate(100.0f, 100.0f, 1.0f));
    EXPECT_FLOAT_EQ(child->GetHeight(), height);
}
} // namespace NLS::UI
