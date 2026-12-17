#include "UI/Controls/TreeNode.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"

#include <gtest/gtest.h>

// Tree node expansion: what a collapsed node does to its children.
//
// The element already carried an `expanded` flag and already toggled it on a click, but nothing read it, so a
// collapsed node kept painting its children and a press on a row that was not on screen went through. These tests pin
// the three places that read it -- arrange, paint and hit test -- and check that they agree, because a node whose
// children are painted but not hit (or hit but not painted) is the bug this state was supposed to prevent.

namespace NLS::UI
{
namespace
{
    // A tree node with two child rows, built as the root of a panel.
    std::unique_ptr<UIElement> BuildNode(const bool expanded, const bool hasChildren = true)
    {
        auto node = std::make_unique<TreeNode>("node");
        node->SetInteractive(true);
        node->SetExpanded(expanded);
        if (hasChildren)
        {
            // Two rows stacked vertically, not overlapping: a hit test returns the deepest interactive element, and two
            // rows on the same rect would make which one it returns depend on child order rather than on geometry.
            float offsetY = 0.0f;
            for (const char* name : { "rowA", "rowB" })
            {
                auto row = std::make_unique<UIElement>(UIElementType::Button, name);
                row->SetInteractive(true);
                UILayoutParams layout;
                layout.mode = UILayoutMode::Absolute;
                layout.size = { 200.0f, 20.0f };
                layout.offsetMin = { 0.0f, offsetY };
                row->SetLayout(layout);
                node->AddChild(std::move(row));
                offsetY += 20.0f;
            }
        }
        return node;
    }

    struct Built
    {
        std::vector<NLS::Maths::Rect> childRects;
        std::size_t paintedNodes = 0u;
    };

