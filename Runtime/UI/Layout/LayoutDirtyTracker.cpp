#include "UI/Layout/LayoutDirtyTracker.h"

#include "UI/Layout/LayoutNode.h"

namespace NLS::UI
{
LayoutDirtyTracker::LayoutDirtyTracker() = default;
LayoutDirtyTracker::~LayoutDirtyTracker() = default;

void LayoutDirtyTracker::Mark(const LayoutNode* node, const ELayoutDirtyKind kind)
{
    if (node == nullptr || kind == ELayoutDirtyKind::None)
        return;

    // Once the whole tree is dirty, recording per-node work is waste: everything is about to be recomputed
    // regardless. This is also why MarkAll does not clear the map -- the entries become moot, not wrong, and
    // clearing would be a pass over the map for no benefit.
    if (m_wholeTreeDirty)
        return;

    auto it = m_dirtyNodes.find(node);
    if (it == m_dirtyNodes.end())
    {
        m_dirtyNodes.emplace(node, kind);
        return;
    }

    // Strongest wins. A node marked Structure and then Paint must still be walked for its structure; taking
    // the weaker kind would silently drop the tree edit.
    if (static_cast<uint8_t>(kind) > static_cast<uint8_t>(it->second))
        it->second = kind;
}

void LayoutDirtyTracker::MarkAll()
{
    m_wholeTreeDirty = true;
}

bool LayoutDirtyTracker::IsEmpty() const
{
    return !m_wholeTreeDirty && m_dirtyNodes.empty();
}

ELayoutDirtyKind LayoutDirtyTracker::GetKind(const LayoutNode* node) const
{
    if (node == nullptr)
        return ELayoutDirtyKind::None;

    // A fully dirty tree means every node owes work; reporting None for a node that simply was not recorded
    // would tell the engine to skip a subtree it is about to walk.
    if (m_wholeTreeDirty)
        return ELayoutDirtyKind::Structure;

    auto it = m_dirtyNodes.find(node);
    return it == m_dirtyNodes.end() ? ELayoutDirtyKind::None : it->second;
}

void LayoutDirtyTracker::ClearAfterLayout()
{
    m_wholeTreeDirty = false;

    // A layout resolves geometry, so Layout and Structure entries are satisfied. Paint entries are not:
    // the element still has to be painted, and dropping them here would make a colour change disappear
    // until something else happened to repaint.
    for (auto it = m_dirtyNodes.begin(); it != m_dirtyNodes.end();)
    {
        if (it->second == ELayoutDirtyKind::Paint)
            ++it;
        else
            it = m_dirtyNodes.erase(it);
    }
}

void LayoutDirtyTracker::ClearAfterPaint()
{
    // A paint satisfies paint only. Layout and Structure entries survive, because painting an element whose
    // geometry is stale paints it in the wrong place.
    for (auto it = m_dirtyNodes.begin(); it != m_dirtyNodes.end();)
    {
        if (it->second == ELayoutDirtyKind::Paint)
            it = m_dirtyNodes.erase(it);
        else
            ++it;
    }
}
} // namespace NLS::UI
