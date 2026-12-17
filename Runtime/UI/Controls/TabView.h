#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/TabView.generated.h"
#include "Reflection/Macros.h"

#include <memory>
#include <string>
#include <vector>

namespace NLS::UI
{
    class Tab;
    class Label;

    // A tab strip plus the page that belongs to the selected tab.
    CLASS(NLS_UI_API TabView final, ElementType("TabView")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new TabView(std::move(name), nodeGuid);
        }

        explicit TabView(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~TabView() override = default;

        uint32_t AddTab(std::string title, std::unique_ptr<UIElement> page);
        void RemoveTab(uint32_t index);
        void MoveTab(uint32_t from, uint32_t to);
        void SelectTab(uint32_t index);
        void SetActiveTab(uint32_t index) { SelectTab(index); }
        void SetTabsCloseable(bool closeable) { m_closeable = closeable; }
        void SetTabBarOverflow(bool enabled);
        void SetMaxVisibleTabs(uint32_t count);
        void SetOverflowMenuOpen(bool open);
        [[nodiscard]] uint32_t GetOverflowTabCount() const { return static_cast<uint32_t>(m_overflowItems.size()); }
        [[nodiscard]] uint32_t GetSelectedTab() const { return m_selected; }
        [[nodiscard]] uint32_t GetActiveTab() const { return m_selected; }
        [[nodiscard]] uint32_t GetTabCount() const { return static_cast<uint32_t>(m_tabs.size()); }

    private:
        UIElement* m_tabBar = nullptr;
        UIElement* m_pageHost = nullptr;
        std::vector<Tab*> m_tabs;
        std::vector<UIElement*> m_pages;
        uint32_t m_selected = 0u;
        bool m_closeable = false;
        void RefreshOverflow();
        class Button* m_overflowButton = nullptr;
        class Button* m_overflowTabButton = nullptr;
        UIElement* m_overflowMenu = nullptr;
        std::vector<Button*> m_overflowItems;
        bool m_overflowEnabled = false;
        uint32_t m_maxVisibleTabs = 0u;
        int32_t m_dragFrom = -1;
        float m_dragStartX = 0.0f;
        bool m_dragActive = false;
        bool m_suppressClick = false;
    };
}
