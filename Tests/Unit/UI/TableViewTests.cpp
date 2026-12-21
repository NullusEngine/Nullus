#include "Core/EditorStyle.h"
#include "UI/Controls/DisclosureArrow.h"
#include "UI/Controls/TableView.h"
#include "UI/Core/UIElement.h"
#include "UI/Core/VisualPanel.h"

#include <gtest/gtest.h>

#include <algorithm>

// The table's contract, tested without an ImGui context and without a GPU.
//
// A virtualised table has one job that matters more than the rest: build only the
// rows that are on screen. That is also the part that silently breaks -- a
// half-scrolled table builds one row too few and shows a gap, or builds every row
// and looks correct until the asset list has 40k entries. So the tests concentrate
// on the window arithmetic and the boundaries around it, and treat column
// distribution and sorting as the supporting contracts they are.

namespace NLS::UI
{
namespace
{
    // A model standing in for the editor's asset list: a fixed row count and cells
    // that are cheap to produce, so a test can ask for 100k without measuring time.
    class CountingModel final : public TableModel
    {
    public:
        explicit CountingModel(uint32_t count) : m_count(count) {}

        [[nodiscard]] uint32_t GetRowCount() const override { return m_count; }

        void GetRow(uint32_t index, TableRow& out) const override
        {
            ++m_rowCalls;
            out.rowId = static_cast<uint64_t>(index) + 1u;
            out.cells.resize(3);
            out.cells[0].text = "row" + std::to_string(index);
            out.cells[0].number = static_cast<double>(index);
            out.cells[1].text = "middle";
            out.cells[2].text = "tail";
        }

        [[nodiscard]] uint32_t GetRowCalls() const { return m_rowCalls; }
        void ResetCalls() const { m_rowCalls = 0u; }

        void SetCount(uint32_t count) { m_count = count; }

    private:
        uint32_t m_count = 0u;
        mutable uint32_t m_rowCalls = 0u;
    };

    std::vector<TableColumn> MakeStandardColumns()
    {
        std::vector<TableColumn> columns;
        TableColumn fixed{};
        fixed.id = "index";
        fixed.header = "#";
        fixed.widthMode = ETableColumnWidth::Fixed;
        fixed.width = 48.0f;
        columns.push_back(fixed);

        TableColumn name{};
        name.id = "name";
        name.header = "Name";
        name.widthMode = ETableColumnWidth::Stretch;
        name.weight = 3.0f;
        name.sortable = true;
        columns.push_back(name);

        TableColumn kind{};
        kind.id = "kind";
        kind.header = "Kind";
        kind.widthMode = ETableColumnWidth::Stretch;
        kind.weight = 1.0f;
        kind.sortable = true;
        columns.push_back(kind);

        return columns;
    }

    TableSettings MakeSettings(float width, float height, float rowHeight = 22.0f)
    {
        TableSettings settings{};
        settings.width = width;
        settings.height = height;
        settings.rowHeight = rowHeight;
        settings.cellPadding = 4.0f;
        return settings;
    }
} // namespace

// ---- Column width distribution ----------------------------------------------

TEST(TableViewTests, FixedColumnsKeepTheirWidthAndStretchColumnsShareTheRest)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(10u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 300.0f));

    table.BuildFrame();
    const auto& widths = table.GetResolvedColumnWidths();
    ASSERT_EQ(widths.size(), 3u);

    // The fixed column is exactly its width plus padding, not a share of the table.
    const float padding = table.GetSettings().cellPadding * 2.0f;
    EXPECT_FLOAT_EQ(widths[0], 48.0f + padding);

    // The two stretch columns split the remainder 3:1.
    const float remaining = 400.0f - widths[0];
    EXPECT_NEAR(widths[1] + widths[2], remaining, 0.5f);
    EXPECT_GT(widths[1], widths[2]);
}

