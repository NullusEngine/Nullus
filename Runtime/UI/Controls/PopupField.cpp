#include "UI/Controls/PopupField.h"

namespace NLS::UI
{
PopupField::PopupField(std::string name, const NLS::Guid nodeGuid)
    : Dropdown(std::move(name), nodeGuid)
{
    AddClass("popup-field");
    SetElementType(UIElementType::PopupField);
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<PopupField*>(event.currentTarget))
                self->ApplySelection();
        });
}

void PopupField::Synchronize(const DropdownOptions& options)
{
    (void)Dropdown::Synchronize(options);
}

void PopupField::ApplySelection()
{
    if (OnSelectionChanged)
        OnSelectionChanged(GetSelected());
}
}
