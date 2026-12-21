#include "UI/Controls/DisclosureArrow.h"
#include "UI/Controls/TreeView.h"

#include <gtest/gtest.h>

// A tree's editing and projection state machine, tested without a pointer or a font.
//
// The one problem that makes a tree different from a table: a tree's row list is not
// its node list. A collapsed subtree contributes no rows, so row index N cannot be
// computed from a model index -- the projection has to be walked. Everything here is
// about that projection:
//
//   - a collapsed node hides its whole subtree,
//   - expanding one reveals exactly its children, not its grandchildren,
//   - row indices shift as siblings above expand,
//   - the visible window is derived from the projection, not from the node count.
//
// The last point is also the virtualisation claim: a model with thousands of nodes
// under a collapsed root must cost a handful of rows, and only those become elements.

namespace NLS::UI
{
namespace
{
    // A model with a known shape, cheap to query, so a test can build a deep tree
    // without allocating node objects for every leaf.
    class FixedTreeModel final : public TreeModel
    {
    public:
        // Each root has `childrenPerNode` children, and each of those has the same,
        // for `depth` levels. Ids are assigned deterministically from the path so a
        // test can name a node without searching.
        struct Shape
        {
            uint32_t roots = 0u;
            uint32_t childrenPerNode = 0u;
            uint32_t levels = 1u;
        };

        explicit FixedTreeModel(Shape shape) : m_shape(shape) {}

        [[nodiscard]] uint32_t GetRootCount() const override { return m_shape.roots; }

        void GetRoot(uint32_t index, TreeModelNode& out) const override
        {
            out.nodeId = RootId(index);
            out.text = "root" + std::to_string(index);
            out.hasChildren = m_shape.childrenPerNode > 0u && m_shape.levels > 1u;
            out.selectable = true;
        }

        [[nodiscard]] uint32_t GetChildCount(uint64_t parentId) const override
        {
            // A node at the last level has no children; otherwise it has the full set.
            const uint32_t parentDepth = DepthOf(parentId);
            if (parentDepth + 1u >= m_shape.levels)
                return 0u;
            return m_shape.childrenPerNode;
        }

        void GetChild(uint64_t parentId, uint32_t index, TreeModelNode& out) const override
        {
            out.nodeId = ChildId(parentId, index);
            out.text = "node" + std::to_string(out.nodeId);
            out.hasChildren = GetChildCount(out.nodeId) > 0u;
            out.selectable = true;
        }

        // Ids carry their depth in the top nibble and their path in the next bits, so the
        // fixture can answer DepthOf without a parent map. Keeping that arithmetic inside
        // the fixture means the control under test never gets a shortcut a real model
        // would not have.
        //
        // Path digits are 4 bits each, starting at bit 56 and moving down with depth, so
        // 15 levels fit without overflowing the depth nibble.
        [[nodiscard]] uint64_t RootId(uint32_t index) const
        {
            return (0ull << 60u) | (0x1000ull + index);
        }

        [[nodiscard]] uint64_t ChildId(uint64_t parentId, uint32_t index) const
        {
            const uint64_t parentDepth = DepthOf(parentId);
            const uint64_t path = parentId & 0x0FFFFFFFFFFFFFFFull;
            // The child's path is the parent's, shifted left one digit, plus its index.
            const uint64_t childPath = (path << 4u) | (static_cast<uint64_t>(index) + 1ull);
            return ((parentDepth + 1ull) << 60u) | (childPath & 0x0FFFFFFFFFFFFFFFull);
        }

        [[nodiscard]] uint32_t DepthOf(uint64_t nodeId) const
        {
            return static_cast<uint32_t>((nodeId >> 60u) & 0xFull);
        }

        [[nodiscard]] uint32_t TotalLeafCount() const
        {
            uint32_t total = 0u;
            uint32_t level = m_shape.roots;
            for (uint32_t depth = 0u; depth < m_shape.levels; ++depth)
            {
                total += level;
                level *= m_shape.childrenPerNode;
            }
            return total;
        }

    private:
        Shape m_shape{};
    };

