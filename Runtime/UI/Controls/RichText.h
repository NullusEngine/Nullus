#pragma once

#include "UI/Controls/Label.h"
#include "UI/Text/UITextPaint.h"

#include <vector>

#include "Controls/RichText.generated.h"

namespace NLS::UI
{
CLASS(NLS_UI_API RichText final, ElementType("RichText")) : public Label
{
public:
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new RichText(std::move(name), nodeGuid);
    }

    explicit RichText(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
    void SetText(std::string text) override;
    void SetTextSpans(std::vector<UITextSpan> spans);
    [[nodiscard]] const std::vector<UITextSpan>& GetTextSpans() const { return m_spans; }

protected:
    void OnPaint(UiPaintContext& context) const override;

private:
    std::vector<UITextSpan> m_spans;
};
} // namespace NLS::UI
