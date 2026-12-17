#include "UI/Layout/LayoutNode.h"

#include <yoga/Yoga.h>

namespace NLS::UI
{
LayoutNode::LayoutNode()
{
    m_node = YGNodeNew();
}

LayoutNode::~LayoutNode()
{
    if (m_node == nullptr)
        return;

    // Freeing the node also detaches it from its parent: Yoga's YGNodeFree removes the node from the owner's
    // child list itself. Freeing children explicitly first would therefore touch a list that is already being
    // modified, so the children go through their own destructors in the order the element tree destroys them,
    // and this node is freed last.
    YGNodeFree(m_node);
    m_node = nullptr;
}

float LayoutNode::GetLeft() const
{
    // A node with no computed layout answers zero rather than reading Yoga's unset result, which is NaN --
    // and a NaN in a rectangle propagates into every parent's arithmetic before anything visible goes wrong.
    if (m_node == nullptr || !m_hasComputedLayout)
        return 0.0f;
    return YGNodeLayoutGetLeft(m_node);
}

float LayoutNode::GetTop() const
{
    if (m_node == nullptr || !m_hasComputedLayout)
        return 0.0f;
    return YGNodeLayoutGetTop(m_node);
}

float LayoutNode::GetWidth() const
{
    if (m_node == nullptr || !m_hasComputedLayout)
        return 0.0f;
    return YGNodeLayoutGetWidth(m_node);
}

float LayoutNode::GetHeight() const
{
    if (m_node == nullptr || !m_hasComputedLayout)
        return 0.0f;
    return YGNodeLayoutGetHeight(m_node);
}

void LayoutNode::MarkDirty()
{
    if (m_node == nullptr)
        return;

    // Yoga's YGNodeMarkDirty is only legal for a leaf that has a custom measure function: it exists so such a
    // leaf can say "my measured size changed". Calling it on a container throws, because a container's size
    // comes from its children and Yoga already propagates their changes upward.
    //
    // What the framework needs instead is the tracker's per-node flag, which records what work is owed and is
    // applied by the engine before the next Calculate. So this only asks Yoga to reconsider a leaf; for a
    // container the flag is the whole mechanism and Yoga is left alone.
    if (YGNodeGetChildCount(m_node) == 0u && YGNodeHasMeasureFunc(m_node))
        YGNodeMarkDirty(m_node);
}
} // namespace NLS::UI
