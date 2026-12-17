#pragma once

#include "UI/Controls/Toggle.h"

#include "Controls/RadioButton.generated.h"

namespace NLS::UI
{
    // A single radio button: a Toggle whose mark is forced to the radio ring-and-dot.
    // Mutual exclusion stays with the host or RadioButtonGroup: a lone radio button does not
    // uncheck its siblings by itself.
    CLASS(NLS_UI_API RadioButton final, ElementType("RadioButton")) : public Toggle
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new RadioButton(std::move(name), nodeGuid);
        }

        explicit RadioButton(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~RadioButton() override = default;

        RadioButton(const RadioButton&) = delete;
        RadioButton& operator=(const RadioButton&) = delete;

        void Synchronize(const ToggleOptions& options) override;
    };
}
