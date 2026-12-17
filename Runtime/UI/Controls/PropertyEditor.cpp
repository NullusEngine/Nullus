#include "UI/Controls/PropertyEditor.h"

namespace NLS::UI
{
PropertyEditor::PropertyEditor(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Panel, std::move(name), nodeGuid)
{
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    layout.align = UIAlign::Stretch;
    SetLayout(layout);
}

PropertyField& PropertyEditor::AddProperty(std::unique_ptr<PropertyField> field)
{
    if (!field)
        return AddProperty(std::make_unique<PropertyField>("property"));
    auto* raw = field.get();
    m_fields.push_back(raw);
    AddChild(std::move(field));
    MarkLayoutDirty();
    return *raw;
}

void PropertyEditor::ClearProperties()
{
    ClearChildren();
    m_fields.clear();
    MarkLayoutDirty();
}

PropertyField* PropertyEditor::GetProperty(const std::size_t index) const
{
    return index < m_fields.size() ? m_fields[index] : nullptr;
}
}
