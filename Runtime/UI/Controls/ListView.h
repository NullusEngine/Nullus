#pragma once

#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"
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
// One row as the caller's model supplies it.
struct ListRow
{
    // Stable identity. Selection is keyed by this, not by index, so it survives a
    // model refresh that inserts or removes rows above the selected one.
    uint64_t rowId = 0u;

    std::string text;

    // Opaque to the core: the host resolves it to an icon or a colour.
    uint32_t decorationId = 0u;

    // A row that draws as a separator or a section label: not selectable, and skipped
    // by keyboard navigation so the arrow keys do not stop on it.
    bool isSeparator = false;

    bool selectable = true;

    // Disabled rows are drawn dimmed and refuse selection, but they still occupy a slot
    // in the list -- unlike a filtered-out row, which has no slot at all.
    bool disabled = false;
};

// The caller's data source. Two calls, same shape as the table's, because a list is
// a table with one column.
class ListModel
{
public:
    virtual ~ListModel() = default;

    [[nodiscard]] virtual uint32_t GetRowCount() const = 0;
    virtual void GetRow(uint32_t index, ListRow& out) const = 0;
};

struct ListViewSettings
{
    float width = 0.0f;
    float height = 0.0f;

    float rowHeight = 22.0f;
    // Rows outside the scroll window are not built into the element tree at all. The
    // overscan keeps a partially scrolled row from popping as it enters.
    uint32_t overscanRows = 2u;

    // Multi-selection mode. Off means any selection replaces the previous one, which is
    // what most single-purpose lists want.
    bool allowMultiSelection = false;

    // Whether the list owns its own keyboard navigation. A host that forwards arrow keys
    // itself sets this false and drives selection through the Set/Select API instead.
    bool keyboardNavigation = true;

    bool zebraStripes = false;
};

// How a selection gesture combines with the existing selection.
//
// Expressed as a mode rather than as "shift is down, ctrl is down" because the list is
// the only thing that should decide what those modifiers mean for it. A host maps its
// own input onto these.
enum class EListSelectionMode : uint8_t
{
    // Replace everything with the target row. A plain click.
    Replace,
    // Add or remove the target row, leaving the rest. Ctrl-click.
    Toggle,
    // Select the range between the anchor row and the target, replacing the rest.
    // Shift-click.
    Range
};

struct ListViewFrameStats
{
    uint32_t rowsBuilt = 0u;
    uint32_t firstVisibleRow = 0u;
    uint32_t lastVisibleRow = 0u;
    uint32_t selectedCount = 0u;
    bool allRowsFit = false;
};

// A virtualised single-column list with multi-selection.
//
// What makes this different from a table with one column: selection semantics and the
// active row. A table is about presenting rows; a list is about picking one or more of
// them, and the rules for that -- what a plain click does, what ctrl-click does to an
// existing range, where the anchor sits after a shift-click -- are what a list owns and
// a host should not re-implement. Third-party list implementations get those rules
// subtly different, which is why a user notices.
//
// What it does not own: the row data, drawing, or ImGui. Virtualisation is the same
// scheme as the table and the tree: only the rows in the scroll window become elements.
class NLS_UI_API ListView final
{
public:
    ListView();
    ~ListView();

    ListView(const ListView&) = delete;
    ListView& operator=(const ListView&) = delete;

    // Attaches the data source. Non-owning. Replacing the model clears selection,
    // because the ids refer to rows of the previous model.
    void SetModel(const ListModel* model);
    [[nodiscard]] const ListModel* GetModel() const { return m_model; }

    void SetSettings(const ListViewSettings& settings);
    [[nodiscard]] const ListViewSettings& GetSettings() const { return m_settings; }

    // Selects one row, combining with the existing selection according to `mode`.
    //
    // The active row follows the selection: whatever was just clicked or stepped onto is
    // active. That separation matters for a host drawing two different highlights -- a
    // selection colour and a focus ring -- and for a keyboard user who moved focus away
    // without changing what is selected.
    [[nodiscard]] bool SelectRow(uint64_t rowId, EListSelectionMode mode = EListSelectionMode::Replace);

    // Selects by row index rather than id, which is what keyboard navigation has to
    // work with. Returns false when the index is out of range or the row refuses
    // selection.
    [[nodiscard]] bool SelectIndex(uint32_t index, EListSelectionMode mode = EListSelectionMode::Replace);

