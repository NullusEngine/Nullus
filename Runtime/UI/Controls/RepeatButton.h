#pragma once

#include "UI/Controls/Button.h"

#include "Controls/RepeatButton.generated.h"
#include "Reflection/Macros.h"

namespace NLS::UI
{
    // A push button that fires again while the pointer stays down. The repeat
    // pacing lives in ButtonController; this control only selects the mode and
    // exposes the same label/click surface as Button.
    CLASS(NLS_UI_API RepeatButton final, ElementType("RepeatButton")) : public Button
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new RepeatButton(std::move(name), nodeGuid);
        }

        explicit RepeatButton(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~RepeatButton() override = default;
    };
}
