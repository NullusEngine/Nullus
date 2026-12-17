#pragma once

#include "UI/Controls/ToolbarMenu.h"
#include "UI/Controls/ToolbarSearchField.h"

#include "Controls/ToolbarPopupSearchField.generated.h"

#include <cstdint>
#include <functional>
#include <memory>

namespace NLS::UI
{
    // A toolbar search field with a menu button at its right end: the field edits search text
    // like ToolbarSearchField, and the button opens the host's filter menu popup.
    CLASS(NLS_UI_API ToolbarPopupSearchField final, ElementType("ToolbarPopupSearchField")) : public ToolbarSearchField
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ToolbarPopupSearchField(std::move(name), nodeGuid);
        }

        explicit ToolbarPopupSearchField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ToolbarPopupSearchField() override = default;

        ToolbarPopupSearchField(const ToolbarPopupSearchField&) = delete;
        ToolbarPopupSearchField& operator=(const ToolbarPopupSearchField&) = delete;

        void SetPopupManager(PopupManager& manager);
        void SetMenuBuilder(std::function<std::unique_ptr<UIElement>()> builder);
        void SetOwnerToken(uint64_t token);
        [[nodiscard]] ToolbarMenu& GetMenuButton() { return *m_menuButton; }

        void Synchronize(const ToolbarPopupSearchField& source);

    private:
        void ResolveMenuButton();

        ToolbarMenu* m_menuButton = nullptr;
    };
}