    TreeViewSettings MakeSettings(float width, float height, float rowHeight = 22.0f)
    {
        TreeViewSettings settings{};
        settings.width = width;
        settings.height = height;
        settings.rowHeight = rowHeight;
        return settings;
    }
} // namespace

// ---- Projection ------------------------------------------------------------

TEST(TreeViewTests, ACollapsedRootProjectsOnlyRootRows)
{
    TreeView tree;
    FixedTreeModel model({ 3u, 4u, 3u });
    tree.SetModel(&model);

    // Nothing expanded: three roots, and none of their children.
    EXPECT_EQ(tree.GetVisibleRowCount(), 3u);
}

TEST(TreeViewTests, ExpandingARootRevealsItsChildrenButNotItsGrandchildren)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 3u, 3u });
    tree.SetModel(&model);

    ASSERT_EQ(tree.GetVisibleRowCount(), 1u);
    ASSERT_TRUE(tree.Expand(model.RootId(0)));
    // The root plus its three children. The grandchildren need the children expanded,
    // and expanding one node must not expand a whole subtree.
    EXPECT_EQ(tree.GetVisibleRowCount(), 4u);

    ASSERT_TRUE(tree.Expand(model.ChildId(model.RootId(0), 0u)));
    // One child's three children become visible.
    EXPECT_EQ(tree.GetVisibleRowCount(), 7u);
}

TEST(TreeViewTests, CollapsingReturnsTheProjectionToWhatItWas)
{
    TreeView tree;
    FixedTreeModel model({ 2u, 3u, 2u });
    tree.SetModel(&model);

    const uint32_t collapsedCount = tree.GetVisibleRowCount();
    ASSERT_TRUE(tree.Expand(model.RootId(0)));
    const uint32_t expandedCount = tree.GetVisibleRowCount();
    ASSERT_GT(expandedCount, collapsedCount);

    ASSERT_TRUE(tree.Collapse(model.RootId(0)));
    EXPECT_EQ(tree.GetVisibleRowCount(), collapsedCount);
}

TEST(TreeViewTests, ExpandingALeafReportsNothingBecauseThereIsNothingToReveal)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 2u, 2u });
    tree.SetModel(&model);
    tree.Expand(model.RootId(0));

    // A leaf node: expanding it cannot add rows. Reporting true would make a caller
    // think the projection changed.
    const uint64_t leafId = model.ChildId(model.RootId(0), 0u);
    EXPECT_FALSE(tree.Expand(leafId));
}

TEST(TreeViewTests, ToggleExpansionFlipsTheStateAndReportsWhetherItChanged)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 2u, 2u });
    tree.SetModel(&model);

    EXPECT_FALSE(tree.IsExpanded(model.RootId(0)));
    EXPECT_TRUE(tree.ToggleExpansion(model.RootId(0)));
    EXPECT_TRUE(tree.IsExpanded(model.RootId(0)));
    EXPECT_TRUE(tree.ToggleExpansion(model.RootId(0)));
    EXPECT_FALSE(tree.IsExpanded(model.RootId(0)));
}

TEST(TreeViewTests, RowsCarryTheirDepthSoTheHostCanIndentThem)
{
    TreeView tree;
    // Three levels, so a depth-2 row exists to check. A two-level fixture cannot
    // produce one, which is what the first version of this test got wrong.
    FixedTreeModel model({ 1u, 2u, 3u });
    tree.SetModel(&model);
    tree.Expand(model.RootId(0));
    tree.Expand(model.ChildId(model.RootId(0), 1u));
    const auto& rows = tree.GetVisibleRows();

    ASSERT_GT(rows.size(), 1u);
    EXPECT_EQ(rows[0].depth, 0u);
    EXPECT_EQ(rows[1].depth, 1u);
    // The expanded child's subtree is the tail of the projection and carries depth 2.
    const auto& last = rows.back();
    EXPECT_EQ(last.depth, 2u);
}

TEST(TreeViewTests, CollapseAllDropsEveryExpansionAtOnce)
{
    TreeView tree;
    FixedTreeModel model({ 2u, 2u, 3u });
    tree.SetModel(&model);
    tree.Expand(model.RootId(0));
    tree.Expand(model.RootId(1));
    ASSERT_GT(tree.GetVisibleRowCount(), 2u);

    // A caller that resets a hierarchy view wants one call, not a loop over nodes it
    // would first have to enumerate.
    tree.CollapseAll();
    EXPECT_EQ(tree.GetVisibleRowCount(), 2u);
}

TEST(TreeViewTests, InvalidateProjectionRebuildsOnTheNextRead)
{
    TreeView tree;
    FixedTreeModel model({ 2u, 2u, 2u });
    tree.SetModel(&model);

    const uint32_t before = tree.GetVisibleRowCount();
    // A model that changed under the tree: the tree cannot see the change, so the
    // caller states it.
    tree.InvalidateProjection();
    EXPECT_EQ(tree.GetVisibleRowCount(), before);
}

// ---- Row index and reveal --------------------------------------------------