    Built ArrangeAndPaint(const bool expanded)
    {
        VisualPanel panel;
        panel.SetRoot(BuildNode(expanded));
        panel.SetSettings({ 400.0f, 200.0f, 1.0f, 1u });
        UIDrawSnapshot snapshot;
        (void)panel.BuildFrame(snapshot);

        Built built;
        built.paintedNodes = snapshot.diagnostics.nodeCount;
        if (auto* root = panel.GetRoot(); root != nullptr)
        {
            for (const auto& child : root->GetChildren())
            {
                if (child)
                    built.childRects.push_back(child->GetLayoutRect());
            }
        }
        return built;
    }
} // namespace

// ---- The three readers agree ----------------------------------------------

TEST(TreeNodeExpansionTests, ACollapsedNodePaintsFewerNodesThanAnExpandedOne)
{
    // The node, its two rows and its own chrome are all nodes; collapsed, the rows are not visited.
    const auto expanded = ArrangeAndPaint(true);
    const auto collapsed = ArrangeAndPaint(false);
    EXPECT_LT(collapsed.paintedNodes, expanded.paintedNodes);
}

TEST(TreeNodeExpansionTests, ACollapsedNodeDoesNotArrangeItsChildren)
{
    // A child left laid out inside a rect the node does not show would still answer a hit test. Giving it no rect is
    // what keeps "not painted" and "not clickable" the same statement.
    const auto expand = ArrangeAndPaint(true);
    const auto collapse = ArrangeAndPaint(false);
    ASSERT_EQ(expand.childRects.size(), 2u);
    ASSERT_EQ(collapse.childRects.size(), 2u);
    EXPECT_GT(expand.childRects[0].height, 0.0f);
    EXPECT_FLOAT_EQ(collapse.childRects[0].height, 0.0f);
}

TEST(TreeNodeExpansionTests, ACollapsedNodeIsNotHitThroughItsChildren)
{
    // The case that matters: a press on the area a collapsed node's rows would occupy belongs to the node, not to a
    // row the user cannot see. Otherwise collapsing a section would leave its controls operable.
    auto node = BuildNode(false);
    auto* row = node->GetChildren()[0].get();

    VisualPanel panel;
    panel.SetRoot(std::move(node));
    panel.SetSettings({ 400.0f, 200.0f, 1.0f, 1u });
    UIDrawSnapshot snapshot;
    (void)panel.BuildFrame(snapshot);

    auto* built = panel.GetRoot();
    ASSERT_NE(built, nullptr);
    // Collapsed: the row has no rect at all, so a press anywhere on the node is the node's.
    EXPECT_FLOAT_EQ(built->GetChildren()[0]->GetLayoutRect().height, 0.0f);
    EXPECT_EQ(built->HitTest({ 10.0f, 10.0f }), built);
    (void)row;
}

TEST(TreeNodeExpansionTests, AnExpandedNodeIsHitThroughItsChildren)
{
    // The same geometry, expanded: the row is what the press lands on.
    auto node = BuildNode(true);

    VisualPanel panel;
    panel.SetRoot(std::move(node));
    panel.SetSettings({ 400.0f, 200.0f, 1.0f, 1u });
    UIDrawSnapshot snapshot;
    (void)panel.BuildFrame(snapshot);

    auto* built = panel.GetRoot();
    ASSERT_NE(built, nullptr);
    // Expanded: the row has a rect, and a press inside it belongs to the row.
    const auto rowRect = built->GetChildren()[0]->GetLayoutRect();
    ASSERT_GT(rowRect.height, 0.0f);
    const NLS::Maths::Vector2 inside { rowRect.x + 1.0f, rowRect.y + 1.0f };
    EXPECT_EQ(built->HitTest(inside), built->GetChildren()[0].get());
}

// ---- Only tree nodes ------------------------------------------------

TEST(TreeNodeExpansionTests, ANonTreeNodeAlwaysRevealsItsChildren)
{
    // The flag is a tree-node concept. A panel whose expanded bit happens to be false must not start hiding its
    // children, which would be a silent layout change everywhere the flag is left at its default.
    auto panelElement = std::make_unique<UIElement>(UIElementType::Panel, "panel");
    panelElement->SetExpanded(false);
    auto child = std::make_unique<UIElement>(UIElementType::Button, "child");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    layout.size = { 100.0f, 20.0f };
    child->SetLayout(layout);
    panelElement->AddChild(std::move(child));

    EXPECT_TRUE(panelElement->AreChildrenRevealed());

    VisualPanel panel;
    panel.SetRoot(std::move(panelElement));
    panel.SetSettings({ 400.0f, 200.0f, 1.0f, 1u });
    UIDrawSnapshot snapshot;
    (void)panel.BuildFrame(snapshot);

    auto* built = panel.GetRoot();
    ASSERT_NE(built, nullptr);
    EXPECT_GT(built->GetChildren()[0]->GetLayoutRect().height, 0.0f);
}

TEST(TreeNodeExpansionTests, ALeafNodeHasNothingToRevealEitherWay)
{
    // A node with no children reports the same answers as any other; the state simply has nothing to act on.
    auto node = BuildNode(false, false);
    ASSERT_TRUE(node->GetChildren().empty());

    VisualPanel panel;
    panel.SetRoot(std::move(node));
    panel.SetSettings({ 400.0f, 200.0f, 1.0f, 1u });
    UIDrawSnapshot snapshot;
    (void)panel.BuildFrame(snapshot);

    auto* built = panel.GetRoot();
    ASSERT_NE(built, nullptr);
    // A leaf is still hit itself, which is how it can be selected; it just has no children to reveal.
    EXPECT_EQ(built->HitTest({ 10.0f, 10.0f }), built);
}

// ---- Toggling ------------------------------------------------------

TEST(TreeNodeExpansionTests, RevealingChildrenFollowsTheExpandedFlag)
{
    auto node = BuildNode(false);
    EXPECT_FALSE(node->AreChildrenRevealed());
    node->SetExpanded(true);
    EXPECT_TRUE(node->AreChildrenRevealed());
    node->SetExpanded(false);
    EXPECT_FALSE(node->AreChildrenRevealed());
}
} // namespace NLS::UI
