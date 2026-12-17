#include "UI/Documents/UIElementFactory.h"

#include "ListView.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
ListView::ListView() = default;
ListView::~ListView() = default;

void ListView::SetModel(const ListModel* model)
{
    if (m_model == model)
        return;
    m_model = model;
    // Selection and the active row name rows of the previous model. Keeping them would
    // highlight whatever row happens to carry the same id in the new one.
    m_selected.clear();
    m_rangeAnchor.reset();
    m_activeRow.reset();
    m_scrollOffset = 0.0f;
    Touch();
}

void ListView::SetSettings(const ListViewSettings& settings)
{
    const bool geometryChanged = settings.width != m_settings.width ||
        settings.height != m_settings.height ||
        settings.rowHeight != m_settings.rowHeight;
    m_settings = settings;
    if (geometryChanged)
    {
        SetScrollOffset(m_scrollOffset);
        Touch();
    }
}

uint32_t ListView::GetRowCount() const
{
    return m_model != nullptr ? m_model->GetRowCount() : 0u;
}

bool ListView::FindRowIndex(uint64_t rowId, uint32_t& outIndex) const
{
    if (m_model == nullptr)
        return false;

    const uint32_t count = m_model->GetRowCount();
    ListRow row{};
    for (uint32_t index = 0; index < count; ++index)
    {
        row = ListRow{};
        m_model->GetRow(index, row);
        if (row.rowId == rowId)
        {
            outIndex = index;
            return true;
        }
    }
    return false;
}

bool ListView::IsRowSelectable(uint64_t rowId) const
{
    uint32_t index = 0u;
    if (!FindRowIndex(rowId, index))
        return false;

    ListRow row{};
    m_model->GetRow(index, row);
    return row.selectable && !row.isSeparator && !row.disabled;
}

bool ListView::IsRowSelected(uint64_t rowId) const
{
    return std::find(m_selected.begin(), m_selected.end(), rowId) != m_selected.end();
}

bool ListView::SelectRow(uint64_t rowId, EListSelectionMode mode)
{
    uint32_t index = 0u;
    if (!FindRowIndex(rowId, index))
        return false;
    if (!IsRowSelectable(rowId))
        return false;

    // A single-selection list cannot represent a range or an addition, so every mode
    // collapses to a replace. Anything else would leave the list in a state its own
    // settings say it cannot be in.
    if (!m_settings.allowMultiSelection)
        mode = EListSelectionMode::Replace;

    switch (mode)
    {
    case EListSelectionMode::Replace:
        m_selected.clear();
        m_selected.push_back(rowId);
        // A plain selection sets the anchor, which is what a later shift-click extends
        // from.
        m_rangeAnchor = rowId;
        break;

    case EListSelectionMode::Toggle:
        if (IsRowSelected(rowId))
        {
            m_selected.erase(std::remove(m_selected.begin(), m_selected.end(), rowId), m_selected.end());
            // Deselecting the anchor leaves none; a later shift-click then has nothing to
            // extend from and behaves as a plain click.
            if (m_rangeAnchor.has_value() && *m_rangeAnchor == rowId)
                m_rangeAnchor.reset();
        }
        else
        {
            m_selected.push_back(rowId);
            m_rangeAnchor = rowId;
        }
        break;

    case EListSelectionMode::Range:
    {
        uint32_t anchorIndex = index;
        if (m_rangeAnchor.has_value())
        {
            uint32_t found = 0u;
            if (FindRowIndex(*m_rangeAnchor, found))
                anchorIndex = found;
        }
        else
        {
            // No anchor yet: the first range gesture behaves as a plain selection and
            // becomes the anchor itself, which is what a user expects from a first click.
            m_rangeAnchor = rowId;
        }
        ApplyRangeSelection(anchorIndex, index);
        break;
    }
    }

    m_activeRow = rowId;
    Touch();
    return true;
}

bool ListView::SelectIndex(uint32_t index, EListSelectionMode mode)
{
    const auto rowId = GetRowIdAt(index);
    if (!rowId.has_value())
        return false;
    return SelectRow(*rowId, mode);
}

void ListView::ApplyRangeSelection(uint32_t anchorIndex, uint32_t targetIndex)
{
    m_selected.clear();
    if (m_model == nullptr)
        return;

    const uint32_t begin = std::min(anchorIndex, targetIndex);
    const uint32_t end = std::max(anchorIndex, targetIndex);

    ListRow row{};
    for (uint32_t index = begin; index <= end && index < m_model->GetRowCount(); ++index)
    {
        row = ListRow{};
        m_model->GetRow(index, row);
        // A separator inside the range is not selected, but it does not break the range
        // either: the range is positional, and skipping a divider is less surprising
        // than refusing the whole gesture.
        if (!row.selectable || row.isSeparator || row.disabled)
            continue;
        m_selected.push_back(row.rowId);
    }
}

