#pragma once

#include "UI/Controls/BaseField.h"

#include "Controls/SliderInt.generated.h"

namespace NLS::UI
{
    CLASS(NLS_UI_API SliderInt final, ElementType("SliderInt")) : public BaseField<int>
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new SliderInt(std::move(name), nodeGuid);
        }

        SliderInt(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void SetRange(int minimum, int maximum);
        [[nodiscard]] int GetMinimum() const { return m_minimum; }
        [[nodiscard]] int GetMaximum() const { return m_maximum; }

        void SetSliderValue(int value);
        [[nodiscard]] int GetSliderValue() const { return GetValue(); }

        [[nodiscard]] float GetNormalizedValue() const;
        void OnPaint(UiPaintContext& context) const override;
        void OnDefaultAction(UIEvent& event) override;

    private:
        int m_minimum = 0;
        int m_maximum = 100;
    };
}
