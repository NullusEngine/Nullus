#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/HelpBox.generated.h"
#include "Reflection/Macros.h"

namespace NLS::UI
{
    class Label;
    class Shape;

    // A bordered message block: an icon/message row drawn above a status line.
    CLASS(NLS_UI_API HelpBox final, ElementType("HelpBox")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new HelpBox(std::move(name), nodeGuid);
        }

        explicit HelpBox(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~HelpBox() override = default;

        void SetMessage(std::string message);
        [[nodiscard]] const std::string& GetMessage() const;
        void SetSeverity(uint32_t severity);
        [[nodiscard]] uint32_t GetSeverity() const { return m_severity; }

    private:
        // Rebuilds the severity icon (shape plus glyph strokes) for the current severity.
        void RebuildIcon();

        Label* m_label = nullptr;
        Shape* m_iconShape = nullptr;
        uint32_t m_severity = 0u;
    };
}