bool ListView::ApplySelectionGesture(uint64_t rowId, EListSelectionMode mode)
{
    return SelectRow(rowId, mode);
}

void ListView::ClearSelection()
{
    if (m_selected.empty())
        return;
    m_selected.clear();
    m_rangeAnchor.reset();
    // The active row survives: focus and selection are different things, and a host
    // clearing a selection does not mean the user moved away from where they were.
    Touch();
}

void ListView::ClearActive()
{
    if (!m_activeRow.has_value())
        return;
    m_activeRow.reset();
    m_rangeAnchor.reset();
    Touch();
}

bool ListView::SelectAll()
{
    // A single-selection list cannot represent "everything selected", so this refuses
    // rather than silently selecting one row.
    if (!m_settings.allowMultiSelection || m_model == nullptr)
        return false;

    m_selected.clear();
    const uint32_t count = m_model->GetRowCount();
    ListRow row{};
    for (uint32_t index = 0; index < count; ++index)
    {
        row = ListRow{};
        m_model->GetRow(index, row);
        if (!row.selectable || row.isSeparator || row.disabled)
            continue;
        m_selected.push_back(row.rowId);
    }
    Touch();
    return true;
}

std::optional<uint32_t> ListView::NextSelectableIndex(uint32_t from, int32_t delta) const
{
    if (m_model == nullptr || delta == 0)
        return std::nullopt;

    const uint32_t count = m_model->GetRowCount();
    if (count == 0u)
        return std::nullopt;

    // Step in the requested direction until a selectable row is found or the range runs
    // out. Separators and disabled rows are skipped, which is what makes arrow navigation
    // in a sectioned list land on real entries.
    int64_t index = static_cast<int64_t>(from) + delta;
    ListRow row{};
    while (index >= 0 && index < static_cast<int64_t>(count))
    {
        row = ListRow{};
        m_model->GetRow(static_cast<uint32_t>(index), row);
        if (row.selectable && !row.isSeparator && !row.disabled)
            return static_cast<uint32_t>(index);
        index += delta;
    }
    return std::nullopt;
}

std::optional<uint32_t> ListView::EdgeSelectableIndex(bool toEnd) const
{
    if (m_model == nullptr)
        return std::nullopt;

    const uint32_t count = m_model->GetRowCount();
    if (count == 0u)
        return std::nullopt;

    ListRow row{};
    if (toEnd)
    {
        for (uint32_t index = count; index > 0u; --index)
        {
            row = ListRow{};
            m_model->GetRow(index - 1u, row);
            if (row.selectable && !row.isSeparator && !row.disabled)
                return index - 1u;
        }
    }
    else
    {
        for (uint32_t index = 0; index < count; ++index)
        {
            row = ListRow{};
            m_model->GetRow(index, row);
            if (row.selectable && !row.isSeparator && !row.disabled)
                return index;
        }
    }
    return std::nullopt;
}

bool ListView::StepActive(int32_t delta, bool extendSelection)
{
    if (!m_settings.keyboardNavigation)
        return false;

    uint32_t currentIndex = 0u;
    if (m_activeRow.has_value() && !FindRowIndex(*m_activeRow, currentIndex))
        return false;

    // With no active row, a downward step starts at the first row and an upward step at
    // the last, which is what makes arrow keys work on a list nobody has clicked yet.
    //
    // The edge to start from is the opposite of the direction: stepping down begins at
    // the top. Passing `delta > 0` here would land on the last row, which is the bug
    // this line had.
    if (!m_activeRow.has_value())
    {
        const auto edge = EdgeSelectableIndex(delta < 0);
        if (!edge.has_value())
            return false;
        return SelectIndex(*edge, extendSelection ? EListSelectionMode::Range : EListSelectionMode::Replace);
    }

    const auto next = NextSelectableIndex(currentIndex, delta);
    if (!next.has_value())
        return false;

    return SelectIndex(*next, extendSelection ? EListSelectionMode::Range : EListSelectionMode::Replace);
}

bool ListView::MoveActiveToEdge(bool toEnd, bool extendSelection)
{
    if (!m_settings.keyboardNavigation)
        return false;

    const auto edge = EdgeSelectableIndex(toEnd);
    if (!edge.has_value())
        return false;

    return SelectIndex(*edge, extendSelection ? EListSelectionMode::Range : EListSelectionMode::Replace);
}

std::optional<uint64_t> ListView::GetRowIdAt(uint32_t index) const
{
    if (m_model == nullptr || index >= m_model->GetRowCount())
        return std::nullopt;
    ListRow row{};
    m_model->GetRow(index, row);
    return row.rowId;
}

std::optional<uint32_t> ListView::GetIndexOfRow(uint64_t rowId) const
{
    uint32_t index = 0u;
    if (!FindRowIndex(rowId, index))
        return std::nullopt;
    return index;
}

