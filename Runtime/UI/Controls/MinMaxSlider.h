#pragma once

#include "UI/Controls/BaseSlider.h"
#include "UI/Core/UIElement.h"

#include "Controls/MinMaxSlider.generated.h"
#include "Reflection/Macros.h"

namespace NLS::UI
{
    // A bounded range with two handles. Low and high always satisfy
    // minimum <= low <= high <= maximum; dragging one handle cannot cross the other.
    CLASS(NLS_UI_API MinMaxSlider final, ElementType("MinMaxSlider")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new MinMaxSlider(std::move(name), nodeGuid);
        }

        explicit MinMaxSlider(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~MinMaxSlider() override = default;

        void SetRange(float minimum, float maximum);
        void SetValues(float low, float high);
        [[nodiscard]] float GetMinimum() const { return m_minimum; }
        [[nodiscard]] float GetMaximum() const { return m_maximum; }
        [[nodiscard]] float GetLowValue() const { return m_low; }
        [[nodiscard]] float GetHighValue() const { return m_high; }
        void SetLowLimit(float value);
        void SetHighLimit(float value);
        void SetStep(float step) { m_step = (std::max)(0.0f, step); }
        [[nodiscard]] float GetStep() const { return m_step; }
        void SetDirection(UISliderDirection direction) { m_direction = direction; }
        [[nodiscard]] UISliderDirection GetDirection() const { return m_direction; }

        void OnPaint(UiPaintContext& context) const override;
        void OnDefaultAction(UIEvent& event) override;

        std::function<void(float low, float high)> OnValueChanged;

    private:
        float Normalize(float value) const;
        float ValueAt(float normalized) const;

        float m_minimum = 0.0f;
        float m_maximum = 100.0f;
        float m_low = 0.0f;
        float m_high = 100.0f;
        float m_step = 1.0f;
        UISliderDirection m_direction = UISliderDirection::Horizontal;
        int m_activeHandle = -1;
        int m_focusHandle = 0;
    };
}
