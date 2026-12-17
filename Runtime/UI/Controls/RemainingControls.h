#pragma once

#include "UI/Core/UIElement.h"
#include "UI/Controls/TableView.h"

#include "Controls/RemainingControls.generated.h"
#include "Reflection/Macros.h"

#include <functional>
#include <optional>
#include <string_view>
#include <string>
#include <vector>

namespace NLS::UI
{
    class Button;
    class Label;
    class TreeView;
    class TreeModel;
    struct TreeViewSettings;
    class TableView;
    class TableModel;
    struct TableSettings;
    struct TableRow;

    CLASS(NLS_UI_API Toolbar final, ElementType("Toolbar")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new Toolbar(std::move(name), nodeGuid); }
        explicit Toolbar(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        Button* AddItem(std::string text, std::function<void()> onClick = {});
        void AddSeparator();
        void ClearItems();
        void SetOverflowEnabled(bool enabled);
        void SetMaxVisibleItems(uint32_t count);
        void SetOverflowMenuOpen(bool open);
        [[nodiscard]] uint32_t GetItemCount() const { return static_cast<uint32_t>(m_items.size()); }
        [[nodiscard]] uint32_t GetSeparatorCount() const { return static_cast<uint32_t>(m_separators.size()); }
        [[nodiscard]] uint32_t GetOverflowItemCount() const { return static_cast<uint32_t>(m_overflowItems.size()); }
    private:
        void RefreshOverflow();
        std::vector<Button*> m_items;
        std::vector<std::function<void()>> m_itemCallbacks;
        std::vector<UIElement*> m_separators;
        std::vector<Button*> m_overflowItems;
        Button* m_overflowButton = nullptr;
        UIElement* m_overflowMenu = nullptr;
        bool m_overflowEnabled = false;
        uint32_t m_maxVisibleItems = 0u;
    };

    CLASS(NLS_UI_API GenericDropdownMenu final, ElementType("GenericDropdownMenu")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new GenericDropdownMenu(std::move(name), nodeGuid); }
        explicit GenericDropdownMenu(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        Button* AddItem(std::string text, std::function<void()> onChoose = {});
        Button* AddItem(std::string text, bool checked, std::function<void()> onChoose);
        Button* AddDisabledItem(std::string text);
        void AddSeparator();
        void ShowAt(NLS::Maths::Vector2 position);
        void SetOpen(bool open);
        [[nodiscard]] bool IsOpen() const { return m_open; }
        [[nodiscard]] uint32_t GetItemCount() const { return static_cast<uint32_t>(m_items.size()); }
        [[nodiscard]] uint32_t GetSeparatorCount() const { return static_cast<uint32_t>(m_separators.size()); }
        void OnDefaultAction(UIEvent& event) override;
    private:
        std::vector<Button*> m_items;
        std::vector<UIElement*> m_separators;
        bool m_open = false;
    };

    CLASS(NLS_UI_API TwoPaneSplitView final, ElementType("TwoPaneSplitView")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new TwoPaneSplitView(std::move(name), nodeGuid); }
        explicit TwoPaneSplitView(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        UIElement& GetLeftPane() { return *m_left; }
        UIElement& GetRightPane() { return *m_right; }
        void SetSplitRatio(float ratio);
        [[nodiscard]] float GetSplitRatio() const { return m_ratio; }
    private:
        UIElement* m_left = nullptr;
        UIElement* m_right = nullptr;
        float m_ratio = 0.5f;
    };

    CLASS(NLS_UI_API TabDragger final, ElementType("TabDragger")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new TabDragger(std::move(name), nodeGuid); }
        explicit TabDragger(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetAttachedTab(uint32_t index) { m_attachedTab = index; }
        [[nodiscard]] uint32_t GetAttachedTab() const { return m_attachedTab; }
    private:
        uint32_t m_attachedTab = 0u;
    };

    // Retained wrapper around the virtualised TreeView controller. The host
    // supplies a model and settings; Rebuild trades the controller root into
    // this element's child list.
    CLASS(NLS_UI_API TreeViewElement final, ElementType("TreeView", "BaseTreeView")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new TreeViewElement(std::move(name), nodeGuid); }
        explicit TreeViewElement(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~TreeViewElement() override;
        void SetModel(const TreeModel* model);
        void SetSettings(const TreeViewSettings& settings);
        void Rebuild();
        bool HandleWheel(double delta) override;
        void SetScrollOffset(float offset);
        bool Expand(uint64_t nodeId);
        bool Collapse(uint64_t nodeId);
        void SetSelectedNode(uint64_t nodeId);
        void SetSelectedNodes(const std::vector<uint64_t>& nodeIds);
        bool SelectNode(uint64_t nodeId, bool additive);
        void SetNodeMoveCallback(std::function<bool(uint64_t, uint64_t, bool)> callback);
        void SetRenameRequestCallback(std::function<void(uint64_t, const std::string&)> callback);
        void OnDefaultAction(UIEvent& event) override;
        [[nodiscard]] uint32_t GetVisibleRowCount() const;
        [[nodiscard]] uint32_t GetBuiltRowCount() const { return m_builtRows; }
    private:
        std::unique_ptr<TreeView> m_tree;
        uint32_t m_builtRows = 0u;
    };

    // Retained wrapper around the virtualised TableView controller.
    CLASS(NLS_UI_API GridViewControl final, ElementType("GridViewControl")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new GridViewControl(std::move(name), nodeGuid); }
        explicit GridViewControl(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~GridViewControl() override;
        void Synchronize(const GridViewControl& source);
        void SetModel(const TableModel* model);
        void SetSettings(const TableSettings& settings);
        void SetRowBuilder(std::function<std::unique_ptr<UIElement>(const TableRow&, uint32_t)> builder);
        void SetColumns(std::vector<struct TableColumn> columns);
        void SetColumnWidth(std::string_view columnId, float width);
        [[nodiscard]] float GetColumnWidth(std::string_view columnId) const;
        void SetSelectedRow(uint64_t rowId);
        bool SelectRow(uint64_t rowId, bool additive);
        [[nodiscard]] const std::vector<uint64_t>& GetSelectedRows() const;
        bool SortBy(std::string_view columnId, bool ascending);
        [[nodiscard]] const std::string& GetSortColumn() const;
        [[nodiscard]] bool IsSortAscending() const;
        [[nodiscard]] std::optional<uint64_t> GetSelectedRow() const;
        void OnDefaultAction(UIEvent& event) override;
        void Rebuild();
        bool HandleWheel(double delta) override;
        void SetScrollOffset(float offset);
        void SetScrollChangedCallback(std::function<void(float)> callback);
        void SetAutoSizeToLayout(bool enabled);
        [[nodiscard]] uint32_t GetRowCount() const;
        [[nodiscard]] uint32_t GetBuiltRowCount() const { return m_builtRows; }
    private:
        void RefreshLayoutSettings();
        std::unique_ptr<TableView> m_table;
        std::function<std::unique_ptr<UIElement>(const TableRow&, uint32_t)> m_rowBuilder;
        std::function<void(float)> m_scrollChangedCallback;
        float m_requestedScrollOffset = 0.0f;
        bool m_autoSizeToLayout = false;
        uint32_t m_builtRows = 0u;
    };
}
