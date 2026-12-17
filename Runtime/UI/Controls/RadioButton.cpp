#include "UI/Controls/RadioButton.h"

namespace NLS::UI
{
RadioButton::RadioButton(std::string name, const NLS::Guid nodeGuid)
    : Toggle(std::move(name), nodeGuid)
{
    AddClass("radio-button");
    SetElementType(UIElementType::RadioButton);
}

void RadioButton::Synchronize(const ToggleOptions& options)
{
    ToggleOptions radio = options;
    radio.markShape = EToggleMark::Radio;
    Toggle::Synchronize(radio);
}
}
