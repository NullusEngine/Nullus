#pragma once

#include "UI/UIDef.h"

#include <cstdint>

// Forward-declared rather than included: Yoga is the layout engine's implementation detail, and a header
// that pulled <yoga/Yoga.h> into every translation unit that mentions a layout node would put a third-party
// C++ API into the framework's public surface.
struct YGNode;

namespace NLS::UI
{
// The layout box of one element, as Yoga sees it.
//
// The relationship this keeps: an element owns one LayoutNode, and the LayoutNode's children mirror the
// element's children. Yoga owns the tree; this owns one node's presence in it and its lifetime, which is what
// keeps a destroyed element from leaving a dangling node inside its parent's Yoga tree.
//
// Deliberately thin. The style side (width, flex, padding...) belongs to the element's UILayoutParams and is
// applied by YogaLayoutEngine when the element is resolved; exposing Yoga's style API here would give two
// places to set the same value and no way to tell which one won.
class NLS_UI_API LayoutNode
{
public:
    LayoutNode();
    ~LayoutNode();

    LayoutNode(const LayoutNode&) = delete;
    LayoutNode& operator=(const LayoutNode&) = delete;

    [[nodiscard]] bool IsValid() const { return m_node != nullptr; }

    // True once the node's box has been computed for the current surface. A node inside a collapsed subtree
    // is never measured, and a caller that reads its rectangle without checking this reads zeros.
    [[nodiscard]] bool HasComputedLayout() const { return m_hasComputedLayout; }

    // The box Yoga computed, in the parent's content coordinates.
    [[nodiscard]] float GetLeft() const;
    [[nodiscard]] float GetTop() const;
    [[nodiscard]] float GetWidth() const;
    [[nodiscard]] float GetHeight() const;

    // Marks the node and its ancestors as needing layout.
    //
    // Not called by an element setter, because a setter does not know whether the tree is currently being
    // measured, and invalidating during a measure would recompute the same subtree repeatedly. The engine
    // collects the dirty set and applies it once, which is what LayoutDirtyTracker is for.
    void MarkDirty();

    // The underlying handle, for YogaLayoutEngine. Not part of the framework's surface: a caller outside the
    // engine that reaches for this is bypassing the dirty tracking that keeps the tree consistent.
    [[nodiscard]] YGNode* GetYogaNode() const { return m_node; }

    // Called by YogaLayoutEngine while it builds the tree for a frame.
    void SetHasComputedLayout(bool computed) { m_hasComputedLayout = computed; }

private:
    YGNode* m_node = nullptr;
    bool m_hasComputedLayout = false;
};
} // namespace NLS::UI
