#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace NLS::UI
{
// What a collection's toolbar or context menu asks it to do.
//
// An enum rather than a set of separate entry points because a host has to be able to queue the action before
// it has the data to carry it out: a menu item is chosen, then a dialog fills in what it needs, then it runs. The
// command struct below is the queue's element.
enum class CollectionAction
{
    Add,
    Remove,
    Duplicate,
    Move,
    Resize,
    Copy,
    Paste,
    CopyCollection,
    PasteCollection,
    Clear,
    ExpandAll,
    CollapseAll
};

// One queued command.
struct CollectionCommand
{
    CollectionAction action = CollectionAction::Add;
    std::vector<size_t> indices;
    // A gap in the original ordering, in [0, count]. Selected elements are removed before inserting at that gap,
    // which is also what makes a block move expressible as one command.
    size_t insertion = 0;
    size_t size = 0;
};

// What running a command did.
//
// `revision` is bumped on a change so a caller can tell whether the collection it drew last frame is the one it
// has now, and skip re-reading it. Without it every host would compare the contents itself, which is the work
// this type exists to save.
struct CollectionCommandResult
{
    bool changed = false;
    size_t count = 0;
    uint64_t revision = 0;
    std::vector<size_t> selection;
    std::string error;
};

// The interaction state of a collection view: what is selected, what is being dragged, and how tall each row
// currently is.
//
// The row heights are kept here rather than recomputed by the view because a drag has to animate: a row that was
// just picked up is taller than the one above it for a few frames, and a view that recomputed heights each frame
// could not express that.
struct CollectionState
{
    bool expanded = false;
    bool focused = false;
    std::vector<size_t> selection;
    size_t anchor = 0;
    size_t current = 0;
    bool pressedHandle = false;
    bool dragging = false;
    // Where the press that started the drag landed, in the collection's own coordinates. Kept so a drag can be
    // told from a click by distance rather than by whether the pointer moved at all -- a press that jitters by a
    // pixel is still a click.
    NLS::Maths::Vector2 pressPosition {};
    std::vector<size_t> dragged;
    size_t insertion = 0;
    uint64_t revision = 0;
    uint64_t dataRevision = 0;
    size_t count = 0;
    std::vector<float> heights;
    std::vector<float> offsets;
    std::vector<float> animatedOffsets;
    int requestedSize = 0;
    bool editingSize = false;
    std::string error;
};

// What a collection view is told to show, separate from what it is doing.
struct CollectionOptions
{
    std::string label;
    std::string tooltip;
    size_t count = 0;
    size_t primaryCount = 0;
    bool mixedSize = false;
    bool readOnly = false;
    bool fixedSize = false;
};

// Applies one click or shift-click to the selection.
//
// The rules are the ordinary list rules, and each is a case that a list without it gets wrong:
//
//   `toggle` adds the index to the selection or removes it, and moves the anchor to it. Ctrl-clicking a second
//   row must not clear the first.
//   `range` selects from the anchor to the index. With neither modifier it clears first, so a range never
//   extends a previous unrelated selection.
//   Neither means a plain click: one row, and the anchor moves there.
//
// The selection is kept sorted and deduplicated whatever path produced it, because a view that hit-tests and a
// host that reads the selection both assume an ordered set. A range that overlaps an existing selection would
// otherwise push the same index twice.
//
// An index past `count` is ignored rather than clamped: a click below the last row is not a click on the last
// row.
NLS_UI_API void SelectCollectionRow(
    CollectionState& state,
    size_t index,
    size_t count,
    bool toggle,
    bool range);

// The order the collection's elements end up in after moving `selected` to the gap `insertion`.
//
// Returns the new index for each position, or an empty vector when the move is impossible -- an insertion past
// the end, or a selection that names the same index twice. Empty rather than a best guess because a caller
// handed a new order it cannot verify would reorder the user's data on a malformed command.
[[nodiscard]] NLS_UI_API std::vector<size_t> CollectionMoveOrder(
    size_t count,
    std::span<const size_t> selected,
    size_t insertion);
} // namespace NLS::UI