TEST(TreeViewTests, ARowIndexIsFindableByNodeIdOnlyWhileItIsProjected)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 2u, 2u });
    tree.SetModel(&model);

    const auto rootRow = tree.GetRowIndexForNode(model.RootId(0));
    ASSERT_TRUE(rootRow.has_value());
    EXPECT_EQ(*rootRow, 0u);

    // A child of a collapsed root has no row at all, which is different from row 0.
    const auto hiddenChild = tree.GetRowIndexForNode(model.ChildId(model.RootId(0), 0u));
    EXPECT_FALSE(hiddenChild.has_value());

    tree.Expand(model.RootId(0));
    EXPECT_TRUE(tree.GetRowIndexForNode(model.ChildId(model.RootId(0), 1u)).has_value());
}

TEST(TreeViewTests, ExpandToOpensTheAncestorChainSoADeepNodeBecomesVisible)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 2u, 3u });
    tree.SetModel(&model);

    // A node two levels down, with every ancestor collapsed.
    const uint64_t root = model.RootId(0);
    const uint64_t level1 = model.ChildId(root, 0u);
    const uint64_t level2 = model.ChildId(level1, 0u);

    EXPECT_FALSE(tree.GetRowIndexForNode(level2).has_value());
    ASSERT_TRUE(tree.ExpandTo(level2));

    // Every ancestor on the path has to be open for the node to have a row, so the
    // expansion state must have changed above it, not just at the node.
    EXPECT_TRUE(tree.IsExpanded(root));
    EXPECT_TRUE(tree.IsExpanded(level1));
    EXPECT_TRUE(tree.GetRowIndexForNode(level2).has_value());
}

TEST(TreeViewTests, ExpandToReportsFalseWhenTheNodeIsNotReachable)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 2u, 2u });
    tree.SetModel(&model);

    // An id the model never produces. Expanding nothing is the correct answer; reporting
    // true would make a caller think the view changed.
    EXPECT_FALSE(tree.ExpandTo(0xDEADBEEFu));
}

TEST(TreeViewTests, RevealNodeScrollsTheWindowToTheRow)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 50u, 2u });
    tree.SetSettings(MakeSettings(300.0f, 100.0f, 20.0f));
    tree.SetModel(&model);
    tree.Expand(model.RootId(0));

    // Twenty-second row of a fifty-row list, well below a five-row window.
    const uint64_t deepChild = model.ChildId(model.RootId(0), 19u);
    ASSERT_TRUE(tree.RevealNode(deepChild));
    EXPECT_GT(tree.GetScrollOffset(), 0.0f);

    // The row must end up inside the window, which is what "revealed" means.
    const auto row = tree.GetRowIndexForNode(deepChild);
    ASSERT_TRUE(row.has_value());
    const float rowTop = static_cast<float>(*row) * 20.0f;
    EXPECT_GE(rowTop, tree.GetScrollOffset() - 0.01f);
    EXPECT_LE(rowTop + 20.0f, tree.GetScrollOffset() + 100.0f + 0.01f);
}

// ---- Virtualisation -------------------------------------------------------

TEST(TreeViewTests, OnlyVisibleRowsBecomeElementsEvenInAHugeModel)
{
    TreeView tree;
    // 300 roots each with 100 children: 30k nodes, of which nothing but the roots is
    // projected because nothing is expanded.
    FixedTreeModel model({ 300u, 100u, 2u });
    tree.SetModel(&model);
    tree.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    tree.BuildFrame();
    ASSERT_NE(tree.GetRoot(), nullptr);

    // The body holds rows, so counting them is counting built elements. Ten rows fit in
    // a 220px window; anything close to 30k means the virtualisation regressed.
    const auto* body = tree.GetRoot()->GetChildren().empty() ? nullptr
        : tree.GetRoot()->GetChildren().front().get();
    ASSERT_NE(body, nullptr);
    EXPECT_LT(body->GetChildren().size(), 20u);
    EXPECT_EQ(tree.GetVisibleRowCount(), 300u);
}

TEST(TreeViewTests, AnExpandedHugeRootStillBuildsOnlyTheWindow)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 5000u, 2u });
    tree.SetModel(&model);
    tree.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    ASSERT_TRUE(tree.Expand(model.RootId(0)));
    tree.BuildFrame();

    // Projected rows are 1 + 5000, but only a windowful should become elements.
    EXPECT_EQ(tree.GetVisibleRowCount(), 5001u);
    const auto* body = tree.GetRoot()->GetChildren().empty() ? nullptr
        : tree.GetRoot()->GetChildren().front().get();
    ASSERT_NE(body, nullptr);
    EXPECT_LT(body->GetChildren().size(), 20u);
}