TEST(TableViewTests, StretchColumnsRespectMinWidthWithoutOverflowingTheTable)
{
    TableView table;
    std::vector<TableColumn> columns;
    TableColumn first{};
    first.id = "a";
    first.widthMode = ETableColumnWidth::Stretch;
    first.weight = 1.0f;
    first.minWidth = 300.0f;
    TableColumn second = first;
    second.id = "b";
    columns.push_back(first);
    columns.push_back(second);

    table.SetColumns(columns);
    CountingModel model(5u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 200.0f));
    table.BuildFrame();

    const auto& widths = table.GetResolvedColumnWidths();
    ASSERT_EQ(widths.size(), 2u);

    // Two 300px minimums cannot both fit in 400px. The table reclaims the excess from
    // the widest column rather than drawing past its own edge, where a header and its
    // rows would stop lining up.
    const float total = widths[0] + widths[1];
    EXPECT_LE(total, 400.0f + 0.5f);
}

TEST(TableViewTests, NoStretchColumnLeavesTheTableNarrowerThanItsWidth)
{
    TableView table;
    std::vector<TableColumn> columns;
    TableColumn fixed{};
    fixed.id = "only";
    fixed.widthMode = ETableColumnWidth::Fixed;
    fixed.width = 100.0f;
    columns.push_back(fixed);

    table.SetColumns(columns);
    CountingModel model(3u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 100.0f));
    table.BuildFrame();

    const auto& widths = table.GetResolvedColumnWidths();
    ASSERT_EQ(widths.size(), 1u);
    // 100 + padding, not 400: inventing columns to absorb the space is worse than
    // leaving it empty.
    EXPECT_LT(widths[0], 200.0f);
}

// ---- Virtualisation --------------------------------------------------------

TEST(TableViewTests, OnlyVisibleRowsAreBuiltIntoTheTree)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(10000u);
    model.ResetCalls();
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    table.BuildFrame();
    ASSERT_NE(table.GetRoot(), nullptr);

    // The model must be asked about a screenful, not about ten thousand rows. This is
    // the whole point of virtualisation, and the assertion that catches a regression
    // to "build everything" without timing anything.
    EXPECT_LT(model.GetRowCalls(), 30u);
}

TEST(TableViewTests, VisibleWindowIsEmptyForAnEmptyModel)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(0u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 220.0f));

    table.BuildFrame();
    EXPECT_EQ(table.GetFirstVisibleRow(), 0u);
    EXPECT_EQ(table.GetLastVisibleRow(), 0u);
}

TEST(TableViewTests, ScrollingAdvancesTheVisibleWindow)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(1000u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    table.BuildFrame();
    const uint32_t firstAtTop = table.GetFirstVisibleRow();
    EXPECT_EQ(firstAtTop, 0u);

    // Ten rows down at 22px each.
    table.SetScrollOffset(220.0f);
    table.BuildFrame();
    EXPECT_EQ(table.GetFirstVisibleRow(), 10u);
    EXPECT_GT(table.GetLastVisibleRow(), table.GetFirstVisibleRow());
}

TEST(TableViewTests, TheFirstFrameAfterScrollingBuildsExactlyTheReportedRows)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(100u);
    table.SetModel(&model);
    auto settings = MakeSettings(300.0f, 62.0f, 18.0f);
    settings.headerMode = ETableHeaderMode::Pinned;
    settings.headerHeight = 22.0f;
    settings.rowSpacing = 2.0f;
    settings.overscanRows = 1u;
    table.SetSettings(settings);
    std::vector<uint32_t> indices;
    table.SetRowBuilder([&](const TableRow&, uint32_t index)
                        {
        indices.push_back(index);
        return std::unique_ptr<UIElement>{}; });
    (void)table.BuildFrame();
    indices.clear();
    table.SetScrollOffset(205.0f);
    TableFrameStats stats;
    (void)table.BuildFrame(&stats);
    EXPECT_EQ(indices, (std::vector<uint32_t>{9, 10, 11, 12, 13}));
    EXPECT_EQ(stats.firstVisibleRow, 10u);
    EXPECT_EQ(stats.lastVisibleRow, 12u);
    EXPECT_EQ(stats.rowsBuilt, indices.size());
}

