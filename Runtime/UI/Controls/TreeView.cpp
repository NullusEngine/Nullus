#include "TreeView.h"

#include "UI/Controls/DisclosureArrow.h"
#include "UI/Documents/UIElementFactory.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
namespace
{
// A tree deeper than this is almost certainly a model bug or a cycle, and walking it
// would recurse until the stack gives out. Refusing at this depth turns a crash into a
// truncated tree that still draws.
constexpr uint32_t kMaxDepth = 256u;

// The number of rows whose projection is walked before giving up. Expansion state can
// legitimately produce a very long list, but a model that reports a cycle in its
// children would never terminate, so the walk is bounded.
constexpr uint32_t kMaxProjectedRows = 1'000'000u;
} // namespace

TreeView::TreeView() = default;
TreeView::~TreeView() = default;

void TreeView::SetModel(const TreeModel* model)
{
    if (m_model == model)
        return;
    if (m_model != model)
    {
        // Expansion and selection name nodes of the previous model. Keeping them would
        // point at nodes the new model may not have, and the first frame would show a
        // selection on an unrelated row.
        m_expanded.clear();
        m_selectedNode.reset();
        m_selectedNodes.clear();
        m_selectionAnchorRow.reset();
    }
    m_model = model;
    m_scrollOffset = 0.0f;
    m_projectionDirty = true;
    Touch();
}

void TreeView::SetSettings(const TreeViewSettings& settings)
{
    const bool geometryChanged = settings.width != m_settings.width ||
        settings.height != m_settings.height ||
        settings.rowHeight != m_settings.rowHeight;
    m_settings = settings;
    if (geometryChanged)
    {
        SetScrollOffset(m_scrollOffset);
        Touch();
    }
}

bool TreeView::Expand(uint64_t nodeId)
{
    if (nodeId == 0u)
        return false;
    if (IsExpanded(nodeId))
        return false;

    // A leaf cannot reveal anything, so expanding it must report no change. Without this
    // check a caller forwarding an arrow click on a leaf would be told the view changed
    // and would rebuild decorations for a row that looks identical.
    //
    // The model is asked rather than the flag on the row because Expand is also called
    // before the projection exists -- RevealNode and ExpandTo both expand ancestors of a
    // node that has no row yet.
    if (m_model != nullptr && m_model->GetChildCount(nodeId) == 0u)
        return false;

    m_expanded.push_back(nodeId);
    m_projectionDirty = true;
    Touch();
    return true;
}

bool TreeView::Collapse(uint64_t nodeId)
{
    const auto it = std::find(m_expanded.begin(), m_expanded.end(), nodeId);
    if (it == m_expanded.end())
        return false;

    m_expanded.erase(it);
    m_projectionDirty = true;
    Touch();
    return true;
}

bool TreeView::ToggleExpansion(uint64_t nodeId)
{
    return IsExpanded(nodeId) ? Collapse(nodeId) : Expand(nodeId);
}

bool TreeView::IsExpanded(uint64_t nodeId) const
{
    return std::find(m_expanded.begin(), m_expanded.end(), nodeId) != m_expanded.end();
}

bool TreeView::ExpandTo(uint64_t nodeId)
{
    if (m_model == nullptr || nodeId == 0u)
        return false;

    // The projection cannot be used to find the ancestor chain when the target is hidden:
    // a collapsed ancestor means the target has no row at all, which is exactly the case
    // this method exists for. The chain has to be discovered from the model instead, by
    // searching down from the roots.
    std::vector<uint64_t> ancestors;
    if (!FindAncestorChain(nodeId, ancestors))
        return false;

    // Expand top-down so each newly visible level is walked in order.
    bool expandedAny = false;
    for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it)
    {
        if (IsExpanded(*it))
            continue;
        // Only parents need opening; a leaf ancestor cannot exist, so this always applies.
        if (m_model->GetChildCount(*it) == 0u)
            continue;
        m_expanded.push_back(*it);
        expandedAny = true;
    }

    if (expandedAny)
    {
        m_projectionDirty = true;
        Touch();
    }
    return expandedAny;
}

