#pragma once

#include "UI/Core/VisualElementHandle.h"
#include "UI/Documents/UITreeReconciler.h"
#include "UI/UIDef.h"

#include <memory>
#include <unordered_map>

namespace NLS::UI
{
class UIElement;

// The ownership and registry of one element tree.
//
// What this is for, in the target architecture's terms: "one VisualPanel holds one long-lived VisualTree", and
// a UI is not supposed to destroy and rebuild itself every frame -- only the parts whose structure actually
// changed. Until now a panel took a whole tree by unique_ptr and replaced it wholesale, which is why every
// row in every list was a new object each frame.
//
// The tree owns the root. It also keeps an identity registry, which is what makes a VisualElementHandle
// resolvable: an element carries an identity for cross-frame state, and the tree is what knows whether an
// element with that identity is currently in the tree.
//
// Not thread-safe, and deliberately so: a tree is built and read on the render thread, and a registry with a
// lock would make every row construction pay for contention that never happens.
class NLS_UI_API VisualTree
{
public:
    VisualTree();
    ~VisualTree();

    VisualTree(const VisualTree&) = delete;
    VisualTree& operator=(const VisualTree&) = delete;

    // Replaces the root and rebuilds the registry.
    //
    // This is the wholesale path, and it is the one that exists today: a caller that rebuilds its content each
    // frame hands over a new root. The tree still gives that root identity-based lookups, which is what makes
    // handles from the previous frame resolve to the equivalent element in the new one.
    void SetRoot(std::unique_ptr<UIElement> root);

    [[nodiscard]] UIElement* GetRoot() const { return m_root.get(); }
    [[nodiscard]] std::unique_ptr<UIElement> TakeRoot()
    {
        m_byIdentity.clear();
        return std::move(m_root);
    }
    [[nodiscard]] bool IsEmpty() const { return m_root == nullptr; }

    // Makes the tree match `next`, reusing elements whose identities match.
    //
    // The incremental path: a caller that rebuilds its content each frame hands over the new tree and the
    // elements that did not change keep their objects. Falls back to SetRoot when the tree has no root yet,
    // which is the first frame of any panel.
    //
    // The root is kept rather than replaced -- a caller holding a handle to it is the reason reuse exists.
    ReconcileReport Reconcile(std::unique_ptr<UIElement> next, bool refreshDeclaredListeners = false);

    // Mutates an attached tree and refreshes identity lookup in the same operation.
    UIElement& AddChild(UIElement& parent, std::unique_ptr<UIElement> child);
    [[nodiscard]] std::unique_ptr<UIElement> RemoveChild(UIElement& parent, UIElement& child);
    void ClearChildren(UIElement& parent);

    //
    // The membership check is what keeps a handle from outliving its tree: an element from another tree would
    // otherwise produce a handle that resolves against this tree's registry and finds nothing, and the caller
    // would have to distinguish "gone" from "never here" itself.
    [[nodiscard]] VisualElementHandle MakeHandle(const UIElement& element) const;

    // The element with this identity, or null. This is the lookup a handle resolves through.
    [[nodiscard]] UIElement* FindByIdentity(uint64_t identity) const;

    // How many elements the registry holds. A host uses it to notice a tree that grew without bound, and a
    // check uses it to assert that a rebuild produced the rows it should.
    [[nodiscard]] size_t GetElementCount() const { return m_byIdentity.size(); }

    // Rebuilds the registry from the current root. Called by SetRoot; public for a caller that edited the tree
    // in place -- added or removed a child directly on an element -- and needs lookups to see it.
    void RefreshRegistry();

private:
    std::unique_ptr<UIElement> m_root;
    std::unordered_map<uint64_t, UIElement*> m_byIdentity;
};
} // namespace NLS::UI