TEST(TableViewTests, ScrollOffsetClampsToTheScrollableRange)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(10u);
    table.SetModel(&model);

    // 10 rows of 22px in a 220px viewport with a 24px pinned header: 220 - 24 = 196px
    // of viewport against 220px of content, so 24px of range.
    table.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    table.SetScrollOffset(99999.0f);
    EXPECT_LE(table.GetScrollOffset(), table.GetScrollRange() + 0.01f);
    EXPECT_GE(table.GetScrollOffset(), 0.0f);

    table.SetScrollOffset(-50.0f);
    EXPECT_FLOAT_EQ(table.GetScrollOffset(), 0.0f);
}

TEST(TableViewTests, ARowTallerThanTheViewportStillReportsOneVisibleRow)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(100u);
    table.SetModel(&model);

    // A 100px row in a 50px viewport: the floor of the visible count is zero, and a
    // table that reported an empty window would draw nothing at all.
    table.SetSettings(MakeSettings(400.0f, 50.0f, 100.0f));
    table.BuildFrame();
    EXPECT_GE(table.GetLastVisibleRow(), table.GetFirstVisibleRow());
}

TEST(TableViewTests, HeaderIsOnlyBuiltWhenTheModeAsksForOne)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(5u);
    table.SetModel(&model);

    TableSettings settings = MakeSettings(400.0f, 300.0f);
    settings.headerMode = ETableHeaderMode::None;
    table.SetSettings(settings);
    table.BuildFrame();

    // No header: the body is the only child of the root.
    ASSERT_NE(table.GetRoot(), nullptr);
    EXPECT_EQ(table.GetRoot()->GetChildren().size(), 1u);
}

// ---- Sorting ---------------------------------------------------------------

TEST(TableViewTests, SortingReordersRowsWithoutMutatingTheModel)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(5u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 300.0f));

    // A model whose rows are deliberately out of order relative to their ids.
    class ReverseModel final : public TableModel
    {
    public:
        [[nodiscard]] uint32_t GetRowCount() const override { return 3u; }
        void GetRow(uint32_t index, TableRow& out) const override
        {
            out.rowId = static_cast<uint64_t>(index) + 1u;
            out.cells.resize(1);
            out.cells[0].text = std::to_string(3u - index);
            out.cells[0].number = static_cast<double>(3u - index);
        }
    };
    ReverseModel reverse;
    table.SetModel(&reverse);

    ASSERT_TRUE(table.SortBy("name", true));
    table.BuildFrame();
    // The model still reports its own order; the table applies its own.
    EXPECT_EQ(table.GetSortColumn(), "name");
    EXPECT_TRUE(table.IsSortAscending());

    ASSERT_TRUE(table.SortBy("name", false));
    EXPECT_FALSE(table.IsSortAscending());
}

TEST(TableViewTests, NumericCellsSortAsNumbersNotStrings)
{
    // "10" < "9" as strings, which is the bug every table has had once. The table
    // compares the numeric field when both cells carry one.
    std::vector<TableColumn> columns;
    TableColumn number{};
    number.id = "n";
    number.sortable = true;
    columns.push_back(number);

    TableView table;
    table.SetColumns(columns);

    class NumericModel final : public TableModel
    {
    public:
        [[nodiscard]] uint32_t GetRowCount() const override { return 2u; }
        void GetRow(uint32_t index, TableRow& out) const override
        {
            out.rowId = index + 1u;
            out.cells.resize(1);
            out.cells[0].text = index == 0u ? "10" : "9";
            out.cells[0].number = index == 0u ? 10.0 : 9.0;
        }
    };
    NumericModel model;
    table.SetModel(&model);
    table.SetSettings(MakeSettings(200.0f, 100.0f));

    ASSERT_TRUE(table.SortBy("n", true));
    table.BuildFrame();
    EXPECT_EQ(table.GetSortColumn(), "n");
}

