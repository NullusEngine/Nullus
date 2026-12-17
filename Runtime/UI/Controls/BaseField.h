#pragma once

#include "UI/Core/UIElement.h"
#include "UI/Events/EventBase.h"

#include <functional>
#include <string>
#include <utility>

namespace NLS::UI
{
    // Value-bearing control base. It owns the label, the current value, mixed state and the change notification; a
    // concrete field decides how the value is edited and painted.
    template <typename T>
    class BaseField : public UIElement
    {
    public:
        explicit BaseField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty())
            : UIElement(UIElementType::Panel, std::move(name), nodeGuid)
        {
            SetInteractive(true);
        }

        [[nodiscard]] const T& GetValue() const { return m_value; }

        void SetFieldValue(T value)
        {
            if (m_value == value)
                return;
            const T previous = m_value;
            m_value = std::move(value);
            if (OnValueChanged)
                OnValueChanged(previous, m_value);
            ChangeEvent<T> event(previous, m_value);
            event.SetTarget(this);
            InvokeEventCallbacks(event, false);
            MarkPaintDirty();
        }

        void SetLabel(std::string label) { m_label = std::move(label); MarkPaintDirty(); }
        [[nodiscard]] const std::string& GetLabel() const { return m_label; }

        void ShowMixedValue(bool mixed) { m_mixed = mixed; MarkPaintDirty(); }
        [[nodiscard]] bool HasMixedValue() const { return m_mixed; }

        std::function<void(const T& previous, const T& current)> OnValueChanged;

    private:
        T m_value{};
        std::string m_label;
        bool m_mixed = false;
    };
}
