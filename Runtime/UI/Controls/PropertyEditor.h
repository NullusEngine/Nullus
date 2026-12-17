#pragma once

#include "UI/Controls/PropertyField.h"

#include <memory>

namespace NLS::UI
{
    // A vertical property list. The editor owns the rows; a target adapter fills them from its own model, which is the
    // separation that keeps the Inspector UI from retaining target pointers.
    class NLS_UI_API PropertyEditor final : public UIElement
    {
    public:
        PropertyEditor(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        PropertyField& AddProperty(std::unique_ptr<PropertyField> field);
        void ClearProperties();
        [[nodiscard]] std::size_t GetPropertyCount() const { return m_fields.size(); }
        [[nodiscard]] PropertyField* GetProperty(std::size_t index) const;

    private:
        std::vector<PropertyField*> m_fields;
    };
}