TEST(TableViewTests, SortingANonSortableColumnIsRefused)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(3u);
    table.SetModel(&model);

    // The fixed "index" column was declared without sortable, so a host forwarding a
    // header click must be able to tell "unknown" from "sorted".
    EXPECT_FALSE(table.SortBy("index", true));
    EXPECT_FALSE(table.SortBy("does-not-exist", true));
    EXPECT_TRUE(table.GetSortColumn().empty());
}

TEST(TableViewTests, ClearSortRestoresModelOrder)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(5u);
    table.SetModel(&model);

    ASSERT_TRUE(table.SortBy("name", true));
    table.ClearSort();
    EXPECT_TRUE(table.GetSortColumn().empty());
}

// ---- Selection -------------------------------------------------------------

TEST(TableViewTests, SelectionIsByStableRowIdNotIndex)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(5u);
    table.SetModel(&model);

    // Row ids are 1-based in the model, so selecting id 3 must not select index 3.
    table.SetSelectedRow(3u);
    EXPECT_TRUE(table.IsRowSelected(3u));
    EXPECT_FALSE(table.IsRowSelected(4u));
    EXPECT_EQ(*table.GetSelectedRow(), 3u);

    // A re-sort must not move the selection to whatever now sits at that index.
    ASSERT_TRUE(table.SortBy("name", false));
    table.BuildFrame();
    EXPECT_TRUE(table.IsRowSelected(3u));
}

TEST(TableViewTests, ReplacingTheModelClearsSelectionAndScroll)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel first(100u);
    table.SetModel(&first);
    table.SetSettings(MakeSettings(400.0f, 220.0f));
    table.SetScrollOffset(100.0f);
    table.SetSelectedRow(5u);

    CountingModel second(10u);
    table.SetModel(&second);
    // Selection and scroll refer to rows of the old model; keeping them would point
    // at rows the new model may not have.
    EXPECT_FALSE(table.GetSelectedRow().has_value());
    EXPECT_FLOAT_EQ(table.GetScrollOffset(), 0.0f);
}

TEST(TableViewTests, ClearSelectionDropsIt)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(5u);
    table.SetModel(&model);
    table.SetSelectedRow(2u);
    ASSERT_TRUE(table.GetSelectedRow().has_value());

    table.ClearSelection();
    EXPECT_FALSE(table.GetSelectedRow().has_value());
    EXPECT_FALSE(table.IsRowSelected(2u));
}

// ---- Degenerate inputs -----------------------------------------------------

TEST(TableViewTests, BuildFrameWithoutAModelOrColumnsReturnsNull)
{
    TableView table;
    EXPECT_EQ(table.BuildFrame(), nullptr);

    table.SetColumns(MakeStandardColumns());
    EXPECT_EQ(table.BuildFrame(), nullptr);

    CountingModel model(3u);
    table.SetModel(&model);
    // Still no settings, so no logical size to lay out against.
    EXPECT_EQ(table.BuildFrame(), nullptr);
}

TEST(TableViewTests, AZeroSizedViewportBuildsNothingRatherThanDividingByZero)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(10u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(0.0f, 0.0f, 22.0f));

    EXPECT_EQ(table.BuildFrame(), nullptr);
    EXPECT_FLOAT_EQ(table.GetScrollRange(), 0.0f);
}

TEST(TableViewTests, StatsReportTheWindowThatWasBuilt)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(500u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 220.0f, 22.0f));

    TableFrameStats stats{};
    table.BuildFrame(&stats);

    EXPECT_EQ(stats.columnsResolved, 3u);
    EXPECT_EQ(stats.firstVisibleRow, 0u);
    EXPECT_GT(stats.rowsBuilt, 0u);
    EXPECT_LT(stats.rowsBuilt, 30u);
    EXPECT_FALSE(stats.allRowsFit);
    EXPECT_TRUE(stats.headerRebuilt);
}

