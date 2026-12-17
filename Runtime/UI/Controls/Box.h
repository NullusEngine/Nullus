#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/Box.generated.h"

namespace NLS::UI
{
    // A bordered container with no behaviour of its own: the element a host reaches for
    // when a group of controls needs a visible edge without a title (GroupBox is the titled
    // form). Styling comes from the `box` class and the element's own style.
    CLASS(NLS_UI_API Box final, ElementType("Box")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new Box(std::move(name), nodeGuid);
        }

        explicit Box(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~Box() override = default;

        Box(const Box&) = delete;
        Box& operator=(const Box&) = delete;
    };
}
