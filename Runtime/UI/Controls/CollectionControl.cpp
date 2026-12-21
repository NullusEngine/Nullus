#include "UI/Controls/CollectionControl.h"

#include "UI/Layout/UISelectionRange.h"

#include <algorithm>

namespace NLS::UI
{
void SelectCollectionRow(
    CollectionState& state,
    const size_t index,
    const size_t count,
    const bool toggle,
    const bool range)
{
    // A click past the last row is not a click on the last row. Clamping would select something the user did not
    // point at, and a view that draws rows below its content -- a padding row at the end of a list -- makes that
    // click ordinary rather than rare.
    if (index >= count)
        return;

    const auto selectionRange = range && !state.selection.empty() ? MakeSelectionRange(count, state.anchor, index) : std::nullopt;
    if (selectionRange)
    {
        // A range with no toggle modifier replaces rather than extends: a plain shift-click means "from the
        // anchor to here", not "and also everything that was already selected".
        if (!toggle)
            state.selection.clear();

        for (size_t i = selectionRange->first; i < selectionRange->end; ++i)
            state.selection.push_back(i);
    }
    else if (toggle)
    {
        // Ctrl-clicking a selected row removes it, which is the only way the user can build an arbitrary subset.
        const auto found = std::find(state.selection.begin(), state.selection.end(), index);
        if (found == state.selection.end())
            state.selection.push_back(index);
        else
            state.selection.erase(found);
        state.anchor = index;
    }
    else
    {
        state.selection = { index };
        state.anchor = index;
    }

    // Sorted and deduplicated whatever path produced it: a view that hit-tests and a host that reads the
    // selection both assume an ordered set, and an overlapping range would otherwise push the same index twice.
    std::sort(state.selection.begin(), state.selection.end());
    state.selection.erase(std::unique(state.selection.begin(), state.selection.end()), state.selection.end());

    state.current = index;
    state.focused = true;
}

std::vector<size_t> CollectionMoveOrder(
    const size_t count,
    const std::span<const size_t> selected,
    const size_t insertion)
{
    // A gap past the end names a position the collection does not have. Returning an empty order rather than
    // clamping keeps a malformed command from reordering the user's data.
    if (insertion > count)
        return {};

    std::vector<size_t> block(selected.begin(), selected.end());
    std::sort(block.begin(), block.end());

    // The same index twice would make the permutation ambiguous, and one past the end names an element that is
    // not in the collection. Both are refused rather than repaired, for the same reason as above.
    if (block.empty() || block.back() >= count ||
        std::adjacent_find(block.begin(), block.end()) != block.end())
    {
        return {};
    }

    // Everything that is not moving keeps its relative order, which is what makes a block move feel like a move
    // rather than a rescramble of everything between the old and new positions.
    std::vector<size_t> order;
    order.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        if (!std::binary_search(block.begin(), block.end(), i))
            order.push_back(i);
    }

    // `insertion` is a gap in the ORIGINAL order, but `order` no longer contains the moved elements. Counting how
    // many of them sat before the gap gives the position in the compacted list that the gap corresponds to --
    // which is the one correction that keeps a block move landing where the user dropped it.
    const auto before = static_cast<size_t>(
        std::lower_bound(block.begin(), block.end(), insertion) - block.begin());
    order.insert(order.begin() + static_cast<std::ptrdiff_t>(insertion - before), block.begin(), block.end());

    return order;
}
} // namespace NLS::UI