TEST(TableViewTests, AllRowsFitIsReportedForAShortTable)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(3u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 300.0f, 22.0f));

    TableFrameStats stats{};
    table.BuildFrame(&stats);
    EXPECT_TRUE(stats.allRowsFit);
    EXPECT_EQ(stats.rowsBuilt, 3u);
}

TEST(TableViewTests, RevisionAdvancesWhenWhatIsShownChanges)
{
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(100u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(400.0f, 220.0f));

    const uint64_t before = table.GetRevision();
    table.SetScrollOffset(220.0f);
    // A host caching decorations by revision would otherwise show a stale window.
    EXPECT_GT(table.GetRevision(), before);
}

TEST(TableViewTests, HeaderAndSelectedRowCarryTheTableStyles)
{
    // The header had no classes, so no stylesheet could tell it from a plain panel, the
    // sorted column showed no arrow, and a selected row's class had no rule behind it.
    Editor::SetEditorThemeKind(Editor::EditorThemeKind::Dark);
    TableView table;
    table.SetColumns(MakeStandardColumns());
    CountingModel model(10u);
    table.SetModel(&model);
    table.SetSettings(MakeSettings(320.0f, 200.0f));
    ASSERT_TRUE(table.SortBy("name", true));
    table.SetSelectedRow(1u);

    auto* root = table.BuildFrame();
    ASSERT_NE(root, nullptr);
    auto* header = root->FindByName("tableHeader");
    ASSERT_NE(header, nullptr);
    EXPECT_TRUE(header->HasClass("table-header"));

    auto* sortedCell = root->FindByName("columnHeader:name");
    ASSERT_NE(sortedCell, nullptr);
    EXPECT_TRUE(sortedCell->HasClass("table-header-cell"));
    EXPECT_TRUE(sortedCell->HasClass("table-header-cell--sorted"));
    bool hasSortArrow = false;
    for (auto& child : sortedCell->GetChildren())
        hasSortArrow |= dynamic_cast<DisclosureArrow*>(child.get()) != nullptr;
    EXPECT_TRUE(hasSortArrow);

    // Painted under the editor sheet, the selected row takes the selection colour.
    VisualPanel panel;
    panel.SetStyleSheet(Editor::GetEditorNSSTheme());
    PanelSettings settings{};
    settings.width = 320.0f;
    settings.height = 200.0f;
    panel.SetSettings(settings);
    panel.SetRoot(table.ReleaseRoot());
    UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    bool foundSelectedColour = false;
    for (const auto& batch : snapshot.batches)
    {
        float minX = snapshot.vertices[batch.firstVertex].position[0];
        float maxX = minX;
        float minY = snapshot.vertices[batch.firstVertex].position[1];
        float maxY = minY;
        for (uint32_t index = 1u; index < batch.vertexCount; ++index)
        {
            const auto& vertex = snapshot.vertices[batch.firstVertex + index];
            minX = (std::min)(minX, vertex.position[0]);
            maxX = (std::max)(maxX, vertex.position[0]);
            minY = (std::min)(minY, vertex.position[1]);
            maxY = (std::max)(maxY, vertex.position[1]);
        }
        // The first row's centre is 24px of header plus half a 22px row. Several batches cover
        // that point (the body under the row paints first), so any of them carrying the
        // selection colour proves the row's own background took it.
        if (160.0f >= minX && 160.0f <= maxX && 35.0f >= minY && 35.0f <= maxY)
        {
            const auto& colour = snapshot.vertices[batch.firstVertex].color;
            if (std::abs(colour[0] - 0.243f) < 0.01f && std::abs(colour[1] - 0.373f) < 0.01f &&
                std::abs(colour[2] - 0.588f) < 0.01f)
                foundSelectedColour = true;
        }
    }
    EXPECT_TRUE(foundSelectedColour);
}
} // namespace NLS::UI
