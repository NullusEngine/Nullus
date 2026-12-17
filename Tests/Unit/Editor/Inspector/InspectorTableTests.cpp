#include "UI/Controls/InspectorTable.h"
#include "UI/Core/UIElement.h"

#include <gtest/gtest.h>

// The core-drawn property table: rows, the two columns, indentation, and which rows are revealed.
//
// This builder exists because the inspector's rows are not a plain table of text cells -- a label
// column holds a name, an indent for a nested property and a disclosure arrow, and a value column holds
// whatever a drawer produced. These tests pin the geometry the caller is handed, because the caller
// fills the value cells and positions its widgets by it.

namespace NLS::UI
{
namespace
{
    InspectorTableRowSpec Row(const std::string& label, const uint32_t depth = 0u)
    {
        InspectorTableRowSpec spec;
        spec.label = label;
        spec.depth = depth;
        return spec;
    }

    InspectorTableRowSpec Group(const std::string& label, const bool expanded, const uint32_t depth = 0u)
    {
        InspectorTableRowSpec spec = Row(label, depth);
        spec.expandable = true;
        spec.expanded = expanded;
        return spec;
    }
} // namespace

// ---- Columns ---------------------------------------------------------------

TEST(InspectorTableTests, TheColumnsTileTheSurface)
{
    // The property two adjacent columns have to satisfy: they must not leave a gap and must not overlap.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f, {Row("a")}, 20.0f);
    ASSERT_NE(build.root, nullptr);
    EXPECT_NEAR(build.labelWidth + build.valueWidth, 900.0f, 0.01f);
}

TEST(InspectorTableTests, TheLabelColumnIsClampedToTheInspectorsRange)
{
    // A very wide surface must not grow the label column past its maximum: a label column that took a
    // third of a 4k panel would push the values into a corner.
    const auto build = BuildInspectorTable(4000.0f, 1.0f, 0.0f, {Row("a")}, 20.0f);
    EXPECT_FLOAT_EQ(build.labelWidth, 220.0f);

    // A narrow request must not shrink it past the minimum either.
    const auto narrow = BuildInspectorTable(900.0f, 1.0f, 10.0f, {Row("a")}, 20.0f);
    EXPECT_FLOAT_EQ(narrow.labelWidth, 80.0f);
}

TEST(InspectorTableTests, ARequestedLabelWidthIsHonouredBetweenTheClamps)
{
    const auto build = BuildInspectorTable(900.0f, 1.0f, 160.0f, {Row("a")}, 20.0f);
    EXPECT_FLOAT_EQ(build.labelWidth, 160.0f);
    EXPECT_FLOAT_EQ(build.valueWidth, 740.0f);
}

TEST(InspectorTableTests, TheScaleAppliesToBothColumns)
{
    // At a higher DPI the surface arrives in larger pixels and both columns scale with it.
    const auto build = BuildInspectorTable(1800.0f, 2.0f, 0.0f, {Row("a")}, 20.0f);
    EXPECT_NEAR(build.labelWidth + build.valueWidth, 1800.0f, 0.01f);
    EXPECT_GT(build.labelWidth, 80.0f * 2.0f - 0.01f);
}

TEST(InspectorTableTests, BelowTheCompactBreakpointTheValueTakesTheWholeWidth)
{
    // Compact is the inspector's rule for a panel too narrow for two columns: the label goes above the
    // value, so the value is not narrowed by the label column.
    const auto build = BuildInspectorTable(240.0f, 1.0f, 0.0f, {Row("a")}, 20.0f);
    EXPECT_FLOAT_EQ(build.valueWidth, 240.0f);
}

// ---- Rows ------------------------------------------------------------------

TEST(InspectorTableTests, OneRowIsBuiltPerVisibleSpec)
{
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f,
        {Row("a"), Row("b"), Row("c")}, 20.0f);
    ASSERT_NE(build.root, nullptr);
    EXPECT_EQ(build.rows.size(), 3u);
    EXPECT_EQ(build.root->GetChildren().size(), 3u);
}

TEST(InspectorTableTests, EachRowHasALabelAndAValueCell)
{
    // The caller fills the value cell; a row without one leaves it nowhere to put a widget.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f, {Row("a")}, 20.0f);
    ASSERT_EQ(build.rows.size(), 1u);
    EXPECT_NE(build.rows[0].row, nullptr);
    EXPECT_NE(build.rows[0].labelCell, nullptr);
    EXPECT_NE(build.rows[0].valueCell, nullptr);
    EXPECT_EQ(build.rows[0].row->GetChildren().size(), 2u);
}

TEST(InspectorTableTests, TheValueCellStartsWhereTheLabelColumnEnds)
{
    // A value cell that started at the row's origin would sit underneath the label.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 160.0f, {Row("a")}, 20.0f);
    ASSERT_EQ(build.rows.size(), 1u);
    EXPECT_FLOAT_EQ(build.rows[0].valueCell->GetLayout().offsetMin.x, 160.0f);
    EXPECT_FLOAT_EQ(build.rows[0].valueCell->GetLayout().size.x, 740.0f);
}

TEST(InspectorTableTests, RowsAreStackedVerticallyByTheirHeight)
{
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f, {Row("a"), Row("b")}, 24.0f);
    ASSERT_EQ(build.rows.size(), 2u);
    EXPECT_FLOAT_EQ(build.rows[0].row->GetLayout().offsetMin.y, 0.0f);
    EXPECT_FLOAT_EQ(build.rows[1].row->GetLayout().offsetMin.y, 24.0f);
}

