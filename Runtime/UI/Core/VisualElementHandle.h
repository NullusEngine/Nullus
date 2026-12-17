#pragma once

#include "UI/UIDef.h"

#include <cstdint>

namespace NLS::UI
{
class UIElement;
class VisualTree;

// A safe reference to an element in a tree.
//
// The problem this solves: an element pointer goes stale the moment the element is destroyed, and a tree that
// rebuilds rows from a projection destroys and recreates them constantly. A panel that kept a pointer to the
// row the user selected would, after one rebuild, be holding memory that now belongs to a different row -- and
// the classic symptom is acting on the wrong row rather than crashing, which is worse.
//
// A handle is the element's stable identity plus the tree it belongs to, so it can be checked before use. The
// identity is the same one the element already carries for cross-frame state, which is why a handle survives a
// rebuild of the same row: the row is a different object with the same identity.
//
// Deliberately not a shared_ptr: ownership is the tree's, and a handle must not extend an element's life. An
// element kept alive by a forgotten handle is a leak that only shows up as memory growth.
class NLS_UI_API VisualElementHandle
{
public:
    VisualElementHandle() = default;
    ~VisualElementHandle() = default;

    [[nodiscard]] bool IsValid() const { return m_tree != nullptr && m_identity != 0u; }

    // The element this handle refers to, or null when the tree no longer holds one with this identity.
    //
    // Resolved per use rather than cached: a cached pointer is the thing this type exists to avoid, and the
    // lookup is a hash on identity, which a caller does once per interaction rather than once per frame.
    [[nodiscard]] UIElement* Resolve() const;

    // Used by the tree when it hands a handle out.
    [[nodiscard]] uint64_t GetIdentity() const { return m_identity; }
    [[nodiscard]] const VisualTree* GetTree() const { return m_tree; }

    [[nodiscard]] bool operator==(const VisualElementHandle& other) const
    {
        return m_tree == other.m_tree && m_identity == other.m_identity;
    }
    [[nodiscard]] bool operator!=(const VisualElementHandle& other) const { return !(*this == other); }

private:
    friend class VisualTree;

    VisualElementHandle(const VisualTree* tree, uint64_t identity)
        : m_tree(tree), m_identity(identity)
    {
    }

    const VisualTree* m_tree = nullptr;
    uint64_t m_identity = 0u;
};
} // namespace NLS::UI