bool TreeView::FindAncestorChain(uint64_t nodeId, std::vector<uint64_t>& ancestors) const
{
    // Depth-first walk from every root, looking for the target and recording the path.
    // The search asks the model about children only along branches it has not finished,
    // and stops at the first hit, so a shallow target costs almost nothing.
    struct Frame
    {
        uint64_t nodeId = 0u;
        uint32_t nextChild = 0u;
        uint32_t childCount = 0u;
    };

    std::vector<Frame> stack;
    TreeModelNode node{};

    const uint32_t rootCount = m_model->GetRootCount();
    for (uint32_t rootIndex = 0; rootIndex < rootCount; ++rootIndex)
    {
        node = TreeModelNode{};
        m_model->GetRoot(rootIndex, node);

        stack.clear();
        if (node.nodeId == nodeId)
        {
            // The target is a root: it has no ancestors to open.
            return true;
        }

        Frame frame{};
        frame.nodeId = node.nodeId;
        frame.childCount = m_model->GetChildCount(node.nodeId);
        stack.push_back(frame);

        while (!stack.empty())
        {
            Frame& current = stack.back();
            if (current.nextChild >= current.childCount)
            {
                stack.pop_back();
                continue;
            }

            node = TreeModelNode{};
            m_model->GetChild(current.nodeId, current.nextChild, node);
            ++current.nextChild;

            if (node.nodeId == nodeId)
            {
                // Everything still on the stack is an ancestor of the target.
                ancestors.clear();
                for (const auto& entry : stack)
                    ancestors.push_back(entry.nodeId);
                return true;
            }

            const uint32_t childCount = m_model->GetChildCount(node.nodeId);
            if (childCount > 0u && stack.size() < kMaxDepth)
            {
                Frame child{};
                child.nodeId = node.nodeId;
                child.childCount = childCount;
                stack.push_back(child);
            }
        }
    }
    return false;
}


void TreeView::CollapseAll()
{
    if (m_expanded.empty())
        return;
    m_expanded.clear();
    m_projectionDirty = true;
    m_scrollOffset = 0.0f;
    Touch();
}

void TreeView::InvalidateProjection()
{
    m_projectionDirty = true;
    Touch();
}

void TreeView::SetSelectedNode(uint64_t nodeId)
{
    (void)SelectNode(nodeId, false);
}

bool TreeView::SelectNode(uint64_t nodeId, bool additive)
{
    if (!m_settings.allowSelection)
        return false;
    if (additive && m_settings.allowMultiSelection)
    {
        const auto found = std::find(m_selectedNodes.begin(), m_selectedNodes.end(), nodeId);
        if (found == m_selectedNodes.end())
            m_selectedNodes.push_back(nodeId);
        else
            m_selectedNodes.erase(found);
        m_selectedNode = !m_selectedNodes.empty() ? std::optional<uint64_t>(nodeId) : std::nullopt;
        Touch();
        return true;
    }
    if (m_selectedNodes.size() == 1u && m_selectedNodes.front() == nodeId)
        return false;
    m_selectedNodes.clear();
    m_selectedNodes.push_back(nodeId);
    m_selectedNode = nodeId;
    if (const auto row = GetRowIndexForNode(nodeId))
        m_selectionAnchorRow = *row;
    Touch();
    return true;
}

void TreeView::SetSelectedNodes(const std::vector<uint64_t>& nodeIds)
{
    m_selectedNodes = nodeIds;
    m_selectedNode = nodeIds.empty() ? std::nullopt : std::optional<uint64_t>(nodeIds.back());
    Touch();
}

void TreeView::ClearSelection()
{
    if (m_selectedNodes.empty() && !m_selectedNode.has_value())
        return;
    m_selectedNodes.clear();
    m_selectedNode.reset();
    m_selectionAnchorRow.reset();
    Touch();
}

std::optional<uint64_t> TreeView::GetSelectedNode() const
{
    return m_selectedNode;
}

bool TreeView::IsNodeSelected(uint64_t nodeId) const
{
    return std::find(m_selectedNodes.begin(), m_selectedNodes.end(), nodeId) != m_selectedNodes.end();
}

