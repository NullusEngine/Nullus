#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <unordered_map>

namespace NLS::UI
{
class LayoutNode;

// What kind of work an element's subtree owes, and therefore how much has to be recomputed.
//
// The point of naming these rather than having one "dirty" flag: a colour change owes paint only, while a
// padding change owes layout and everything layout implies, and a child being added owes all three. A single
// flag makes every change cost a full relayout, which on a document with a few thousand elements is the
// difference between a frame that fits and one that does not.
enum class ELayoutDirtyKind : uint8_t
{
    // Nothing owed.
    None,
    // The element's own appearance changed. Its geometry and its children's are unaffected.
    Paint,
    // Geometry changed for this element and its descendants: size, padding, margin, position.
    Layout,
    // Children were added or removed. The tree walk itself has to happen, not just the arithmetic.
    Structure
};

// The work a frame owes, collected rather than applied on the spot.
//
// Why collected: a setter is called while a caller is in the middle of changing several properties of one
// element, and invalidating at each call recomputes the same subtree once per property. Collecting also lets
// the engine notice that a Layout-dirty element makes its descendants' own Layout flags redundant -- the
// subtree is going to be walked anyway, so marking the descendants is work with no effect.
//
// Not thread-safe on purpose: the tree is not thread-safe, and a tracker that pretended to be would give a
// false sense of safety about the tree it protects.
class NLS_UI_API LayoutDirtyTracker
{
public:
    LayoutDirtyTracker();
    ~LayoutDirtyTracker();

    LayoutDirtyTracker(const LayoutDirtyTracker&) = delete;
    LayoutDirtyTracker& operator=(const LayoutDirtyTracker&) = delete;

    // Records that `node` owes `kind`, keeping the strongest kind already recorded for it. Weakening a
    // pending flag would lose work: a node marked Structure and then Paint must still be walked for its
    // structure.
    void Mark(const LayoutNode* node, ELayoutDirtyKind kind);

    // Records that the whole tree owes a layout. A full invalidation is what a resize, a scale change or a
    // theme change needs, and it is exactly one flag rather than a visit of every node.
    void MarkAll();

    // Whether the next frame owes a full layout instead of a partial one.
    [[nodiscard]] bool IsWholeTreeDirty() const { return m_wholeTreeDirty; }

    // Whether anything at all is owed. A frame with nothing dirty can reuse the previous geometry and, if
    // no animation is running, the previous snapshot.
    [[nodiscard]] bool IsEmpty() const;

    // What a given node owes, or None when it is not in the set.
    [[nodiscard]] ELayoutDirtyKind GetKind(const LayoutNode* node) const;

    // The nodes that owe work this frame, with what each owes. The engine walks them and recomputes only
    // what each one needs.
    [[nodiscard]] const std::unordered_map<const LayoutNode*, ELayoutDirtyKind>& GetDirtyNodes() const
    {
        return m_dirtyNodes;
    }

    [[nodiscard]] size_t GetDirtyNodeCount() const { return m_dirtyNodes.size(); }

    // Clears the flags a completed layout has resolved. A node that still owes paint keeps its entry.
    void ClearAfterLayout();
    // Clears the paint-only entries a completed paint has resolved. Layout and Structure entries survive,
    // because a paint does not satisfy them.
    void ClearAfterPaint();

private:
    // The strongest kind wins. Kept as a map rather than a set because a caller needs to know which nodes
    // only owe paint -- those can be resolved without touching layout at all.
    std::unordered_map<const LayoutNode*, ELayoutDirtyKind> m_dirtyNodes;
    // Once the whole tree is dirty the per-node kinds are moot, and recording them would be waste.
    bool m_wholeTreeDirty = true;
};
} // namespace NLS::UI
