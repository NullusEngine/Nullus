#pragma once

#include "UI/Controls/BaseField.h"

#include <algorithm>

namespace NLS::UI
{
    enum class UISliderDirection : uint8_t
    {
        Horizontal,
        Vertical
    };

    // Shared value/range behavior for numeric sliders. The concrete slider supplies the geometry and input mapping;
    // this type owns clamping, normalization and the change event inherited from BaseField.
    template <typename T>
    class BaseSlider : public BaseField<T>
    {
    public:
        explicit BaseSlider(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty())
            : BaseField<T>(std::move(name), nodeGuid)
        {
            BaseField<T>::SetInteractive(true);
        }

        void SetRange(const T minimum, const T maximum)
        {
            m_minimum = (std::min)(minimum, maximum);
            m_maximum = (std::max)(minimum, maximum);
            SetSliderValue(BaseField<T>::GetValue());
        }

        void SetSliderValue(const T value)
        {
            BaseField<T>::SetFieldValue((std::clamp)(value, m_minimum, m_maximum));
        }

        [[nodiscard]] T GetMinimum() const { return m_minimum; }
        [[nodiscard]] T GetMaximum() const { return m_maximum; }
        [[nodiscard]] T GetSliderValue() const { return BaseField<T>::GetValue(); }

        void SetDirection(const UISliderDirection direction) { m_direction = direction; }
        [[nodiscard]] UISliderDirection GetDirection() const { return m_direction; }

        void SetPageSize(const float pageSize) { m_pageSize = (std::max)(0.0f, pageSize); }
        [[nodiscard]] float GetPageSize() const { return m_pageSize; }

        [[nodiscard]] float GetNormalizedValue() const
        {
            if (m_maximum == m_minimum)
                return 0.0f;
            return static_cast<float>(BaseField<T>::GetValue() - m_minimum) /
                static_cast<float>(m_maximum - m_minimum);
        }

    private:
        T m_minimum{};
        T m_maximum{};
        UISliderDirection m_direction = UISliderDirection::Horizontal;
        float m_pageSize = 0.1f;
    };
}
