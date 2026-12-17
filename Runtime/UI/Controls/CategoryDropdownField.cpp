#include "UI/Controls/CategoryDropdownField.h"

namespace NLS::UI
{
CategoryDropdownField::CategoryDropdownField(std::string name, const NLS::Guid nodeGuid)
    : ToolbarMenu(std::move(name), nodeGuid)
{
    AddClass("category-dropdown-field");
    SetElementType(UIElementType::CategoryDropdownField);
}

void CategoryDropdownField::Synchronize(const CategoryDropdownFieldOptions& options)
{
    m_options = options;
    SetText(m_options.value.empty() ? m_options.placeholder : m_options.value);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void CategoryDropdownField::Synchronize(const CategoryDropdownField& source)
{
    if (this == &source)
        return;
    ToolbarMenu::Synchronize(source);
    Synchronize(source.m_options);
}
}
