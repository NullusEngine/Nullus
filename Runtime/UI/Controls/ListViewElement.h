#pragma once

#include "UI/Controls/ListView.h"
#include "UI/Core/UIElement.h"

#include "Controls/ListViewElement.generated.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace NLS::UI
{
    // Retained element wrapper around the virtualised ListView controller, the same shape as
    // GridViewControl wraps TableView. The controller owns selection semantics and builds only
    // the rows inside the scroll window; this element adopts that tree, paints the selection
    // highlight the bare controller rows do not carry, and turns pointer and keyboard gestures
    // into controller selection calls. Clicking a row selects it (Shift extends a range, Ctrl
    // toggles), arrow keys move the active row when the list has keyboard navigation.
    CLASS(NLS_UI_API ListViewElement final, ElementType("ListView")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ListViewElement(std::move(name), nodeGuid);
        }

        explicit ListViewElement(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ListViewElement() override;

        ListViewElement(const ListViewElement&) = delete;
        ListViewElement& operator=(const ListViewElement&) = delete;

        // Reconciler/host sync from a declaration element: settings, model, scroll and selection.
        void Synchronize(const ListViewElement& source);

        void SetModel(const ListModel* model);
        void SetSettings(const ListViewSettings& settings);
        [[nodiscard]] const ListViewSettings& GetSettings() const;

        bool SelectRow(uint64_t rowId, EListSelectionMode mode = EListSelectionMode::Replace);
        bool SelectIndex(uint32_t index, EListSelectionMode mode = EListSelectionMode::Replace);
        void ClearSelection();
        [[nodiscard]] const std::vector<uint64_t>& GetSelectedRows() const;
        [[nodiscard]] uint32_t GetSelectedCount() const;
        [[nodiscard]] std::optional<uint64_t> GetActiveRow() const;
        bool StepActive(int32_t delta, bool extendSelection = false);
        bool MoveActiveToEdge(bool toEnd, bool extendSelection = false);
        bool SelectAll();

        void SetScrollOffset(float offset);
        [[nodiscard]] float GetScrollOffset() const;
        [[nodiscard]] float GetScrollRange() const;

        [[nodiscard]] uint32_t GetRowCount() const;
        [[nodiscard]] uint32_t GetBuiltRowCount() const { return m_builtRows; }

        void Rebuild();

        // Reported after a gesture or key step changes the selection or the active row.
        std::function<void(const std::vector<uint64_t>& selected)> OnSelectionChanged;

    protected:
        void OnDefaultAction(UIEvent& event) override;
        bool HandleWheel(double delta) override;

    private:
        void RefreshLayoutSettings();
        /**
         * @brief Refreshes the visible selection without destroying an active pointer target.
         * @param initializeRows Applies disabled label styling only when the rows are first built.
         */
        void ApplyRowStyling(bool initializeRows);
        void NotifySelectionChanged();

        std::unique_ptr<ListView> m_list;
        uint32_t m_builtRows = 0u;
    };
}