TEST(TreeViewTests, StatsReportTheWindowAndTheProjectedTotal)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 1000u, 2u });
    tree.SetModel(&model);
    tree.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));
    ASSERT_TRUE(tree.Expand(model.RootId(0)));

    TreeViewFrameStats stats{};
    tree.BuildFrame(&stats);

    // The two numbers are deliberately different: what exists versus what was built.
    EXPECT_EQ(stats.totalVisibleRows, 1001u);
    EXPECT_LT(stats.rowsBuilt, 20u);
    EXPECT_GT(stats.rowsBuilt, 0u);
    EXPECT_EQ(stats.firstVisibleRow, 0u);
    EXPECT_EQ(stats.maxDepthBuilt, 1u);
    EXPECT_FALSE(stats.allRowsFit);
}

TEST(TreeViewTests, FractionalScrollIncludesBothPartiallyVisibleRowsWithoutOverscan)
{
    TreeView tree;
    FixedTreeModel model({1u, 100u, 2u});
    tree.SetModel(&model);
    auto settings = MakeSettings(400.0f, 44.0f, 22.0f);
    settings.overscanRows = 0u;
    tree.SetSettings(settings);
    (void)tree.Expand(model.RootId(0));
    tree.SetScrollOffset(23.0f);
    TreeViewFrameStats stats;
    (void)tree.BuildFrame(&stats);
    EXPECT_EQ(stats.firstVisibleRow, 1u);
    EXPECT_EQ(stats.lastVisibleRow, 3u);
    EXPECT_EQ(stats.rowsBuilt, 3u);
}

TEST(TreeViewTests, ScrollingChangesTheVisibleWindow)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 100u, 2u });
    tree.SetModel(&model);
    tree.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));
    tree.Expand(model.RootId(0));

    tree.BuildFrame();
    EXPECT_EQ(tree.GetFirstVisibleRow(), 0u);

    tree.SetScrollOffset(220.0f);
    tree.BuildFrame();
    EXPECT_EQ(tree.GetFirstVisibleRow(), 10u);
}

TEST(TreeViewTests, ScrollRangeFollowsTheProjectionNotTheNodeCount)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 1000u, 2u });
    tree.SetModel(&model);

    tree.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));
    // Collapsed: one row fits, so nothing scrolls however many nodes exist under it.
    EXPECT_FLOAT_EQ(tree.GetScrollRange(), 0.0f);

    tree.Expand(model.RootId(0));
    // Expanded: 1001 projected rows (the root plus its children) minus a ten-row window.
    // The point is that the range tracks the projection, not the node count -- a model
    // with far more nodes than expanded rows must not report their height.
    const float expected = (1001.0f * 22.0f) - 220.0f;
    EXPECT_NEAR(tree.GetScrollRange(), expected, 30.0f);
}

TEST(TreeViewTests, ScrollOffsetClampsToTheProjectionRange)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 10u, 2u });
    tree.SetModel(&model);
    tree.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));
    tree.Expand(model.RootId(0));

    tree.SetScrollOffset(999999.0f);
    EXPECT_LE(tree.GetScrollOffset(), tree.GetScrollRange() + 0.01f);
    tree.SetScrollOffset(-100.0f);
    EXPECT_FLOAT_EQ(tree.GetScrollOffset(), 0.0f);
}

// ---- Selection ------------------------------------------------------------

TEST(TreeViewTests, SelectionIsByNodeIdAndSurvivesAProjectionChange)
{
    TreeView tree;
    FixedTreeModel model({ 2u, 3u, 2u });
    tree.SetModel(&model);

    const uint64_t childId = model.ChildId(model.RootId(1), 2u);
    tree.SetSelectedNode(childId);
    EXPECT_TRUE(tree.IsNodeSelected(childId));

    // Expanding a sibling above shifts every row index below it; a selection keyed by
    // index would silently land on a different node.
    tree.Expand(model.RootId(0));
    EXPECT_TRUE(tree.IsNodeSelected(childId));
}

