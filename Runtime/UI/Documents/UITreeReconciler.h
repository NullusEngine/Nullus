#pragma once

#include "UI/Core/UIElement.h"
#include "UI/UIDef.h"

#include <functional>
#include <memory>
#include <vector>

namespace NLS::UI
{
// What happened to one element when a subtree was reconciled against a new one.
//
// Reported rather than acted on: the caller decides whether it cares. A panel that keeps per-row state -- a
// scroll position, a draft edit -- needs to know that its row survived so it can keep what it had.
enum class EReconcileAction : uint8_t
{
    // The element had no counterpart in the new subtree and was destroyed.
    Removed,
    // The element has a counterpart; its own properties were updated and its children reconciled.
    Updated,
    // The element is new; it was inserted where its counterpart sits in the new subtree.
    Added
};

struct ReconcileRecord
{
    EReconcileAction action = EReconcileAction::Updated;
    // The element after the action. Null for Removed, because it no longer exists.
    UIElement* element = nullptr;
    // The identity the element carried. Kept for Removed, where there is no element left to ask.
    uint64_t identity = 0u;
};

struct ReconcileReport
{
    std::vector<ReconcileRecord> records;
    // How many elements did not have to be recreated. The number that matters: a rebuild that keeps 999 of
    // 1000 rows should show up here as 999, not as a slower rebuild nobody can see.
    size_t reusedCount = 0u;
    // How many were created and how many destroyed, so a caller can tell churn from growth.
    size_t addedCount = 0u;
    size_t removedCount = 0u;
};

// Reconciling one element's subtree against another.
//
// The problem this solves: every panel rebuilds its content each frame and hands the whole tree to the panel,
// so every row in every list is a new object each frame. That is fine for a row whose contents did not change
// and wasteful for the rest: a scroll position, a caret, a hover state and a selected row all have to be
// carried across the rebuild by hand, and the places that forget are the places that flicker.
//
// How elements are matched: by identity. The identity an element already carries for cross-frame state is
// exactly the thing that says "this is the same row", so a rebuild that produces the same identities for the
// same rows reuses the existing elements and only writes the properties that changed.
//
// What is compared when an element is matched: type, name, and every property that is not geometry -- text,
// spans, style, layout params, visibility. Geometry is deliberately not: the layout engine recomputes it, and
// copying a stale rectangle onto a reused element would be undone by the next Calculate anyway.
//
// What cannot be reconciled and is replaced instead: a matched pair whose element types differ. A row that
// became a button is a different control, and reusing the row's object for it would leave a button carrying a
// row's behaviour.
class NLS_UI_API UITreeReconciler
{
public:
    UITreeReconciler();
    ~UITreeReconciler();

    UITreeReconciler(const UITreeReconciler&) = delete;
    UITreeReconciler& operator=(const UITreeReconciler&) = delete;

    // Makes `existing`'s subtree match `next`'s, reusing `existing` where their identities match.
    //
    // `next` is consumed: its elements are moved into `existing`'s subtree where they are new. A caller that
    // wants to keep `next` for inspection should reconcile a copy, but the ordinary case is that `next` was
    // just built for this call and is discarded afterwards.
    //
    // Returns what happened to which element. `existing` keeps its own identity and root; the root's children
    // are reconciled, because replacing the root would throw away the element the panel is holding.
    ReconcileReport Reconcile(UIElement& existing, std::unique_ptr<UIElement> next, bool refreshDeclaredListeners = false);
};
} // namespace NLS::UI
