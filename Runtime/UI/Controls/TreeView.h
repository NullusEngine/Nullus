#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/Core/UIElement.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <functional>

namespace NLS::UI
{
// One node as the caller's model supplies it. The tree does not own nodes: the
// caller's model stays the source of truth, and the tree asks only about the children
// of nodes it is about to show.
struct TreeModelNode
{
    // Stable identity. Expanded state and selection survive a model refresh only if
    // this is stable, which is why it is not the node's current position.
    uint64_t nodeId = 0u;

    // The label the row shows.
    std::string text;

    // A colour or icon id the host resolves. Opaque to the core, so the same tree can
    // serve the editor and a runtime canvas.
    uint32_t decorationId = 0u;

    // Whether this node has children at all. Distinct from "is expanded": a leaf and a
    // collapsed parent both report no visible children, and the arrow is drawn for the
    // second only. A model that had to enumerate children to answer this would defeat
    // the virtualisation, so it is stated up front.
    bool hasChildren = false;

    // Whether the node can be selected. Grouping headers usually are not.
    bool selectable = true;

    // An immutable row that is always shown with its children when open: a section
    // header rather than a data node. Reported so the host can style it apart.
    bool isGroup = false;
};

// The caller's data source, in two calls because that is all a virtualised tree needs.
//
// The nesting is expressed through children rather than through a flat pre-order walk
// with depths: a model that had to produce a full pre-order list would have to visit
// every node, which is the cost this control exists to avoid.
class TreeModel
{
public:
    virtual ~TreeModel() = default;

    // The nodes at the root level.
    [[nodiscard]] virtual uint32_t GetRootCount() const = 0;

    // Fills `out` for root node `index`.
    virtual void GetRoot(uint32_t index, TreeModelNode& out) const = 0;

    // Fills `out` for child `index` of `parentId`. Only called for parents the tree is
    // about to draw children of, which means only for expanded visible nodes.
    virtual void GetChild(uint64_t parentId, uint32_t index, TreeModelNode& out) const = 0;

    [[nodiscard]] virtual uint32_t GetChildCount(uint64_t parentId) const = 0;
};

struct TreeViewSettings
{
    // Logical size the tree lays out against.
    float width = 0.0f;
    float height = 0.0f;

    // Row height and the indent applied per depth level. The indent is what makes
    // nesting legible without drawing connecting lines.
    float rowHeight = 22.0f;
    float indentPerLevel = 16.0f;

    // Width reserved on the left for the expand/collapse arrow on every row, so labels
    // at different depths line up whether or not a row has an arrow.
    float arrowWidth = 16.0f;

    // Rows outside the scroll window are not built into the element tree at all. The
    // overscan keeps a partially scrolled row from popping as it enters.
    uint32_t overscanRows = 2u;

    bool allowSelection = true;
    bool allowMultiSelection = false;
    bool zebraStripes = false;
};

struct TreeViewFrameStats
{
    // Rows the projection produced for the visible window -- not the model's node
    // count, and not the number of nodes that happen to exist under expanded parents.
    uint32_t rowsBuilt = 0u;
    // Total rows the current expansion state projects, which is what the scroll range
    // is derived from. A caller comparing this across frames can tell whether an
    // expand changed the content height.
    uint32_t totalVisibleRows = 0u;
    uint32_t firstVisibleRow = 0u;
    uint32_t lastVisibleRow = 0u;
    uint32_t maxDepthBuilt = 0u;
    bool allRowsFit = false;
};

// A virtualised, expandable tree.
//
// The problem that makes this different from a table: a tree's row list is not its
// node list. Collapsed subtrees contribute no rows, so "row 300" cannot be computed
// from a model index -- the projection has to be walked. This class solves that the
// only way it can be solved cheaply: it keeps the flattened row list for the rows the
// current expansion state produces, and rebuilds it only when expansion changes.
//
// That list is the entire reason this control can show a deep hierarchy without
// visiting every node on a frame. A model with 40k nodes and two expanded headings
// projects a handful of rows, and only those become elements.
//
// What it owns: expansion state, selection, the flattened projection, the visible
// window, and the element tree. What it does not own: the node data, drawing, or
// ImGui. Those three omissions are why the same tree can serve an editor hierarchy
// panel and a runtime canvas.
class NLS_UI_API TreeView final
{
public:
    TreeView();
    ~TreeView();

    TreeView(const TreeView&) = delete;
    TreeView& operator=(const TreeView&) = delete;

    // Attaches the data source. Non-owning: the model outlives the tree or the caller
    // clears it first. Replacing the model clears expansion and selection, because
    // those refer to nodes of the old model.
    void SetModel(const TreeModel* model);
    [[nodiscard]] const TreeModel* GetModel() const { return m_model; }

    void SetSettings(const TreeViewSettings& settings);
    [[nodiscard]] const TreeViewSettings& GetSettings() const { return m_settings; }

    // Explicit expansion control. Expanding a node that is already expanded, or a leaf,
    // reports nothing -- a caller forwarding a click on the arrow can call this without
    // first checking whether it is legal.
    [[nodiscard]] bool Expand(uint64_t nodeId);
    [[nodiscard]] bool Collapse(uint64_t nodeId);
    [[nodiscard]] bool ToggleExpansion(uint64_t nodeId);
    [[nodiscard]] bool IsExpanded(uint64_t nodeId) const;