TEST(TreeViewTests, TheSelectionPathIsMarkedOnTheAncestorsOfTheSelectedNode)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 2u, 3u });
    tree.SetModel(&model);

    const uint64_t root = model.RootId(0);
    const uint64_t level1 = model.ChildId(root, 1u);
    const uint64_t level2 = model.ChildId(level1, 0u);
    tree.SetSelectedNode(level2);

    tree.Expand(root);
    tree.Expand(level1);
    const auto& rows = tree.GetVisibleRows();

    // The selected node itself and both its ancestors carry the flag; its sibling does
    // not. A host drawing a highlight reads this rather than walking parents itself.
    for (const auto& row : rows)
    {
        const bool expected = row.nodeId == root || row.nodeId == level1 || row.nodeId == level2;
        EXPECT_EQ(row.onSelectionPath, expected) << "node " << row.nodeId;
    }
}

TEST(TreeViewTests, ReplacingTheModelClearsExpansionAndSelection)
{
    TreeView tree;
    FixedTreeModel first({ 1u, 2u, 2u });
    tree.SetModel(&first);
    tree.Expand(first.RootId(0));
    tree.SetSelectedNode(first.ChildId(first.RootId(0), 0u));

    FixedTreeModel second({ 1u, 2u, 2u });
    tree.SetModel(&second);

    // The ids refer to nodes of the old model; keeping them would select an unrelated
    // node in the new one.
    EXPECT_FALSE(tree.GetSelectedNode().has_value());
    EXPECT_EQ(tree.GetVisibleRowCount(), 1u);
}

// ---- Degenerate inputs ----------------------------------------------------

TEST(TreeViewTests, BuildFrameWithoutAModelOrSizeReturnsNull)
{
    TreeView tree;
    EXPECT_EQ(tree.BuildFrame(), nullptr);

    FixedTreeModel model({ 1u, 2u, 2u });
    tree.SetModel(&model);
    // No settings means no logical size to lay out against.
    EXPECT_EQ(tree.BuildFrame(), nullptr);
}

TEST(TreeViewTests, AZeroSizedViewportBuildsNothing)
{
    TreeView tree;
    FixedTreeModel model({ 1u, 2u, 2u });
    tree.SetModel(&model);
    tree.SetSettings(MakeSettings(0.0f, 0.0f));

    EXPECT_EQ(tree.BuildFrame(), nullptr);
    EXPECT_FLOAT_EQ(tree.GetScrollRange(), 0.0f);
}

TEST(TreeViewTests, AnEmptyModelProjectsNoRowsAndBuildsNothing)
{
    TreeView tree;
    FixedTreeModel model({ 0u, 2u, 2u });
    tree.SetModel(&model);
    tree.SetSettings(MakeSettings(400.0f, 220.0f));

    EXPECT_EQ(tree.GetVisibleRowCount(), 0u);
    ASSERT_NE(tree.BuildFrame(), nullptr);
    const auto* body = tree.GetRoot()->GetChildren().empty() ? nullptr
        : tree.GetRoot()->GetChildren().front().get();
    ASSERT_NE(body, nullptr);
    EXPECT_TRUE(body->GetChildren().empty());
}

TEST(TreeViewTests, RevisionAdvancesWhenTheProjectionChanges)
{
    TreeView tree;
    FixedTreeModel model({ 2u, 2u, 2u });
    tree.SetModel(&model);

    const uint64_t before = tree.GetRevision();
    tree.Expand(model.RootId(0));
    EXPECT_GT(tree.GetRevision(), before);
}

TEST(TreeViewTests, ParentRowsPaintADisclosureArrowThatFollowsExpansion)
{
    // The arrow button existed as a bare Button: no glyph was ever painted inside it, so a
    // collapsed parent and a leaf looked the same apart from the empty hit strip.
    TreeView tree;
    FixedTreeModel model({ 1u, 2u, 2u });
    tree.SetModel(&model);
    tree.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    const auto arrowDirection = [&tree]()
    {
        auto* root = tree.GetRoot();
        if (root == nullptr || root->GetChildren().empty())
            return DisclosureArrowDirection::Right;
        auto* row = root->GetChildren().front()->GetChildren().front().get();
        auto* arrowButton = row->FindByName("treeArrow");
        if (arrowButton == nullptr || arrowButton->GetChildren().empty())
            return DisclosureArrowDirection::Right;
        auto* glyph = dynamic_cast<DisclosureArrow*>(arrowButton->GetChildren().front().get());
        return glyph != nullptr ? glyph->GetDirection() : DisclosureArrowDirection::Right;
    };

    tree.BuildFrame();
    EXPECT_EQ(arrowDirection(), DisclosureArrowDirection::Right);

    ASSERT_TRUE(tree.Expand(model.RootId(0)));
    tree.BuildFrame();
    EXPECT_EQ(arrowDirection(), DisclosureArrowDirection::Down);
}
} // namespace NLS::UI
