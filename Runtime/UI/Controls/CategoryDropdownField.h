#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/ToolbarMenu.h"

#include "Controls/CategoryDropdownField.generated.h"

#include <string>

namespace NLS::UI
{
    struct CategoryDropdownFieldOptions
    {
        // The selected category path text; empty shows the placeholder.
        std::string value;
        std::string placeholder = "Category…";
        ControlOptions control{};
    };

    // A category picker: a menu button showing the selected category path. The popup content
    // (the category tree) is built by the host's menu builder, and choosing inside it reports
    // through the host's own wiring there; this element owns the button, its text and the popup
    // lifecycle through ToolbarMenu.
    CLASS(NLS_UI_API CategoryDropdownField final, ElementType("CategoryDropdownField")) : public ToolbarMenu
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new CategoryDropdownField(std::move(name), nodeGuid);
        }

        explicit CategoryDropdownField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~CategoryDropdownField() override = default;

        CategoryDropdownField(const CategoryDropdownField&) = delete;
        CategoryDropdownField& operator=(const CategoryDropdownField&) = delete;

        void Synchronize(const CategoryDropdownFieldOptions& options);
        void Synchronize(const CategoryDropdownField& source);
        [[nodiscard]] const CategoryDropdownFieldOptions& GetOptions() const { return m_options; }

    private:
        CategoryDropdownFieldOptions m_options{};
    };
}
