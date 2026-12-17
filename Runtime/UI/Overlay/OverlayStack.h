#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/Core/UIElement.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace NLS::UI
{
// What an overlay is for. The kind decides dismissal and hit behaviour, and it is
// the only classification the stack carries -- an overlay does not know which
// widget opened it.
enum class EOverlayKind : uint8_t
{
    // Presentation only. Never takes a hit, never holds focus, never blocks.
    Tooltip,
    // A transient panel anchored to an element. Dismissed by click outside,
    // Escape, or by losing its anchor.
    Popup,
    // A Popup opened by a right-click. Dismissed the same way, but a second
    // right-click should move it rather than stack a second one.
    ContextMenu,
    // Blocks everything underneath: no hits, no keys, no shortcuts. Always the
    // last thing that can receive input while it is open.
    Modal
};

// Why an overlay left the stack. A caller restoring focus or replaying state needs
// to distinguish "the user dismissed it" from "its anchor disappeared", because
// only the first should move focus back to the opener.
enum class EOverlayCloseReason : uint8_t
{
    DismissedByClick,
    DismissedByEscape,
    AnchorDestroyed,
    AnchorLost,
    OwnerDestroyed,
    Replaced,
    Programmatic
};

// Identity of an element that must survive a popup: `generation` is captured at
// open time so a node destroyed and recreated in the same slot fails the check
// instead of silently anchoring the popup to a different widget.
struct OverlayAnchor
{
    UIElement* element = nullptr;
    uint32_t generation = 0u;
    // The rect the anchor occupied when the overlay opened, in surface space.
    // Used to detect the anchor moving out from under the overlay.
    NLS::Maths::Rect atOpen{};
    // Anchor rect for the current frame. The host refreshes this after laying out
    // the owning tree; the stack does not reach into the tree itself.
    NLS::Maths::Rect current{};

    [[nodiscard]] bool IsResolvable() const
    {
        return element != nullptr && element->GetGeneration() == generation;
    }
};

struct OverlayEntry
{
    uint64_t overlayId = 0u;
    EOverlayKind kind = EOverlayKind::Popup;
    OverlayAnchor anchor{};
    // The overlay's own content root. It lives in the overlay's tree, not the
    // anchor's, which is what lets a popup paint outside its owner's clip.
    UIElement* content = nullptr;
    // Identity of the owning surface, so CloseOwnedBy can drop a whole host's
    // overlays when that surface goes away.
    uint64_t ownerToken = 0u;
    // Resolved screen-space rect for this frame. Written by the host after layout.
    NLS::Maths::Rect rect{};
    // Ordering index. Assigned and owned by the stack; never set by a caller.
    uint32_t stackIndex = 0u;
};

// The single authority for overlay ordering, hit priority, dismissal and modality.
//
// Why one stack rather than a per-widget "my popup is open" flag: ordering, paint
// and hit testing all have to agree about which overlay is on top. Two sources of
// truth is how a popup ends up painting above its sibling while losing the click
// to it. This class is that one source.
//
// It does not touch trees, layout or drawing. The host resolves rects and the
// content root; the stack only orders and answers questions about the result.
class NLS_UI_API OverlayStack final
{
public:
    OverlayStack();
    ~OverlayStack();

    OverlayStack(const OverlayStack&) = delete;
    OverlayStack& operator=(const OverlayStack&) = delete;

    // Adds the overlay on top. Returns its id, or 0 when the entry is unusable
    // (no content root). `stackIndex` on the passed entry is ignored.
    [[nodiscard]] uint64_t Push(OverlayEntry entry);

    // Rewrites the entry with the same id, keeping its stack position. Returns
    // false when the id is unknown, which a host should treat as "it was closed
    // by something else this frame" rather than resurrecting it.
    [[nodiscard]] bool Update(uint64_t overlayId, OverlayEntry entry);

    // Removes the overlay and everything stacked above it: a nested popup cannot
    // outlive its parent. `removed` receives the entries in bottom-to-top order
    // so a caller can unwind them one by one.
    // Removes exactly one entry, leaving everything above it in place.
    //
    // Pop's cascade is the right rule for nested popups, where a child cannot
    // survive its parent. It is the wrong rule for a dismissal, where the entries
    // above may be tooltips the closed overlay never owned.
    [[nodiscard]] bool RemoveSingle(uint64_t overlayId);

    [[nodiscard]] bool Pop(uint64_t overlayId, EOverlayCloseReason reason,
        std::vector<OverlayEntry>& removed);

    [[nodiscard]] const OverlayEntry* Find(uint64_t overlayId) const;
    [[nodiscard]] uint32_t GetCount() const;
    [[nodiscard]] const OverlayEntry* GetByIndex(uint32_t index) const;
    [[nodiscard]] const OverlayEntry* GetTop() const;

    // The topmost modal, or null when none is open. Everything below it is
    // blocked for content, host operations and shortcuts.
    [[nodiscard]] const OverlayEntry* GetTopModal() const;
    [[nodiscard]] bool HasModal() const { return GetTopModal() != nullptr; }

    // Topmost overlay whose rect contains the point.
    //
    // Tooltips are skipped: they are presentation only and must never take a hit,
    // or a tooltip following the cursor would swallow the click that dismisses it.
    //
    // When a modal is open only overlays at or above it can be hit, so a click
    // cannot reach past the blocker.
    [[nodiscard]] const OverlayEntry* HitTest(NLS::Maths::Vector2 point) const;

    // The overlay that should receive this sample, given what the stack knows.
    // Returns null when nothing in the overlay layer wants it, in which case the
    // host may route to the surface beneath.
    [[nodiscard]] const OverlayEntry* RoutePointer(NLS::Maths::Vector2 point) const;

    // True when the point lands on an overlay or on the topmost modal's blocker:
    // the surface beneath must not see this sample at all.
    [[nodiscard]] bool ConsumesPointer(NLS::Maths::Vector2 point) const;

    // Closes every overlay owned by `ownerToken`. Returns the number removed.
    [[nodiscard]] uint32_t CloseOwnedBy(uint64_t ownerToken,
        std::vector<OverlayEntry>& removed);

    // Closes overlays whose anchor no longer resolves, or whose anchor moved far
    // enough that the overlay is no longer attached to anything.
    //
    // `anchorDriftLimit` is the distance, in surface units, an anchor may move
    // before the overlay is considered lost. Zero disables the drift check and
    // keeps only the generation check.
    [[nodiscard]] uint32_t CloseDetached(float anchorDriftLimit,
        std::vector<OverlayEntry>& removed);

    void Clear();

    // Bumped whenever the entry set or their order changes. A host comparing this
    // across frames can skip re-collecting overlay geometry when nothing moved.
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

private:
    void RecomputeStackIndices();
    void Touch() { ++m_revision; }

    std::vector<OverlayEntry> m_entries;
    uint64_t m_nextId = 1u;
    uint64_t m_revision = 0u;
};
} // namespace NLS::UI