TEST(InspectorTableTests, TheTableIsAsTallAsTheRowsItBuilt)
{
    // A caller placing the table in a scroll region gets a content height that matches what it drew.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f, {Row("a"), Row("b"), Row("c")}, 20.0f);
    ASSERT_NE(build.root, nullptr);
    EXPECT_FLOAT_EQ(build.root->GetLayout().size.y, 60.0f);
}

// ---- Nesting and disclosure ------------------------------------------------

TEST(InspectorTableTests, TheChildrenOfACollapsedGroupAreNotBuilt)
{
    // The rule the group's own arrow means: rows underneath it are part of what it reveals.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f,
        {Group("g", false), Row("child", 1u)}, 20.0f);
    ASSERT_EQ(build.rows.size(), 1u);
    EXPECT_EQ(build.sourceIndexes.size(), 1u);
    EXPECT_EQ(build.sourceIndexes[0], 0u);
}

TEST(InspectorTableTests, TheChildrenOfAnExpandedGroupAreBuilt)
{
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f,
        {Group("g", true), Row("child", 1u)}, 20.0f);
    ASSERT_EQ(build.rows.size(), 2u);
    ASSERT_EQ(build.sourceIndexes.size(), 2u);
    EXPECT_EQ(build.sourceIndexes[1], 1u);
}

TEST(InspectorTableTests, AGrandchildNeedsEveryOwnerAboveItOpen)
{
    // Depth two is revealed only while depth one's owner is open *and* the depth zero owner above it
    // is open. Checking only the nearest owner would show a grandchild inside a closed section.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f,
        {Group("outer", false), Group("inner", true, 1u), Row("grandchild", 2u)}, 20.0f);
    EXPECT_EQ(build.rows.size(), 1u);

    const auto open = BuildInspectorTable(900.0f, 1.0f, 0.0f,
        {Group("outer", true), Group("inner", true, 1u), Row("grandchild", 2u)}, 20.0f);
    EXPECT_EQ(open.rows.size(), 3u);
}

TEST(InspectorTableTests, ANestedRowIsIndentedByItsDepth)
{
    // Indentation is what makes a nested property read as belonging to its owner.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 160.0f,
        {Group("g", true), Row("child", 1u)}, 20.0f);
    ASSERT_EQ(build.rows.size(), 2u);
    EXPECT_FLOAT_EQ(build.rows[0].labelCell->GetLayout().offsetMin.x, 0.0f);
    EXPECT_FLOAT_EQ(build.rows[1].labelCell->GetLayout().offsetMin.x, 12.0f);
}

TEST(InspectorTableTests, AnExpandableRowShowsAnArrowAndALeafDoesNot)
{
    // An arrow that reveals nothing is a control that cannot work, which reads as broken rather than
    // as empty.
    const auto expanded = BuildInspectorTable(900.0f, 1.0f, 0.0f, {Group("g", true)}, 20.0f);
    ASSERT_EQ(expanded.rows.size(), 1u);
    EXPECT_EQ(expanded.rows[0].labelCell->GetText(), "v g");

    const auto collapsed = BuildInspectorTable(900.0f, 1.0f, 0.0f, {Group("g", false)}, 20.0f);
    ASSERT_EQ(collapsed.rows.size(), 1u);
    EXPECT_EQ(collapsed.rows[0].labelCell->GetText(), "> g");

    const auto leaf = BuildInspectorTable(900.0f, 1.0f, 0.0f, {Row("leaf")}, 20.0f);
    ASSERT_EQ(leaf.rows.size(), 1u);
    EXPECT_EQ(leaf.rows[0].labelCell->GetText(), "leaf");
}

// ---- Notes -----------------------------------------------------------------

TEST(InspectorTableTests, ANoteSpansBothColumnsAndHasNoValueCell)
{
    // The label column is a fixed width, and a note truncated to it is unreadable. A header or a read
    // only explanation therefore spans the table and has nowhere to put a value.
    InspectorTableRowSpec note;
    note.label = "Read only";
    note.spansBothColumns = true;
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f, {note}, 20.0f);
    ASSERT_EQ(build.rows.size(), 1u);
    EXPECT_EQ(build.rows[0].labelCell->GetLayout().size.x, 900.0f);
    EXPECT_EQ(build.rows[0].valueCell, nullptr);
}

// ---- Empty and degenerate --------------------------------------------------

TEST(InspectorTableTests, AnEmptySpecListBuildsNothing)
{
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f, {}, 20.0f);
    EXPECT_EQ(build.root, nullptr);
    EXPECT_TRUE(build.rows.empty());
}

TEST(InspectorTableTests, ASurfaceWithNoExtentBuildsNothing)
{
    // A panel that has not been laid out yet has no width; building rows into it would place them at
    // zero and leave them there.
    EXPECT_EQ(BuildInspectorTable(0.0f, 1.0f, 0.0f, {Row("a")}, 20.0f).root, nullptr);
    EXPECT_EQ(BuildInspectorTable(-10.0f, 1.0f, 0.0f, {Row("a")}, 20.0f).root, nullptr);
}

// ---- Identities ------------------------------------------------------------

TEST(InspectorTableTests, TwoRowsWithTheSameLabelDoNotShareAnIdentity)
{
    // Every row names its cells the same way, so without a per-row scope two rows with the same label
    // would be indistinguishable to a routed click.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 0.0f, {Row("same"), Row("same")}, 20.0f);
    ASSERT_EQ(build.rows.size(), 2u);
    EXPECT_NE(build.rows[0].labelCell->GetIdentity(), build.rows[1].labelCell->GetIdentity());
}
} // namespace NLS::UI
