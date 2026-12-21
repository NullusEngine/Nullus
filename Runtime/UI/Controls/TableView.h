#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/Core/UIElement.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::UI
{
// How a column decides its width.
//
// Three modes rather than one, because the two things a table actually needs are
// opposites: an index or a checkbox column must be a fixed number of pixels no
// matter how wide the panel gets, while the name column must take whatever is left.
// Expressing both as a single "width" field forces one of them to be recomputed
// every frame.
enum class ETableColumnWidth : uint8_t
{
    // Exactly `width` pixels, whatever the available space.
    Fixed,
    // A share of the leftover space, in proportion to `weight` against the other
    // stretch columns. Only consulted after the fixed and auto columns are placed.
    Stretch,
    // The widest cell in the column, up to `maxWidth`. Requires measuring content,
    // which is why it is opt-in rather than the default.
    Auto
};

struct TableColumn
{
    // Stable identity for sorting and for remembering column width across frames.
    // A caller that keys selection by column index breaks as soon as a column is
    // inserted in the middle, which is exactly what the asset browser does.
    std::string id;
    std::string header;

    ETableColumnWidth widthMode = ETableColumnWidth::Stretch;
    float width = 0.0f;
    float weight = 1.0f;
    float minWidth = 0.0f;
    float maxWidth = 0.0f;

    // Headers only exist if the host asks for them; a table of three rows does not
    // need one, and reserving the pixels for it would be waste.
    bool sortable = false;
    UIAlign headerAlign = UIAlign::Start;
    UIAlign cellAlign = UIAlign::Start;
};

// What a cell wants to show. A string rather than a callback, because a table that
// receives callbacks per cell ends up calling into panel state for every visible
// row on every frame, which is what a virtualised table exists to avoid.
struct TableCell
{
    std::string text;
    // Numeric cells sort numerically even though they carry text: sorting "10" and
    // "9" as strings puts 10 before 9, which is the most common table bug there is.
    std::optional<double> number;
    // A colour or icon id the host resolves. Keeping it opaque to the core is what
    // lets the same table serve the editor and a runtime canvas.
    uint32_t decorationId = 0u;
};

// One row, as the model supplies it. The table does not own rows: the caller's
// model stays the source of truth, and the table asks only about the rows it is
// about to draw.
struct TableRow
{
    // Stable identity. Selection and expanded state survive a re-sort only if this
    // is stable, which is why it is not the row's current index.
    uint64_t rowId = 0u;

    // Cells in column order. A model that returns fewer cells than columns leaves
    // the remainder blank rather than failing, so a partially populated row still
    // renders.
    std::vector<TableCell> cells;

    // Presenting a row as a group header rather than data: no cells, spans the
    // width, not selectable.
    bool group = false;
    // Group rows only: whether the group is open. The table reports the toggle and
    // the model decides what rows exist.
    bool expanded = true;
    int32_t depth = 0;

    bool selectable = true;
};

// The caller's data source. Virtualisation means the table cannot know the row
// count up front without asking, so these two calls are the entire contract.
class TableModel
{
public:
    virtual ~TableModel() = default;

    // How many rows exist, in total -- not how many are visible.
    [[nodiscard]] virtual uint32_t GetRowCount() const = 0;

    // Fills `out` for row `index` in model order. Called only for rows the table is
    // about to draw, which is what keeps a 100k-row asset list cheap.
    virtual void GetRow(uint32_t index, TableRow& out) const = 0;
};

// Where the header sits relative to the body: pinned, or scrolling with the rows.
enum class ETableHeaderMode : uint8_t
{
    // The header is not part of the scrolling body, so it stays visible while rows
    // scroll. This is what makes a long table readable.
    Pinned,
    // Nothing is pinned. Simpler, and right for short tables.
    Scrolling,
    // No header at all.
    None
};

// Everything about how one table is laid out and what it is currently showing.
struct TableSettings
{
    // Logical size the table lays out against. The host sets this from its surface.
    float width = 0.0f;
    float height = 0.0f;

    // Rows fully outside this band are not built into the element tree at all. The
    // overscan keeps a partially scrolled row from popping as it enters.
    float rowHeight = 22.0f;
    float rowSpacing = 0.0f;
    float headerHeight = 24.0f;
    uint32_t overscanRows = 2u;

    ETableHeaderMode headerMode = ETableHeaderMode::Pinned;

    // Total width of cell padding, per side. Applied inside the column width so a
    // column of "width 80" is 80 including its padding rather than plus it.
    float cellPadding = 8.0f;

    bool zebraStripes = false;
    bool allowRowSelection = true;
    bool allowMultiSelection = false;
};

// What the table reports after a frame, so a host can decide whether to rebuild it.
struct TableFrameStats
{
    // Rows the model was asked about, which is roughly the visible count plus a
    // partial row on each edge -- not the row count.
    uint32_t rowsBuilt = 0u;
    uint32_t columnsResolved = 0u;
    uint32_t firstVisibleRow = 0u;
    uint32_t lastVisibleRow = 0u;
    // True when every row fits and no scrolling exists.
    bool allRowsFit = false;
    bool headerRebuilt = false;
};

// A virtualised, sortable, multi-column table.
//
// What this owns and what it does not: it owns column widths, the visible row window,
// the header, selection state and the sort order it was last asked to apply. It does
// not own the data, does not draw, and does not know about ImGui. Those three
// omissions are why both the editor and a runtime canvas can drive it.
//
// Virtualisation is the point of the whole thing: the editor's asset browser holds
// tens of thousands of rows, and building an element per row per frame is what makes
// such a panel unusable. Only the rows inside the scroll window become elements.
class NLS_UI_API TableView final
{
public:
    using RowBuilder = std::function<std::unique_ptr<UIElement>(const TableRow&, uint32_t modelIndex)>;

    TableView();
    ~TableView();

    TableView(const TableView&) = delete;
    TableView& operator=(const TableView&) = delete;

    // Replaces the column set. Column width is preserved across a call when the
    // column id survives, so a panel that rebuilds its columns each frame does not
    // lose the user's manual resize.
    void SetColumns(std::vector<TableColumn> columns);
    void SetColumnWidth(std::string_view columnId, float width);
    [[nodiscard]] float GetColumnWidth(std::string_view columnId) const;
    [[nodiscard]] const std::vector<TableColumn>& GetColumns() const { return m_columns; }
    [[nodiscard]] uint32_t GetColumnCount() const { return static_cast<uint32_t>(m_columns.size()); }

    // Attaches the data source. Non-owning: the model outlives the table or the
    // caller clears it first.
    void SetModel(const TableModel* model);
    [[nodiscard]] const TableModel* GetModel() const { return m_model; }
    void SetRowBuilder(RowBuilder builder);

    // Replaces the layout settings. Changing the size or row height invalidates the
    // previous window, so the next frame recomputes which rows are visible.
    void SetSettings(const TableSettings& settings);
    [[nodiscard]] const TableSettings& GetSettings() const { return m_settings; }

    // Sets the scroll position in pixels, clamping to the scrollable range. The
    // table owns the clamp because only it knows the row height and count.
    void SetScrollOffset(float offset);
    [[nodiscard]] float GetScrollOffset() const { return m_scrollOffset; }
    [[nodiscard]] float GetScrollRange() const;

    // Sorts by a column id. Returns false when the id is not a sortable column, so a
    // host that forwards a header click can tell "unknown column" from "sorted".
    //
    // Sorting reorders the row indices the table reports, not the model: the model
    // stays authoritative, and a caller that mutates it between frames sees the new
    // order on the next frame.
    [[nodiscard]] bool SortBy(std::string_view columnId, bool ascending);
    void ClearSort();
    [[nodiscard]] const std::string& GetSortColumn() const { return m_sortColumnId; }
    [[nodiscard]] bool IsSortAscending() const { return m_sortAscending; }

    // Selection, by stable row id rather than index, so it survives a re-sort or a
    // model refresh that inserts rows.
    void SetSelectedRow(uint64_t rowId);
    void SetSelectedRows(const std::vector<uint64_t>& rowIds);
    bool SelectRow(uint64_t rowId, bool additive);
    void ClearSelection();
    [[nodiscard]] std::optional<uint64_t> GetSelectedRow() const;
    [[nodiscard]] const std::vector<uint64_t>& GetSelectedRows() const { return m_selectedRows; }
    [[nodiscard]] bool IsRowSelected(uint64_t rowId) const;

    // Keyboard navigation used by the retained wrapper. Up/Down/Home/End
    // move the selected row through the visible order.
    bool HandleKeyNavigation(uint32_t keyCode, uint32_t modifiers);

    // Builds the element tree for this frame and returns its root, or null when
    // there is nothing to show.
    //
    // The root is owned by the table, so the caller does not free it. It is reused
    // across frames -- rebuilding the whole tree every frame would defeat the
    // virtualisation it implements. `outStats` reports what the frame cost.
    [[nodiscard]] UIElement* BuildFrame(TableFrameStats* outStats = nullptr);

    // The root built by the last BuildFrame, or null before the first one.
    [[nodiscard]] UIElement* GetRoot() const { return m_root.get(); }
    [[nodiscard]] std::unique_ptr<UIElement> ReleaseRoot();

    // Resolved column widths from the last BuildFrame, in logical pixels. Exposed so
    // a host can draw column separators without re-deriving the distribution.
    [[nodiscard]] const std::vector<float>& GetResolvedColumnWidths() const { return m_resolvedWidths; }

    // The visible row window from the last frame. Useful for a host that wants to
    // know whether a row is reachable before scrolling to it.
    [[nodiscard]] uint32_t GetFirstVisibleRow() const { return m_firstVisibleRow; }
    [[nodiscard]] uint32_t GetLastVisibleRow() const { return m_lastVisibleRow; }

    // Bumped when the visible window, the sort or the selection changes. A host
    // comparing this across frames can skip rebuilding decorations.
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

private:
    void ApplySortOrder();
    [[nodiscard]] float ResolveColumnWidths(float availableWidth);
    void RebuildHeader(UIElement& parent, uint32_t columnsResolved);
    /** @brief Builds table rows from the current viewport.
     * @param parent Table root receiving the clipped body.
     * @param columnsResolved Number of columns with resolved widths.
     * @param stats Receives the same row interval used for building.
     */
    void RebuildBody(UIElement& parent, uint32_t columnsResolved, TableFrameStats& stats);
    [[nodiscard]] const std::vector<uint32_t>& GetRowOrder() const;
    [[nodiscard]] std::optional<uint32_t> FindOrderedIndex(uint64_t rowId) const;

    std::vector<TableColumn> m_columns;
    const TableModel* m_model = nullptr;
    RowBuilder m_rowBuilder;
    TableSettings m_settings{};

    float m_scrollOffset = 0.0f;
    std::vector<float> m_resolvedWidths;

    // Row indices in display order, after sorting. Kept separate from the model's
    // own order so the model is never mutated by a column click.
    std::vector<uint32_t> m_orderedRows;
    bool m_orderDirty = true;

    std::string m_sortColumnId;
    bool m_sortAscending = true;

    std::optional<uint64_t> m_selectedRow;
    std::vector<uint64_t> m_selectedRows;
    std::optional<uint32_t> m_selectionAnchorRow;

    uint32_t m_firstVisibleRow = 0u;
    uint32_t m_lastVisibleRow = 0u;

    std::unique_ptr<UIElement> m_root;
    uint64_t m_revision = 0u;
};
} // namespace NLS::UI
