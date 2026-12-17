#include "UI/Documents/UIElementFactory.h"

#include "UI/Controls/TableView.h"
#include "UI/Core/UIEvent.h"
#include "UI/Controls/Button.h"
#include "UI/Controls/DisclosureArrow.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace NLS::UI
{
namespace
{
// Applies the column min/max before the result is handed out.
// Keeping this in one place matters: the header, the body and a host drawing
// separators all have to agree about where a column ends.
float ClampColumnWidth(const TableColumn& column, float width)
{
    float result = width;
    if (column.minWidth > 0.0f)
        result = std::max(result, column.minWidth);
    if (column.maxWidth > 0.0f)
        result = std::min(result, column.maxWidth);
    return std::max(0.0f, result);
}


int CompareCell(const TableCell& a, const TableCell& b)
{
    // Numeric comparison wins when both cells carry one: sorting "10" and "9" as
    // strings puts 10 first, which is the bug every table has had once.
    if (a.number.has_value() && b.number.has_value())
    {
        const double left = *a.number;
        const double right = *b.number;
        if (left < right)
            return -1;
        if (left > right)
            return 1;
        return 0;
    }
    // A cell with a number sorts before one without, so a numeric column stays
    // ordered even when some rows are empty rather than scattering the blanks.
    if (a.number.has_value() != b.number.has_value())
        return a.number.has_value() ? -1 : 1;
    return a.text.compare(b.text);
}
} // namespace

TableView::TableView() = default;
TableView::~TableView() = default;

void TableView::SetColumnWidth(std::string_view columnId, const float width)
{
    for (auto& column : m_columns)
    {
        if (column.id == columnId)
        {
            column.widthMode = ETableColumnWidth::Fixed;
            column.width = (std::max)(0.0f, width);
            ++m_revision;
            return;
        }
    }
}

float TableView::GetColumnWidth(std::string_view columnId) const
{
    for (const auto& column : m_columns)
        if (column.id == columnId)
            return column.width;
    return 0.0f;
}

void TableView::SetColumns(std::vector<TableColumn> columns)
{
    // Column width is not carried across a SetColumns call: the caller owns the
    // width it wants, and a table that second-guessed it would fight a panel that
    // re-reads a persisted layout every frame.

    m_columns = std::move(columns);
    m_orderDirty = true;
    ++m_revision;
}

void TableView::SetModel(const TableModel* model)
{
    if (m_model == model)
        return;
    m_model = model;
    m_orderDirty = true;
    m_scrollOffset = 0.0f;
    m_selectedRow.reset();
    ++m_revision;
}

void TableView::SetRowBuilder(RowBuilder builder)
{
    m_rowBuilder = std::move(builder);
    ++m_revision;
}

void TableView::SetSettings(const TableSettings& settings)
{
    // A size or row-height change invalidates the previous window: the rows that were
    // visible are not necessarily the rows that are visible now.
    const bool geometryChanged = settings.width != m_settings.width ||
        settings.height != m_settings.height ||
        settings.rowHeight != m_settings.rowHeight ||
        settings.rowSpacing != m_settings.rowSpacing ||
        settings.headerHeight != m_settings.headerHeight ||
        settings.headerMode != m_settings.headerMode;
    m_settings = settings;
    if (geometryChanged)
    {
        SetScrollOffset(m_scrollOffset);
        ++m_revision;
    }
}

float TableView::GetScrollRange() const
{
    if (m_model == nullptr)
        return 0.0f;

    const float rowHeight = std::max(1.0f, m_settings.rowHeight);
    const float rowSpacing = std::max(0.0f, m_settings.rowSpacing);
    const uint32_t rowCount = m_model->GetRowCount();
    const float contentHeight = rowCount == 0u ? 0.0f :
        static_cast<float>(rowCount) * rowHeight + static_cast<float>(rowCount - 1u) * rowSpacing;
    const float headerHeight = m_settings.headerMode == ETableHeaderMode::Pinned
        ? m_settings.headerHeight
        : 0.0f;
    const float viewport = m_settings.height - headerHeight;

    // A viewport with no height is not scrollable: there is nowhere to scroll to and
    // no row that could become visible. Reporting the whole content height here would
    // let a host park the scroll at the bottom of a table it is not showing.
    if (viewport <= 0.0f)
        return 0.0f;

    return std::max(0.0f, contentHeight - viewport);
}


void TableView::SetScrollOffset(float offset)
{
    const float range = GetScrollRange();
    const float clamped = std::min(std::max(0.0f, offset), range);
    if (clamped == m_scrollOffset)
        return;
    m_scrollOffset = clamped;
    ++m_revision;
}

bool TableView::SortBy(std::string_view columnId, bool ascending)
{
    for (const auto& column : m_columns)
    {
        if (column.id == columnId && column.sortable)
        {
            m_sortColumnId.assign(columnId);
            m_sortAscending = ascending;
            m_orderDirty = true;
            ++m_revision;
            return true;
        }
    }
    return false;
}

void TableView::ClearSort()
{
    if (m_sortColumnId.empty())
        return;
    m_sortColumnId.clear();
    m_orderDirty = true;
    ++m_revision;
}

void TableView::SetSelectedRow(uint64_t rowId)
{
    (void)SelectRow(rowId, false);
}

bool TableView::SelectRow(uint64_t rowId, bool additive)
{
    if (!m_settings.allowRowSelection)
        return false;
    if (additive && m_settings.allowMultiSelection)
    {
        const auto found = std::find(m_selectedRows.begin(), m_selectedRows.end(), rowId);
        if (found == m_selectedRows.end())
            m_selectedRows.push_back(rowId);
        else
            m_selectedRows.erase(found);
        m_selectedRow = !m_selectedRows.empty() ? std::optional<uint64_t>(rowId) : std::nullopt;
        ++m_revision;
        return true;
    }
    if (m_selectedRows.size() == 1u && m_selectedRows.front() == rowId)
        return false;
    m_selectedRows.clear();
    m_selectedRows.push_back(rowId);
    m_selectedRow = rowId;
    if (const auto index = FindOrderedIndex(rowId))
        m_selectionAnchorRow = *index;
    ++m_revision;
    return true;
}

void TableView::SetSelectedRows(const std::vector<uint64_t>& rowIds)
{
    m_selectedRows = rowIds;
    m_selectedRow = rowIds.empty() ? std::nullopt : std::optional<uint64_t>(rowIds.back());
    if (!rowIds.empty())
        m_selectionAnchorRow = FindOrderedIndex(rowIds.front());
    ++m_revision;
}

void TableView::ClearSelection()
{
    if (m_selectedRows.empty() && !m_selectedRow.has_value())
        return;
    m_selectedRows.clear();
    m_selectedRow.reset();
    m_selectionAnchorRow.reset();
    ++m_revision;
}

std::optional<uint64_t> TableView::GetSelectedRow() const
{
    return m_selectedRow;
}

bool TableView::IsRowSelected(uint64_t rowId) const
{
    return std::find(m_selectedRows.begin(), m_selectedRows.end(), rowId) != m_selectedRows.end();
}

std::optional<uint32_t> TableView::FindOrderedIndex(uint64_t rowId) const
{
    if (m_model == nullptr)
        return std::nullopt;
    const auto& order = const_cast<TableView*>(this)->GetRowOrder();
    TableRow row;
    for (uint32_t index = 0u; index < order.size(); ++index)
    {
        row.cells.clear();
        m_model->GetRow(order[index], row);
        if (row.rowId == rowId)
            return index;
    }
    return std::nullopt;
}

bool TableView::HandleKeyNavigation(const uint32_t keyCode, const uint32_t modifiers)
{
    const bool extend = (modifiers & UIInputModifierShift) != 0u;
    if (m_model == nullptr)
        return false;
    const auto& order = const_cast<TableView*>(this)->GetRowOrder();
    if (order.empty())
        return false;
    const uint32_t current = FindOrderedIndex(m_selectedRow.value_or(0u)).value_or(0u);
    uint32_t next = current;
    switch (keyCode)
    {
    case 38u: next = current > 0u ? current - 1u : 0u; break; // Up
    case 40u: next = (std::min)(current + 1u, static_cast<uint32_t>(order.size() - 1u)); break;
    case 36u: next = 0u; break; // Home
    case 35u: next = static_cast<uint32_t>(order.size() - 1u); break; // End
    default: return false;
    }
    TableRow row;
    m_model->GetRow(order[next], row);
    if (extend && m_selectionAnchorRow.has_value())
    {
        const uint32_t anchor = m_selectionAnchorRow.value();
        const uint32_t first = (std::min)(anchor, next);
        const uint32_t last = (std::max)(anchor, next);
        std::vector<uint64_t> selection;
        for (uint32_t index = first; index <= last; ++index)
        {
            TableRow selectedRow;
            m_model->GetRow(order[index], selectedRow);
            selection.push_back(selectedRow.rowId);
        }
        SetSelectedRows(selection);
        return true;
    }
    if (m_selectedRow.has_value() && *m_selectedRow == row.rowId)
        return false;
    SelectRow(row.rowId, false);
    return true;
}

float TableView::ResolveColumnWidths(float availableWidth)
{
    m_resolvedWidths.clear();
    if (m_columns.empty())
        return 0.0f;

    const float padding = m_settings.cellPadding * 2.0f;
    float consumed = 0.0f;
    float stretchWeightTotal = 0.0f;

    // Two passes: place the fixed and auto columns first, then share what is left
    // between the stretch columns in proportion to their weight. Doing it the other
    // way would let a wide fixed column push the stretch ones off the table.
    m_resolvedWidths.resize(m_columns.size(), 0.0f);
    for (size_t index = 0; index < m_columns.size(); ++index)
    {
        const auto& column = m_columns[index];
        switch (column.widthMode)
        {
        case ETableColumnWidth::Fixed:
            m_resolvedWidths[index] = ClampColumnWidth(column, column.width + padding);
            consumed += m_resolvedWidths[index];
            break;
        case ETableColumnWidth::Auto:
        {
            // "Auto" is measured from the header text only. Measuring cell content
            // would mean asking the model about every row, which is exactly what
            // virtualisation exists to avoid; a caller that needs true auto-fit sets
            // an explicit width instead.
            const float headerEstimate = static_cast<float>(column.header.size()) * 8.0f;
            m_resolvedWidths[index] = ClampColumnWidth(column, headerEstimate + padding);
            consumed += m_resolvedWidths[index];
            break;
        }
        case ETableColumnWidth::Stretch:
            stretchWeightTotal += std::max(0.0f, column.weight);
            break;
        }
    }

    float remaining = std::max(0.0f, availableWidth - consumed);
    if (stretchWeightTotal <= 0.0f)
    {
        // No stretch column: the table simply does not fill its width, which is
        // better than inventing columns to absorb it.
        return consumed;
    }

    for (size_t index = 0; index < m_columns.size(); ++index)
    {
        const auto& column = m_columns[index];
        if (column.widthMode != ETableColumnWidth::Stretch)
            continue;
        const float share = std::max(0.0f, column.weight) / stretchWeightTotal;
        m_resolvedWidths[index] = ClampColumnWidth(column, remaining * share + padding);
    }

    // A min width on a stretch column can push the total past the table. Reclaim the
    // excess from the largest column so the rows still line up with the header.
    float total = 0.0f;
    for (const float width : m_resolvedWidths)
        total += width;
    if (total > availableWidth && total > 0.0f)
    {
        const float overflow = total - availableWidth;
        size_t widest = 0u;
        for (size_t index = 1; index < m_resolvedWidths.size(); ++index)
            if (m_resolvedWidths[index] > m_resolvedWidths[widest])
                widest = index;
        m_resolvedWidths[widest] = std::max(0.0f, m_resolvedWidths[widest] - overflow);
    }

    return std::min(availableWidth, total);
}

void TableView::ApplySortOrder()
{
    const uint32_t rowCount = m_model != nullptr ? m_model->GetRowCount() : 0u;
    m_orderedRows.resize(rowCount);
    for (uint32_t index = 0; index < rowCount; ++index)
        m_orderedRows[index] = index;

    if (m_sortColumnId.empty())
    {
        m_orderDirty = false;
        return;
    }

    // Find the sort column's position once rather than per comparison.
    uint32_t sortColumn = UINT32_MAX;
    for (uint32_t index = 0; index < m_columns.size(); ++index)
    {
        if (m_columns[index].id == m_sortColumnId)
        {
            sortColumn = index;
            break;
        }
    }
    if (sortColumn == UINT32_MAX || m_model == nullptr)
    {
        m_orderDirty = false;
        return;
    }

    // Read the sort key for every row once instead of inside the comparator: pulling
    // a row from the model inside std::stable_sort means O(n log n) model calls, which
    // on a 100k-row asset list is the difference between a sort and a stall.
    struct SortKey
    {
        TableCell cell{};
        uint32_t index = 0u;
    };
    std::vector<SortKey> keys;
    keys.reserve(rowCount);
    TableRow scratch{};
    for (uint32_t index = 0; index < rowCount; ++index)
    {
        scratch.cells.clear();
        m_model->GetRow(index, scratch);
        SortKey key{};
        key.index = index;
        if (sortColumn < scratch.cells.size())
            key.cell = scratch.cells[sortColumn];
        keys.push_back(std::move(key));
    }

    const bool ascending = m_sortAscending;
    std::stable_sort(keys.begin(), keys.end(),
        [ascending](const SortKey& a, const SortKey& b)
        {
            const int comparison = CompareCell(a.cell, b.cell);
            return ascending ? comparison < 0 : comparison > 0;
        });

    for (uint32_t index = 0; index < rowCount; ++index)
        m_orderedRows[index] = keys[index].index;
    m_orderDirty = false;
}

const std::vector<uint32_t>& TableView::GetRowOrder() const
{
    // The order is rebuilt lazily so a host may call SortBy in an event handler and
    // only pay for the sort on the frame that actually draws.
    if (m_orderDirty)
        const_cast<TableView*>(this)->ApplySortOrder();
    return m_orderedRows;
}

std::unique_ptr<UIElement> TableView::ReleaseRoot()
{
    return std::move(m_root);
}

UIElement* TableView::BuildFrame(TableFrameStats* outStats)
{
    TableFrameStats stats{};
    if (m_columns.empty() || m_model == nullptr || m_settings.width <= 0.0f || m_settings.height <= 0.0f)
    {
        m_root.reset();
        if (outStats != nullptr)
            *outStats = stats;
        return nullptr;
    }

    if (m_orderDirty)
        ApplySortOrder();

    // One root per table, reused across frames. Rebuilding it every frame would throw
    // away the element tree the virtualisation just avoided building.
    if (m_root == nullptr)
        m_root = std::make_unique<UIElement>(UIElementType::Panel, "tableRoot");
    m_root->ClearChildren();

    const float available = std::max(0.0f, m_settings.width - 2.0f * 0.0f);
    const uint32_t columnsResolved = static_cast<uint32_t>(m_columns.size());
    (void)ResolveColumnWidths(available);
    stats.columnsResolved = columnsResolved;

    const bool hasPinnedHeader = m_settings.headerMode == ETableHeaderMode::Pinned;
    if (m_settings.headerMode != ETableHeaderMode::None)
        RebuildHeader(*m_root, columnsResolved);
    stats.headerRebuilt = m_settings.headerMode != ETableHeaderMode::None;

    RebuildBody(*m_root, columnsResolved);

    const float viewport = std::max(0.0f, m_settings.height - (hasPinnedHeader ? m_settings.headerHeight : 0.0f));
    const float rowHeight = std::max(1.0f, m_settings.rowHeight);
    const float rowPitch = rowHeight + std::max(0.0f, m_settings.rowSpacing);
    const float offsetWithinRow = std::fmod(m_scrollOffset, rowPitch);
    const uint32_t visibleCount = static_cast<uint32_t>(std::ceil((viewport + offsetWithinRow) / rowPitch));
    const uint32_t rowCount = static_cast<uint32_t>(m_orderedRows.size());

    m_firstVisibleRow = std::min(static_cast<uint32_t>(std::floor(m_scrollOffset / rowPitch)), rowCount);
    const uint32_t overscan = m_settings.overscanRows;
    stats.firstVisibleRow = m_firstVisibleRow;
    m_lastVisibleRow = visibleCount > 0u
        ? std::min(m_firstVisibleRow + visibleCount - 1u, rowCount == 0u ? 0u : rowCount - 1u)
        : m_firstVisibleRow;
    stats.lastVisibleRow = m_lastVisibleRow;
    (void)overscan;

    stats.allRowsFit = rowCount <= visibleCount;
    stats.rowsBuilt = rowCount == 0u ? 0u
        : (m_lastVisibleRow >= m_firstVisibleRow ? m_lastVisibleRow - m_firstVisibleRow + 1u : 0u);

    if (outStats != nullptr)
        *outStats = stats;
    return m_root.get();
}

void TableView::RebuildHeader(UIElement& parent, uint32_t columnsResolved)
{
    auto header = std::make_unique<UIElement>(UIElementType::Panel, "tableHeader");
    header->AddClass("table-header");
    auto layout = header->GetLayout();
    layout.mode = UILayoutMode::Absolute;
    layout.size = { m_settings.width, m_settings.headerHeight };
    layout.offsetMin = { 0.0f, 0.0f };
    header->SetLayout(layout);

    float x = 0.0f;
    for (uint32_t index = 0; index < columnsResolved; ++index)
    {
        const bool sortable = m_columns[index].sortable;
        auto cell = CreateElement(sortable ? UIElementType::Button : UIElementType::Text,
            "columnHeader:" + m_columns[index].id);
        cell->SetText(m_columns[index].header);
        cell->AddClass("table-header-cell");
        if (sortable && m_columns[index].id == m_sortColumnId)
        {
            // The sorted column carries sort arrow at its right edge; without it a
            // sorted table gave no sign which column (or which direction) it was sorted by.
            cell->AddClass("table-header-cell--sorted");
            auto arrow = std::make_unique<DisclosureArrow>(
                "columnHeader:" + m_columns[index].id + "/sort-arrow",
                m_sortAscending ? DisclosureArrowDirection::Up : DisclosureArrowDirection::Down);
            UILayoutParams arrowLayout;
            arrowLayout.mode = UILayoutMode::Absolute;
            arrowLayout.size = { 8.0f, 8.0f };
            arrowLayout.offsetMin = {
                m_resolvedWidths[index] - 12.0f,
                (std::max)(0.0f, (m_settings.headerHeight - 8.0f) * 0.5f) };
            arrow->SetLayout(arrowLayout);
            (void)cell->AddChild(std::move(arrow));
        }
        auto cellLayout = cell->GetLayout();
        cellLayout.mode = UILayoutMode::Absolute;
        cellLayout.size = { m_resolvedWidths[index], m_settings.headerHeight };
        cellLayout.offsetMin = { x, 0.0f };
        cell->SetLayout(cellLayout);
        if (sortable)
        {
            const std::string columnId = m_columns[index].id;
            cell->AddEventListener(UIEventType::Click, [this, columnId](UIEvent& event)
            {
                const bool ascending = m_sortColumnId == columnId ? !m_sortAscending : true;
                (void)SortBy(columnId, ascending);
                event.consumed = true;
            });
        }
        // A draggable divider at the column's right edge. It captures the
        // pointer so movement keeps arriving here even after the cursor leaves
        // the narrow strip.
        struct ColumnDrag
        {
            bool active = false;
            float startX = 0.0f;
            float startWidth = 0.0f;
        };
        auto drag = std::make_shared<ColumnDrag>();
        const std::string dragColumnId = m_columns[index].id;
        auto divider = std::make_unique<Button>("column-divider");
        auto dividerLayout = divider->GetLayout();
        dividerLayout.mode = UILayoutMode::Absolute;
        dividerLayout.size = { 4.0f, m_settings.headerHeight };
        dividerLayout.offsetMin = { x + m_resolvedWidths[index] - 2.0f, 0.0f };
        divider->SetLayout(dividerLayout);
        divider->AddClass("table-column-divider");
        divider->AddEventListener(UIEventType::PointerDown, [this, drag, dragColumnId](UIEvent& event)
        {
            drag->active = true;
            drag->startX = event.position.x;
            drag->startWidth = GetColumnWidth(dragColumnId);
            event.requestPointerCapture = true;
        });
        divider->AddEventListener(UIEventType::PointerMove, [this, drag, dragColumnId](UIEvent& event)
        {
            if (!drag->active)
                return;
            const float delta = event.position.x - drag->startX;
            SetColumnWidth(dragColumnId, drag->startWidth + delta);
            event.consumed = true;
        });
        divider->AddEventListener(UIEventType::PointerUp, [drag](UIEvent&)
        {
            drag->active = false;
        });
        (void)header->AddChild(std::move(divider));
        x += m_resolvedWidths[index];

        (void)header->AddChild(std::move(cell));
    }

    (void)parent.AddChild(std::move(header));
}

void TableView::RebuildBody(UIElement& parent, uint32_t columnsResolved)
{
    // Body is the scroll viewport: it clips to its own rect, so rows scrolled out of
    // the window are not drawn even though they exist as offsets.
    auto body = CreateElement(UIElementType::ScrollView, "tableBody");
    auto layout = body->GetLayout();
    layout.mode = UILayoutMode::Absolute;
    layout.clipChildren = true;
    const float bodyTop = m_settings.headerMode == ETableHeaderMode::Pinned ? m_settings.headerHeight : 0.0f;
    layout.size = { m_settings.width, std::max(0.0f, m_settings.height - bodyTop) };
    layout.offsetMin = { 0.0f, bodyTop };
    body->SetLayout(layout);

    const uint32_t rowCount = static_cast<uint32_t>(m_orderedRows.size());
    if (rowCount > 0u)
    {
        const float rowHeight = std::max(1.0f, m_settings.rowHeight);
        const float rowPitch = rowHeight + std::max(0.0f, m_settings.rowSpacing);
        const float offsetWithinRow = std::fmod(m_scrollOffset, rowPitch);
        const uint32_t visibleCount = static_cast<uint32_t>(
            std::ceil((std::max(0.0f, layout.size.y) + offsetWithinRow) / rowPitch));
        const uint32_t first = m_firstVisibleRow;
        const uint32_t overscan = m_settings.overscanRows;
        const uint32_t begin = first >= overscan ? first - overscan : 0u;
        const uint32_t end = std::min(rowCount, first + visibleCount + overscan);

        TableRow row{};
        for (uint32_t slot = begin; slot < end; ++slot)
        {
            row.cells.clear();
            const uint32_t modelIndex = m_orderedRows[slot];
            m_model->GetRow(modelIndex, row);

            const float y = static_cast<float>(slot) * rowPitch - m_scrollOffset;
            auto rowRoot = m_rowBuilder ? m_rowBuilder(row, modelIndex) : nullptr;
            const bool customRow = rowRoot != nullptr;
            if (!rowRoot)
                rowRoot = std::make_unique<UIElement>(UIElementType::Panel, "row");
            auto rowLayout = rowRoot->GetLayout();
            // A row template's mode arranges its own contents. Position the row in
            // the table without replacing that authored layout mode.
            rowLayout.positionType = UIPositionType::Absolute;
            rowLayout.size = { m_settings.width, rowHeight };
            rowLayout.offsetMin = { 0.0f, y };
            rowRoot->SetLayout(rowLayout);
            rowRoot->AddClass("table-row");
            rowRoot->SetInteractive(true);
            const uint64_t rowId = row.rowId;
            if (IsRowSelected(rowId))
                rowRoot->AddClass("table-row--selected");
            if (m_settings.allowRowSelection)
                rowRoot->AddEventListener(UIEventType::Click, [this, rowId](UIEvent& event)
            {
                const bool additive = (event.modifiers &
                    (UIInputModifierShift | UIInputModifierControl)) != 0u;
                SelectRow(rowId, additive);
                event.consumed = true;
            });

            if (!customRow)
            {
                float x = 0.0f;
                for (uint32_t column = 0; column < columnsResolved; ++column)
                {
                    auto cell = CreateElement(UIElementType::Text, "cell");
                    auto cellLayout = cell->GetLayout();
                    cellLayout.mode = UILayoutMode::Absolute;
                    cellLayout.size = { m_resolvedWidths[column], rowHeight };
                    cellLayout.offsetMin = { x, 0.0f };
                    cell->SetLayout(cellLayout);
                    x += m_resolvedWidths[column];

                    if (column < row.cells.size())
                    {
                        cell->SetText(row.cells[column].text);
                        cell->SetName(row.cells[column].text);
                    }

                    (void)rowRoot->AddChild(std::move(cell));
                }
            }

            (void)body->AddChild(std::move(rowRoot));
        }
    }

    (void)parent.AddChild(std::move(body));
}

void TableView::TouchVisibleWindow()
{
    ++m_revision;
}
} // namespace NLS::UI