    // Clears every selected row but keeps the active row, because focus and selection
    // are different things: a host may want a focused list with nothing picked.
    void ClearSelection();

    // Drops the active row as well. A list that lost focus reports this.
    void ClearActive();

    [[nodiscard]] bool IsRowSelected(uint64_t rowId) const;
    [[nodiscard]] const std::vector<uint64_t>& GetSelectedRows() const { return m_selected; }
    [[nodiscard]] uint32_t GetSelectedCount() const { return static_cast<uint32_t>(m_selected.size()); }

    // The row that gestures act on. Not necessarily selected: after ClearSelection the
    // active row is still where the user was.
    [[nodiscard]] std::optional<uint64_t> GetActiveRow() const { return m_activeRow; }

    // Moves the active row by `delta` slots, skipping separators and disabled rows, and
    // selecting it when the list is the selection authority. Returns false when the move
    // hit an end.
    [[nodiscard]] bool StepActive(int32_t delta, bool extendSelection = false);

    // Moves the active row to the first or last selectable row. Home and End.
    [[nodiscard]] bool MoveActiveToEdge(bool toEnd, bool extendSelection = false);

    // Selects every selectable row. Returns false when multi-selection is off, because
    // a single-selection list cannot represent the result.
    [[nodiscard]] bool SelectAll();

    // A selection gesture at a row id, carrying the mode the host derived from its own
    // modifiers. Kept separate from SelectRow so a host that wants raw control has it.
    [[nodiscard]] bool ApplySelectionGesture(uint64_t rowId, EListSelectionMode mode);

    void SetScrollOffset(float offset);
    [[nodiscard]] float GetScrollOffset() const { return m_scrollOffset; }
    [[nodiscard]] float GetScrollRange() const;

    // Scrolls so the row is inside the window. Returns false when the row is not in the
    // model.
    [[nodiscard]] bool RevealRow(uint64_t rowId);

    // Builds the element tree for this frame. Returns null when there is nothing to show.
    [[nodiscard]] UIElement* BuildFrame(ListViewFrameStats* outStats = nullptr);
    [[nodiscard]] UIElement* GetRoot() const { return m_root.get(); }

    // The row id at a model index, or nullopt when out of range. The host needs this to
    // map a pointer position, which resolves to an index, back to an id.
    [[nodiscard]] std::optional<uint64_t> GetRowIdAt(uint32_t index) const;
    [[nodiscard]] std::optional<uint32_t> GetIndexOfRow(uint64_t rowId) const;

    [[nodiscard]] uint32_t GetFirstVisibleRow() const { return m_firstVisibleRow; }
    [[nodiscard]] uint32_t GetLastVisibleRow() const { return m_lastVisibleRow; }

    // Bumped when the selection, the active row or the visible window changes.
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

private:
    [[nodiscard]] uint32_t GetRowCount() const;
    [[nodiscard]] bool IsRowSelectable(uint64_t rowId) const;
    [[nodiscard]] bool FindRowIndex(uint64_t rowId, uint32_t& outIndex) const;
    [[nodiscard]] std::optional<uint32_t> NextSelectableIndex(uint32_t from, int32_t delta) const;
    [[nodiscard]] std::optional<uint32_t> EdgeSelectableIndex(bool toEnd) const;
    void ApplyRangeSelection(uint32_t anchorIndex, uint32_t targetIndex);
    void Touch() { ++m_revision; }

    const ListModel* m_model = nullptr;
    ListViewSettings m_settings{};

    // Selection is a set of ids, kept as a vector because a list selection is small and
    // iteration order does not matter. A host that needs order should sort by row index.
    std::vector<uint64_t> m_selected;

    // The anchor a range selection extends from. Set when a plain click or a keyboard
    // step lands, and deliberately not moved by a shift-click: extending a range twice
    // must keep referring to the same origin, which is the rule every list follows.
    std::optional<uint64_t> m_rangeAnchor;
    std::optional<uint64_t> m_activeRow;

    float m_scrollOffset = 0.0f;
    uint32_t m_firstVisibleRow = 0u;
    uint32_t m_lastVisibleRow = 0u;

    std::unique_ptr<UIElement> m_root;
    uint64_t m_revision = 0u;
};
} // namespace NLS::UI
