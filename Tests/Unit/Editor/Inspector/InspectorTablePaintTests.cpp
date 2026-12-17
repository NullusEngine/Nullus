#include "UI/Controls/InspectorTable.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"

#include <gtest/gtest.h>

// Whether the table a panel builds can actually be painted.
//
// The builder's own tests check the geometry it reports -- rows, cells, widths -- but none of them hand
// the tree to a panel, so a tree the builder produces and the painter cannot survive went unnoticed.
// This is the test that would have caught it: build, arrange and paint, and require the snapshot to
// come out with something in it.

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

    InspectorTableRowSpec Note(const std::string& label)
    {
        InspectorTableRowSpec spec;
        spec.label = label;
        spec.spansBothColumns = true;
        return spec;
    }
} // namespace

TEST(InspectorTablePaintTests, ABuiltTableCanBePainted)
{
    // The whole path a panel takes: build, hand to a panel, paint. A tree the builder produces and the
    // painter cannot walk is a table that draws nothing in the editor and crashes the frame.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 160.0f, {Row("a"), Row("b")}, 20.0f);
    ASSERT_NE(build.root, nullptr);

    VisualPanel panel;
    panel.SetRoot(std::move(const_cast<InspectorTableBuild&>(build).root));
    panel.SetSettings({900.0f, 40.0f, 1.0f, 1u});

    UIDrawSnapshot snapshot;
    EXPECT_TRUE(panel.BuildFrame(snapshot));
    // The cells are transparent panels carrying text, so a table with no text of its own paints no
    // geometry -- the rows are still there, and the frame still succeeds.
    EXPECT_GT(snapshot.diagnostics.nodeCount, 0u);
}

TEST(InspectorTablePaintTests, ATableWithANoteCanBePainted)
{
    // The note path builds a label cell spanning both columns and no value cell; it is a different tree
    // shape from an ordinary row and has to be paintable on its own.
    const auto build = BuildInspectorTable(900.0f, 1.0f, 160.0f,
        {Note("Read only"), Row("a")}, 20.0f);
    ASSERT_NE(build.root, nullptr);

    VisualPanel panel;
    panel.SetRoot(std::move(const_cast<InspectorTableBuild&>(build).root));
    panel.SetSettings({900.0f, 40.0f, 1.0f, 1u});

    UIDrawSnapshot snapshot;
    EXPECT_TRUE(panel.BuildFrame(snapshot));
}

TEST(InspectorTablePaintTests, ATableWithANestedRowCanBePainted)
{
    // The nested path indents a label inside its cell, which is the shape a struct's children take.
    InspectorTableRowSpec parent = Row("g");
    parent.expandable = true;
    parent.expanded = true;

    const auto build = BuildInspectorTable(900.0f, 1.0f, 160.0f, {parent, Row("child", 1u)}, 20.0f);
    ASSERT_NE(build.root, nullptr);

    VisualPanel panel;
    panel.SetRoot(std::move(const_cast<InspectorTableBuild&>(build).root));
    panel.SetSettings({900.0f, 40.0f, 1.0f, 1u});

    UIDrawSnapshot snapshot;
    EXPECT_TRUE(panel.BuildFrame(snapshot));
}

TEST(InspectorTablePaintTests, ManyRowsCanBePainted)
{
    // The case the editor actually hit: twenty rows at the editor's own width and row height.
    std::vector<InspectorTableRowSpec> specs;
    for (size_t index = 0u; index < 20u; ++index)
        specs.push_back(Row("row" + std::to_string(index)));

    const auto build = BuildInspectorTable(350.0f, 1.0f, 0.0f, specs, 22.0f);
    ASSERT_NE(build.root, nullptr);
    // The table is as tall as its rows; a zero height would leave the panel nothing to paint into.
    EXPECT_GT(build.root->GetLayout().size.y, 0.0f);

    VisualPanel panel;
    panel.SetRoot(std::move(const_cast<InspectorTableBuild&>(build).root));
    panel.SetSettings({350.0f, 440.0f, 1.0f, 1u});

    UIDrawSnapshot snapshot;
    EXPECT_TRUE(panel.BuildFrame(snapshot));
}

TEST(InspectorTablePaintTests, AConnectedRowUnderACollapsedParentIsNotBuilt)
{
    // The shape the editor's projection produces: an expanded struct with a child, and a collapsed one
    // whose child is therefore absent. Flattening filters those out before the table sees them.
    InspectorTableRowSpec open = Row("open");
    open.expandable = true;
    open.expanded = true;
    InspectorTableRowSpec closed = Row("closed");
    closed.expandable = true;
    closed.expanded = false;

    const auto build = BuildInspectorTable(350.0f, 1.0f, 0.0f,
        {open, Row("childA", 1u), closed, Row("childB", 1u)}, 22.0f);
    ASSERT_NE(build.root, nullptr);
    EXPECT_EQ(build.rows.size(), 3u);

    VisualPanel panel;
    panel.SetRoot(std::move(const_cast<InspectorTableBuild&>(build).root));
    panel.SetSettings({350.0f, 66.0f, 1.0f, 1u});

    UIDrawSnapshot snapshot;
    EXPECT_TRUE(panel.BuildFrame(snapshot));
}
} // namespace NLS::UI
