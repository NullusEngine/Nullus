#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/ToolbarBreadcrumbs.generated.h"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace NLS::UI
{
    // A breadcrumb trail for a toolbar: segments separated by chevrons, each segment a button
    // that reports its index. The host pushes items as it navigates down a hierarchy and pops
    // them on the way back.
    CLASS(NLS_UI_API ToolbarBreadcrumbs final, ElementType("ToolbarBreadcrumbs")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ToolbarBreadcrumbs(std::move(name), nodeGuid);
        }

        explicit ToolbarBreadcrumbs(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ToolbarBreadcrumbs() override = default;

        ToolbarBreadcrumbs(const ToolbarBreadcrumbs&) = delete;
        ToolbarBreadcrumbs& operator=(const ToolbarBreadcrumbs&) = delete;

        void PushItem(std::string label, std::function<void()> clicked = {});
        void PopItem();
        void ClearItems();
        [[nodiscard]] uint32_t GetItemCount() const { return static_cast<uint32_t>(m_items.size()); }
        [[nodiscard]] const std::vector<std::pair<std::string, std::function<void()>>>& GetItems() const { return m_items; }

        // Reconciler/host sync from a declaration element.
        void Synchronize(const ToolbarBreadcrumbs& source);

    private:
        void Rebuild();

        std::vector<std::pair<std::string, std::function<void()>>> m_items;
    };
}