float ListView::GetScrollRange() const
{
    if (m_model == nullptr || m_settings.height <= 0.0f)
        return 0.0f;

    const float rowHeight = std::max(1.0f, m_settings.rowHeight);
    const float contentHeight = static_cast<float>(m_model->GetRowCount()) * rowHeight;
    return std::max(0.0f, contentHeight - m_settings.height);
}

void ListView::SetScrollOffset(float offset)
{
    const float range = GetScrollRange();
    const float clamped = std::min(std::max(0.0f, offset), range);
    if (clamped == m_scrollOffset)
        return;
    m_scrollOffset = clamped;
    Touch();
}

bool ListView::RevealRow(uint64_t rowId)
{
    const auto index = GetIndexOfRow(rowId);
    if (!index.has_value())
        return false;

    const float rowHeight = std::max(1.0f, m_settings.rowHeight);
    const float rowTop = static_cast<float>(*index) * rowHeight;
    const float rowBottom = rowTop + rowHeight;

    // Scroll only when the row is actually outside the window. Centring a row that is
    // already visible moves the view for no reason the user asked for.
    if (rowTop < m_scrollOffset)
        SetScrollOffset(rowTop);
    else if (rowBottom > m_scrollOffset + m_settings.height)
        SetScrollOffset(rowBottom - m_settings.height);

    return true;
}

UIElement* ListView::BuildFrame(ListViewFrameStats* outStats)
{
    ListViewFrameStats stats{};
    if (m_model == nullptr || m_settings.width <= 0.0f || m_settings.height <= 0.0f)
    {
        m_root.reset();
        if (outStats != nullptr)
            *outStats = stats;
        return nullptr;
    }

    // One root per list, reused across frames. Rebuilding it every frame would throw away
    // the element tree the virtualisation just avoided building.
    if (m_root == nullptr)
        m_root = std::make_unique<UIElement>(UIElementType::Panel, "listRoot");
    m_root->ClearChildren();

    const float rowHeight = std::max(1.0f, m_settings.rowHeight);
    const uint32_t totalRows = m_model->GetRowCount();
    stats.selectedCount = static_cast<uint32_t>(m_selected.size());

    auto body = CreateElement(UIElementType::ScrollView, "listBody");
    auto bodyLayout = body->GetLayout();
    bodyLayout.mode = UILayoutMode::Absolute;
    bodyLayout.clipChildren = true;
    bodyLayout.size = { m_settings.width, m_settings.height };
    bodyLayout.offsetMin = { 0.0f, 0.0f };
    body->SetLayout(bodyLayout);

    if (totalRows > 0u)
    {
        const uint32_t visibleCount = static_cast<uint32_t>(
            std::ceil(m_settings.height / rowHeight));
        m_firstVisibleRow = std::min(
            static_cast<uint32_t>(std::ceil(m_scrollOffset / rowHeight)), totalRows);
        m_lastVisibleRow = visibleCount > 0u
            ? std::min(m_firstVisibleRow + visibleCount - 1u, totalRows - 1u)
            : m_firstVisibleRow;

        const uint32_t overscan = m_settings.overscanRows;
        const uint32_t begin = m_firstVisibleRow >= overscan ? m_firstVisibleRow - overscan : 0u;
        const uint32_t end = std::min(totalRows, m_firstVisibleRow + visibleCount + overscan);

        ListRow row{};
        for (uint32_t slot = begin; slot < end; ++slot)
        {
            row = ListRow{};
            m_model->GetRow(slot, row);
            const float y = static_cast<float>(slot) * rowHeight - m_scrollOffset;

            auto rowRoot = std::make_unique<UIElement>(UIElementType::ListView, "listRow");
            auto rowLayout = rowRoot->GetLayout();
            rowLayout.mode = UILayoutMode::Absolute;
            rowLayout.size = { m_settings.width, rowHeight };
            rowLayout.offsetMin = { 0.0f, y };
            rowRoot->SetLayout(rowLayout);
            rowRoot->SetName(row.text);

            auto label = CreateElement(UIElementType::Text, "listLabel");
            auto labelLayout = label->GetLayout();
            labelLayout.mode = UILayoutMode::Absolute;
            labelLayout.size = { m_settings.width, rowHeight };
            labelLayout.offsetMin = { 0.0f, 0.0f };
            label->SetLayout(labelLayout);
            label->SetText(row.text);
            label->SetName(row.text);
            (void)rowRoot->AddChild(std::move(label));

            stats.rowsBuilt = stats.rowsBuilt + 1u;
            (void)body->AddChild(std::move(rowRoot));
        }
    }

    stats.firstVisibleRow = m_firstVisibleRow;
    stats.lastVisibleRow = m_lastVisibleRow;
    stats.allRowsFit = totalRows <= static_cast<uint32_t>(std::ceil(m_settings.height / rowHeight));
    (void)m_root->AddChild(std::move(body));

    if (outStats != nullptr)
        *outStats = stats;
    return m_root.get();
}
} // namespace NLS::UI
