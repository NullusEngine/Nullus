#pragma once

#include "UI/Controls/TextField.h"

#include "Controls/TextArea.generated.h"

namespace NLS::UI
{
    // A multi-line text field: the text field's editing and painting with the commit mode
    // fixed to MultiLine (Enter inserts a newline) and a height that follows the wrapped
    // line count. TextArea is the same arrangement over its text field.
    CLASS(NLS_UI_API TextArea final, ElementType("TextArea")) : public TextField
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new TextArea(std::move(name), nodeGuid);
        }

        explicit TextArea(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~TextArea() override = default;

        TextArea(const TextArea&) = delete;
        TextArea& operator=(const TextArea&) = delete;

        // Every synchronisation is multi-line: a caller handing single-line options to a
        // text area gets a text area, not a field that secretly commits on Enter.
        void Synchronize(std::string text, TextFieldOptions options);

    protected:
        [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;
    };
}
