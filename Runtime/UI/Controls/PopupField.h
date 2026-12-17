#pragma once

#include "UI/Controls/Dropdown.h"

#include "Controls/PopupField.generated.h"

#include <functional>

namespace NLS::UI
{
    // PopupField<T> in this framework's terms: a dropdown whose choice is reported as an
    // index through a typed callback instead of a generic event. The presentation (closed field,
    // popup list, check on the chosen row) is Dropdown's, shared rather than restated.
    CLASS(NLS_UI_API PopupField final, ElementType("PopupField")) : public Dropdown
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new PopupField(std::move(name), nodeGuid);
        }

        explicit PopupField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~PopupField() override = default;

        PopupField(const PopupField&) = delete;
        PopupField& operator=(const PopupField&) = delete;

        using Dropdown::Synchronize;
        void Synchronize(const DropdownOptions& options);
        void ApplySelection();

        std::function<void(int32_t index)> OnSelectionChanged;
    };
}