bool TreeView::HandleKeyNavigation(const uint32_t keyCode, const uint32_t modifiers)
{
    if (m_model == nullptr || m_rows.empty())
        return false;
    const auto current = m_selectedNode.has_value() ? GetRowIndexForNode(m_selectedNode.value()) : std::nullopt;
    const bool extend = (modifiers & UIInputModifierShift) != 0u;
    switch (keyCode)
    {
    case 38u: // Up
    case 40u: // Down
    {
        const uint32_t row = current.value_or(0u);
        const int32_t next = keyCode == 38u ? static_cast<int32_t>(row) - 1 : static_cast<int32_t>(row) + 1;
        if (next < 0 || next >= static_cast<int32_t>(m_rows.size()))
            return false;
        if (extend && m_selectionAnchorRow.has_value())
        {
            const uint32_t anchor = m_selectionAnchorRow.value();
            const uint32_t first = (std::min)(anchor, static_cast<uint32_t>(next));
            const uint32_t last = (std::max)(anchor, static_cast<uint32_t>(next));
            std::vector<uint64_t> selection;
            for (uint32_t row = first; row <= last; ++row)
                selection.push_back(m_rows[row].nodeId);
            SetSelectedNodes(selection);
        }
        else
        {
            SelectNode(m_rows[static_cast<uint32_t>(next)].nodeId, false);
        }
        (void)RevealNode(m_rows[static_cast<uint32_t>(next)].nodeId);
        return true;
    }
    case 36u: // Home
        SelectNode(m_rows.front().nodeId, extend);
        (void)RevealNode(m_rows.front().nodeId);
        return true;
    case 35u: // End
        SelectNode(m_rows.back().nodeId, extend);
        (void)RevealNode(m_rows.back().nodeId);
        return true;
    case 37u: // Left
        return m_selectedNode.has_value() && Collapse(m_selectedNode.value());
    case 39u: // Right
        return m_selectedNode.has_value() && Expand(m_selectedNode.value());
    case 32u: // Space
        return m_selectedNode.has_value() && ToggleExpansion(m_selectedNode.value());
    case 113u: // F2 rename
        if (m_selectedNode.has_value())
        {
            const auto rowIndex = GetRowIndexForNode(m_selectedNode.value());
            if (rowIndex.has_value() && OnRenameRequest)
            {
                OnRenameRequest(m_selectedNode.value(), m_rows[rowIndex.value()].node.text);
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

float TreeView::GetScrollRange() const
{
    if (m_model == nullptr || m_settings.height <= 0.0f)
        return 0.0f;

    // The range depends on the projection, so it has to be current before it is asked
    // for. A caller reading it right after a collapse would otherwise get the pre-collapse
    // height, and the scrollbar would be a frame behind.
    if (m_projectionDirty)
        const_cast<TreeView*>(this)->RebuildProjection();

    const float rowHeight = std::max(1.0f, m_settings.rowHeight);
    const float contentHeight = static_cast<float>(m_rows.size()) * rowHeight;
    return std::max(0.0f, contentHeight - m_settings.height);
}

void TreeView::SetScrollOffset(float offset)
{
    const float range = GetScrollRange();
    const float clamped = std::min(std::max(0.0f, offset), range);
    if (clamped == m_scrollOffset)
        return;
    m_scrollOffset = clamped;
    Touch();
}

const std::vector<TreeView::VisibleRow>& TreeView::GetVisibleRows() const
{
    if (m_projectionDirty)
        const_cast<TreeView*>(this)->RebuildProjection();
    return m_rows;
}

uint32_t TreeView::GetVisibleRowCount() const
{
    return static_cast<uint32_t>(GetVisibleRows().size());
}

std::optional<uint32_t> TreeView::GetRowIndexForNode(uint64_t nodeId) const
{
    const auto& rows = GetVisibleRows();
    for (uint32_t index = 0; index < rows.size(); ++index)
    {
        if (rows[index].nodeId == nodeId)
            return index;
    }
    return std::nullopt;
}

bool TreeView::RevealNode(uint64_t nodeId)
{
    if (m_model == nullptr || nodeId == 0u)
        return false;

    (void)ExpandTo(nodeId);

    const auto row = GetRowIndexForNode(nodeId);
    if (!row.has_value())
        return false;

    const float rowHeight = std::max(1.0f, m_settings.rowHeight);
    const float rowTop = static_cast<float>(*row) * rowHeight;
    const float rowBottom = rowTop + rowHeight;

    // Scroll only when the row is actually outside the window. Centring a row that is
    // already visible would move the view for no reason the user asked for.
    if (rowTop < m_scrollOffset)
        SetScrollOffset(rowTop);
    else if (rowBottom > m_scrollOffset + m_settings.height)
        SetScrollOffset(rowBottom - m_settings.height);

    return true;
}

void TreeView::RebuildProjection()
{
    m_rows.clear();
    m_projectionDirty = false;

    if (m_model == nullptr)
        return;

    // The projection is pre-order: a node, then its visible children. That order is what
    // makes a row index meaningful and lets GetRowIndexForNode be a linear scan.
    uint32_t budget = kMaxProjectedRows;
    const uint32_t rootCount = m_model->GetRootCount();
    TreeModelNode node{};
    for (uint32_t index = 0; index < rootCount && budget > 0u; ++index)
    {
        node = TreeModelNode{};
        m_model->GetRoot(index, node);
        AppendProjection(node, 0u, budget);
    }

    // Second pass: mark the selected node's ancestor chain. Doing it here rather than
    // inside AppendProjection is what keeps the projection a single forward walk -- the
    // chain can only be read once every ancestor row exists.
    if (m_selectedNode.has_value())
    {
        for (auto& row : m_rows)
            row.onSelectionPath = IsAncestorOf(row.nodeId, *m_selectedNode);
    }
}

void TreeView::AppendProjection(const TreeModelNode& node, uint32_t depth, uint32_t& budget)
{
    if (budget == 0u || depth > kMaxDepth)
        return;

    VisibleRow row{};
    row.nodeId = node.nodeId;
    row.node = node;
    row.depth = depth;
    row.expanded = node.hasChildren && IsExpanded(node.nodeId);
    // Marked whether or not its parent is open: the flag is read only for rows that
    // exist, and a host drawing the selected path wants it on every row of that path.
    // Whether this node lies on the selection path is decided after the projection is
    // complete, not here: deciding it during the walk would mean walking the tree again
    // from inside its own traversal.
    row.onSelectionPath = false;

    m_rows.push_back(row);
    --budget;

    if (!row.expanded)
        return;

    const uint32_t childCount = m_model->GetChildCount(node.nodeId);
    TreeModelNode child{};
    for (uint32_t index = 0; index < childCount && budget > 0u; ++index)
    {
        child = TreeModelNode{};
        m_model->GetChild(node.nodeId, index, child);
        AppendProjection(child, depth + 1u, budget);
    }
}

bool TreeView::IsAncestorOf(uint64_t ancestorId, uint64_t nodeId) const
{
    if (ancestorId == nodeId)
        return true;
    if (ancestorId == 0u || nodeId == 0u)
        return false;

    // Answered from the projection, which is the only structure that knows each node's
    // parent -- the model exposes children, not parent links, so there is no other way
    // to walk up. Both ids must therefore be projected, which is the correct answer for
    // a caller asking about rows that exist.
    uint32_t targetRow = 0u;
    bool found = false;
    for (uint32_t index = 0; index < m_rows.size(); ++index)
    {
        if (m_rows[index].nodeId == nodeId)
        {
            targetRow = index;
            found = true;
            break;
        }
    }
    if (!found)
        return false;

    // Walk backwards from the target, taking every row shallower than the running depth
    // as one more ancestor. Pre-order guarantees an ancestor appears before its subtree,
    // so this reaches the root in depth steps.
    uint32_t depth = m_rows[targetRow].depth;
    for (uint32_t index = targetRow; index > 0u && depth > 0u; --index)
    {
        if (m_rows[index - 1u].depth < depth)
        {
            depth = m_rows[index - 1u].depth;
            if (m_rows[index - 1u].nodeId == ancestorId)
                return true;
        }
    }
    return false;
}

uint32_t TreeView::CountAncestors(uint64_t nodeId) const
{
    if (nodeId == 0u)
        return 0u;
    const auto& rows = GetVisibleRows();
    for (uint32_t index = 0; index < rows.size(); ++index)
        if (rows[index].nodeId == nodeId)
            return rows[index].depth;
    return 0u;
}

std::unique_ptr<UIElement> TreeView::ReleaseRoot()
{
    return std::move(m_root);
}

UIElement* TreeView::BuildFrame(TreeViewFrameStats* outStats)
{
    TreeViewFrameStats stats{};
    if (m_model == nullptr || m_settings.width <= 0.0f || m_settings.height <= 0.0f)
    {
        m_root.reset();
        if (outStats != nullptr)
            *outStats = stats;
        return nullptr;
    }

    if (m_projectionDirty)
        RebuildProjection();

    // One root per tree, reused across frames. Rebuilding it every frame would throw
    // away the element tree the virtualisation just avoided building.
    if (m_root == nullptr)
    {
        m_root = std::make_unique<UIElement>(UIElementType::Panel, "treeRoot");
        m_root->SetAccessibilityRole(UIAccessibilityRole::Tree);
        m_root->AddClass("ui-tree");
    }
    m_root->ClearChildren();

    const float rowHeight = std::max(1.0f, m_settings.rowHeight);
    const uint32_t totalRows = static_cast<uint32_t>(m_rows.size());
    stats.totalVisibleRows = totalRows;

    // Body is the scroll viewport: it clips to its own rect, so rows scrolled out of the
    // window are not drawn even though they exist as offsets.
    auto body = CreateElement(UIElementType::ScrollView, "treeBody");
    auto bodyLayout = body->GetLayout();
    bodyLayout.mode = UILayoutMode::Absolute;
    bodyLayout.clipChildren = true;
    bodyLayout.size = { m_settings.width, m_settings.height };
    bodyLayout.offsetMin = { 0.0f, 0.0f };
    body->SetLayout(bodyLayout);

    if (totalRows > 0u)
    {
        const uint32_t visibleCount = static_cast<uint32_t>(
            std::ceil(m_settings.height / rowHeight));
        m_firstVisibleRow = std::min(
            static_cast<uint32_t>(std::ceil(m_scrollOffset / rowHeight)), totalRows);
        m_lastVisibleRow = visibleCount > 0u
            ? std::min(m_firstVisibleRow + visibleCount - 1u, totalRows - 1u)
            : m_firstVisibleRow;

        const uint32_t overscan = m_settings.overscanRows;
        const uint32_t begin = m_firstVisibleRow >= overscan ? m_firstVisibleRow - overscan : 0u;
        const uint32_t end = std::min(totalRows, m_firstVisibleRow + visibleCount + overscan);

        for (uint32_t slot = begin; slot < end; ++slot)
        {
            const VisibleRow& row = m_rows[slot];
            const float y = static_cast<float>(slot) * rowHeight - m_scrollOffset;

            auto rowRoot = CreateElement(UIElementType::TreeNode, "treeRow");
            auto rowLayout = rowRoot->GetLayout();
            rowLayout.mode = UILayoutMode::Absolute;
            rowLayout.size = { m_settings.width, rowHeight };
            rowLayout.offsetMin = { 0.0f, y };
            rowRoot->SetLayout(rowLayout);
            rowRoot->SetName(row.node.text);
            rowRoot->AddClass("tree-row");
            if (IsNodeSelected(row.nodeId))
                rowRoot->AddClass("tree-row--selected");
            const uint64_t rowNodeId = row.nodeId;
            rowRoot->AddEventListener(UIEventType::Click, [this, rowNodeId](UIEvent& event)
            {
                const bool additive = (event.modifiers &
                    (UIInputModifierShift | UIInputModifierControl)) != 0u;
                SelectNode(rowNodeId, additive);
                InvalidateProjection();
            });
            struct TreeRowDrag
            {
                bool active = false;
                bool moved = false;
                float startY = 0.0f;
                uint32_t slot = 0u;
            };
            auto drag = std::make_shared<TreeRowDrag>();
            drag->slot = slot;
            rowRoot->AddEventListener(UIEventType::PointerDown, [drag](UIEvent& event)
            {
                drag->active = true;
                drag->moved = false;
                drag->startY = event.position.y;
                event.requestPointerCapture = true;
            });
            rowRoot->AddEventListener(UIEventType::PointerMove, [drag](UIEvent& event)
            {
                if (drag->active && std::abs(event.position.y - drag->startY) > 6.0f)
                    drag->moved = true;
            });
            rowRoot->AddEventListener(UIEventType::PointerUp, [this, drag, rowNodeId, rowHeight](UIEvent& event)
            {
                if (drag->active && drag->moved && OnMoveRequest && !m_rows.empty())
                {
                    const int32_t rowDelta = static_cast<int32_t>(
                        std::round((event.position.y - drag->startY) / rowHeight));
                    const int32_t targetSlot = (std::min)(
                        (std::max)(static_cast<int32_t>(0), static_cast<int32_t>(drag->slot) + rowDelta),
                        static_cast<int32_t>(m_rows.size() - 1u));
                    const uint64_t targetId = m_rows[static_cast<uint32_t>(targetSlot)].nodeId;
                    if (targetId != rowNodeId)
                        (void)OnMoveRequest(rowNodeId, targetId, rowDelta > 0);
                }
                drag->active = false;
                drag->moved = false;
            });

            // Indent by depth so nesting is legible. The arrow column is always reserved,
            // which is what keeps labels at different depths aligned whether or not a row
            // has children.
            const float indent = m_settings.arrowWidth +
                static_cast<float>(row.depth) * m_settings.indentPerLevel;

            if (row.node.hasChildren)
            {
                // A real button, not an element carrying the tag. A row's disclosure arrow is a control the user
                // presses, and the element the tag used to produce could not be pressed at all.
                auto arrow = CreateElement(UIElementType::Button, "treeArrow");
                auto arrowLayout = arrow->GetLayout();
                arrowLayout.mode = UILayoutMode::Absolute;
                arrowLayout.size = { m_settings.arrowWidth, rowHeight };
                arrowLayout.offsetMin = {
                    static_cast<float>(row.depth) * m_settings.indentPerLevel, 0.0f };
                arrow->SetLayout(arrowLayout);
                arrow->AddEventListener(UIEventType::Click, [this, rowNodeId](UIEvent& event)
                {
                    (void)ToggleExpansion(rowNodeId);
                    InvalidateProjection();
                    event.consumed = true;
                });
                // The button is only the hit target; the glyph itself is a disclosure arrow
                // centred in it, pointing down when expanded and right when collapsed.
                auto glyph = std::make_unique<DisclosureArrow>(
                    "treeArrowGlyph",
                    row.expanded ? DisclosureArrowDirection::Down : DisclosureArrowDirection::Right);
                UILayoutParams glyphLayout;
                glyphLayout.mode = UILayoutMode::Absolute;
                glyphLayout.size = { 13.0f, 13.0f };
                glyphLayout.offsetMin = {
                    (std::max)(0.0f, (m_settings.arrowWidth - 13.0f) * 0.5f),
                    (std::max)(0.0f, (rowHeight - 13.0f) * 0.5f) };
                glyph->SetLayout(glyphLayout);
                (void)arrow->AddChild(std::move(glyph));

                (void)rowRoot->AddChild(std::move(arrow));
            }

            auto label = CreateElement(UIElementType::Text, "treeLabel");
            auto labelLayout = label->GetLayout();
            labelLayout.mode = UILayoutMode::Absolute;
            labelLayout.size = { std::max(0.0f, m_settings.width - indent), rowHeight };
            labelLayout.offsetMin = { indent, 0.0f };
            label->SetLayout(labelLayout);
            label->SetText(row.node.text);
            label->SetName(row.node.text);
            (void)rowRoot->AddChild(std::move(label));

            stats.maxDepthBuilt = std::max(stats.maxDepthBuilt, row.depth);
            stats.rowsBuilt = stats.rowsBuilt + 1u;
            (void)body->AddChild(std::move(rowRoot));
        }
    }

    stats.firstVisibleRow = m_firstVisibleRow;
    stats.lastVisibleRow = m_lastVisibleRow;
    stats.allRowsFit = totalRows <= static_cast<uint32_t>(std::ceil(m_settings.height / rowHeight));
    (void)m_root->AddChild(std::move(body));

    if (outStats != nullptr)
        *outStats = stats;
    return m_root.get();
}
} // namespace NLS::UI