    // Expands every ancestor of `nodeId`, so a node reported by a search can be
    // revealed. Returns true when any ancestor was newly expanded.
    [[nodiscard]] bool ExpandTo(uint64_t nodeId);

    // Collapses every expanded node and clears the expansion set.
    void CollapseAll();

    // Tells the tree the model changed, so the projection is rebuilt on the next
    // frame. A caller that mutates its model and does not call this keeps showing the
    // old projection, which is a deliberate choice: the tree cannot tell a mutation
    // from a frame that changed nothing.
    void InvalidateProjection();

    // Selection, by stable node id. Multi-selection follows the settings
    // allowance and the additive flag the caller passes from modifiers.
    void SetSelectedNode(uint64_t nodeId);
    void SetSelectedNodes(const std::vector<uint64_t>& nodeIds);
    void ClearSelection();
    [[nodiscard]] std::optional<uint64_t> GetSelectedNode() const;
    [[nodiscard]] const std::vector<uint64_t>& GetSelectedNodes() const { return m_selectedNodes; }
    [[nodiscard]] bool IsNodeSelected(uint64_t nodeId) const;
    bool SelectNode(uint64_t nodeId, bool additive);

    // Keyboard navigation used by the retained wrapper. Returns true when the
    // key was consumed and the projection/selection changed.
    bool HandleKeyNavigation(uint32_t keyCode, uint32_t modifiers);

    // Host sinks for interactions a read-only model cannot perform itself.
    std::function<void(uint64_t nodeId, const std::string& text)> OnRenameRequest;
    std::function<bool(uint64_t nodeId, uint64_t targetId, bool after)> OnMoveRequest;

    // Scroll position in pixels, clamped to the range the projection implies.
    void SetScrollOffset(float offset);
    [[nodiscard]] float GetScrollOffset() const { return m_scrollOffset; }

    // Scroll range for the current projection. Depends on how many rows are expanded,
    // so it changes when expansion changes.
    [[nodiscard]] float GetScrollRange() const;

    // Builds the element tree for this frame and returns its root, or null when there
    // is nothing to show. `outStats` reports what the frame cost.
    [[nodiscard]] UIElement* BuildFrame(TreeViewFrameStats* outStats = nullptr);

    [[nodiscard]] UIElement* GetRoot() const { return m_root.get(); }
    // Hands the built tree to a retained control that owns it as a child.
    [[nodiscard]] std::unique_ptr<UIElement> ReleaseRoot();

    // One row of the current projection. Exposed so a host can draw its own decoration
    // without reconstructing the flattening, and so a test can assert the projection
    // directly rather than inferring it from the element tree.
    struct VisibleRow
    {
        uint64_t nodeId = 0u;
        TreeModelNode node{};
        uint32_t depth = 0u;
        // True when the node has children and is currently expanded. Distinct from
        // `hasChildren`, which is why the arrow and the label are drawn by different rules.
        bool expanded = false;
        // True when this row is on the path between the root and the selection, so a
        // host can draw a highlight without walking ancestors itself.
        bool onSelectionPath = false;
    };

    [[nodiscard]] const std::vector<VisibleRow>& GetVisibleRows() const;
    [[nodiscard]] uint32_t GetVisibleRowCount() const;

    // The row that a node id currently occupies, or nullopt when its parent is
    // collapsed and it therefore has no row.
    [[nodiscard]] std::optional<uint32_t> GetRowIndexForNode(uint64_t nodeId) const;

    // Scrolls so the node's row is visible, expanding ancestors first. Returns true when
    // it is visible afterwards.
    [[nodiscard]] bool RevealNode(uint64_t nodeId);

    [[nodiscard]] uint32_t GetFirstVisibleRow() const { return m_firstVisibleRow; }
    [[nodiscard]] uint32_t GetLastVisibleRow() const { return m_lastVisibleRow; }

    // Bumped when the projection, the selection or the visible window changes.
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

private:
    void RebuildProjection();
    // Finds the ancestors of nodeId by searching the model, used by ExpandTo to open a
    // chain to a node that has no row yet. Returns false when the node is not in the model.
    [[nodiscard]] bool FindAncestorChain(uint64_t nodeId, std::vector<uint64_t>& ancestors) const;
    void AppendProjection(const TreeModelNode& node, uint32_t depth, uint32_t& budget);
    [[nodiscard]] bool IsAncestorOf(uint64_t ancestorId, uint64_t nodeId) const;
    [[nodiscard]] uint32_t CountAncestors(uint64_t nodeId) const;
    void Touch() { ++m_revision; }

    const TreeModel* m_model = nullptr;
    TreeViewSettings m_settings{};

    // Expanded nodes, by id. A set rather than a per-node flag because the tree does
    // not own the nodes: the model hands them over per frame and they do not survive.
    std::vector<uint64_t> m_expanded;

    std::optional<uint64_t> m_selectedNode;
    std::vector<uint64_t> m_selectedNodes;
    std::optional<uint32_t> m_selectionAnchorRow;

    // The flattened projection of the current expansion state. Rebuilt lazily so a
    // caller may expand several nodes in one handler and pay for one rebuild.
    std::vector<VisibleRow> m_rows;
    bool m_projectionDirty = true;

    float m_scrollOffset = 0.0f;
    uint32_t m_firstVisibleRow = 0u;
    uint32_t m_lastVisibleRow = 0u;

    std::unique_ptr<UIElement> m_root;
    uint64_t m_revision = 0u;
};
} // namespace NLS::UI
