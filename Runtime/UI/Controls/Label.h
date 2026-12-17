#pragma once

#include "Reflection/Macros.h"
#include "UI/Core/UIElement.h"

#include <utility>

#include "Controls/Label.generated.h"

namespace NLS::UI
{
// Non-interactive text. Editing state belongs to TextField.
CLASS(NLS_UI_API Label, ElementType("Text")) : public UIElement
{
public:
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new Label(std::move(name), nodeGuid);
    }

    explicit Label(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
    void SetText(std::string text) override;
    [[nodiscard]] const std::string& GetText() const override { return m_text; }
    void SetMasked(bool masked);
    [[nodiscard]] bool IsMasked() const { return m_masked; }

protected:
    Label(UIElementType type, std::string name, NLS::Guid nodeGuid);
    [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 available) const override;
    void OnPaint(UiPaintContext& context) const override;

private:
    PROPERTY(DisplayName("Text"), Getter(GetText), Setter(SetText))
    std::string m_text;
    PROPERTY(DisplayName("Masked"), Getter(IsMasked), Setter(SetMasked))
    bool m_masked = false;
};
} // namespace NLS::UI
