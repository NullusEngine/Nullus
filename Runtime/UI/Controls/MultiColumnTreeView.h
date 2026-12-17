#pragma once

#include "UI/Controls/TreeView.h"
#include "UI/Core/UIElement.h"

#include "Controls/MultiColumnTreeView.generated.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace NLS::UI
{
    struct MultiColumn
    {
        std::string title;
        // Relative width; the column set is normalized against its total on rebuild.
        float widthFraction = 1.0f;
    };

    // A tree with columns: MultiColumnTreeView. The TreeView controller owns
    // projection, expansion and selection; this element adds a clickable column header row
    // and, for each built row, label cells for the columns after the tree's own name column.
    // Cell text comes from the host's provider keyed by visible row index, since the
    // controller's rows carry labels, not node ids.
    CLASS(NLS_UI_API MultiColumnTreeViewElement final, ElementType("MultiColumnTreeView")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new MultiColumnTreeViewElement(std::move(name), nodeGuid);
        }

        explicit MultiColumnTreeViewElement(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~MultiColumnTreeViewElement() override;

        MultiColumnTreeViewElement(const MultiColumnTreeViewElement&) = delete;
        MultiColumnTreeViewElement& operator=(const MultiColumnTreeViewElement&) = delete;

        // Reconciler/host sync from a declaration element.
        void Synchronize(const MultiColumnTreeViewElement& source);

        void SetModel(const TreeModel* model);
        void SetSettings(const TreeViewSettings& settings);
        void SetColumns(std::vector<MultiColumn> columns);
        void SetCellTextProvider(std::function<std::string(uint32_t visibleIndex, uint32_t columnIndex)> provider);

        bool Expand(uint64_t nodeId);
        bool Collapse(uint64_t nodeId);
        void SetSelectedNode(uint64_t nodeId);
        void SetSelectedNodes(const std::vector<uint64_t>& nodeIds);
        bool SelectNode(uint64_t nodeId, bool additive);
        void SetScrollOffset(float offset);

        void Rebuild();

        // A header cell was clicked; sorting the model is the host's business.
        std::function<void(uint32_t columnIndex)> OnColumnClicked;

    protected:
        void OnDefaultAction(UIEvent& event) override;
        bool HandleWheel(double delta) override;

    private:
        void RefreshLayoutSettings();
        void AppendColumnCells(class UIElement& rowRoot, uint32_t visibleIndex);
        void CollectExpanded(const TreeModel& model, uint64_t parentId, bool isRoot, const TreeView& source,
            std::vector<uint64_t>& out) const;

        std::unique_ptr<TreeView> m_tree;
        std::vector<MultiColumn> m_columns;
        std::function<std::string(uint32_t visibleIndex, uint32_t columnIndex)> m_cellTextProvider;
        uint32_t m_builtRows = 0u;
    };
}
