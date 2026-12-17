#pragma once

#include "UI/Controls/TextField.h"

#include "Controls/ToolbarSearchField.generated.h"

namespace NLS::UI
{
    // A search field: a single-line text field with a magnifier at its left and a clear
    // affordance at its right once text exists. ToolbarSearchField is the same
    // arrangement over its text field.
    CLASS(NLS_UI_API ToolbarSearchField, ElementType("ToolbarSearchField")) : public TextField
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ToolbarSearchField(std::move(name), nodeGuid);
        }

        explicit ToolbarSearchField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ToolbarSearchField() override = default;

        ToolbarSearchField(const ToolbarSearchField&) = delete;
        ToolbarSearchField& operator=(const ToolbarSearchField&) = delete;

    protected:
        [[nodiscard]] float InnerTextPadding() const override { return 22.0f; }
        void OnPaint(UiPaintContext& context) const override;
        void OnDefaultAction(UIEvent& event) override;
    };
}
