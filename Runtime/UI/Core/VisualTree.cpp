#include "UI/Core/VisualTree.h"

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
namespace
{
    // Walks the subtree registering every element. A duplicate identity is ordinary rather than a bug: two
    // rows that a projection built with the same key are the same logical row, and the later one wins because
    // it is the one the caller most recently put in the tree.
    void RegisterSubtree(UIElement& element, std::unordered_map<uint64_t, UIElement*>& registry)
    {
        const uint64_t identity = element.GetIdentity();
        // Identity 0 means "not identified". Registering it would make every unidentified element collide
        // under one key and attribute a handle to whichever happened to be visited last.
        if (identity != 0u)
            registry[identity] = &element;

        for (const auto& child : element.GetChildren())
        {
            if (child)
                RegisterSubtree(*child, registry);
        }
    }
}

VisualTree::VisualTree() = default;
VisualTree::~VisualTree() = default;

UIElement& VisualTree::AddChild(UIElement& parent, std::unique_ptr<UIElement> child)
{
    auto& result = parent.AddChild(std::move(child));
    RefreshRegistry();
    return result;
}

std::unique_ptr<UIElement> VisualTree::RemoveChild(UIElement& parent, UIElement& child)
{
    auto result = parent.RemoveChild(child);
    RefreshRegistry();
    return result;
}

void VisualTree::ClearChildren(UIElement& parent)
{
    parent.ClearChildren();
    RefreshRegistry();
}

void VisualTree::SetRoot(std::unique_ptr<UIElement> root)
{
    m_root = std::move(root);
    RefreshRegistry();
}

ReconcileReport VisualTree::Reconcile(std::unique_ptr<UIElement> next, bool refreshDeclaredListeners)
{
    // First frame: nothing to reconcile against, so it is the wholesale path.
    if (m_root == nullptr)
    {
        SetRoot(std::move(next));
        ReconcileReport report;
        if (m_root)
        {
            report.records.push_back({EReconcileAction::Added, m_root.get(), m_root->GetIdentity()});
            report.addedCount = m_byIdentity.size();
        }
        return report;
    }

    UITreeReconciler reconciler;
    auto report = reconciler.Reconcile(*m_root, std::move(next), refreshDeclaredListeners);

    // The registry is rebuilt from the reconciled tree: identities that survived are still in it, and the ones
    // whose elements were replaced now point at the new objects.
    RefreshRegistry();
    return report;
}

void VisualTree::RefreshRegistry()
{
    m_byIdentity.clear();
    if (m_root)
        RegisterSubtree(*m_root, m_byIdentity);
}

VisualElementHandle VisualTree::MakeHandle(const UIElement& element) const
{
    const uint64_t identity = element.GetIdentity();
    if (identity == 0u)
        return {};

    // Membership, not merely identity: a handle has to mean "this tree, this element". An element from another
    // tree that happens to share an identity would otherwise produce a handle that resolves here and finds
    // something else.
    const auto it = m_byIdentity.find(identity);
    if (it == m_byIdentity.end() || it->second != &element)
        return {};

    return VisualElementHandle(this, identity);
}

UIElement* VisualTree::FindByIdentity(const uint64_t identity) const
{
    if (identity == 0u)
        return nullptr;

    const auto it = m_byIdentity.find(identity);
    return it == m_byIdentity.end() ? nullptr : it->second;
}

UIElement* VisualElementHandle::Resolve() const
{
    if (!IsValid())
        return nullptr;
    return m_tree->FindByIdentity(m_identity);
}
} // namespace NLS::UI
