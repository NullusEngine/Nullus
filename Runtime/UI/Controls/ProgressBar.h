#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/ProgressBar.generated.h"
#include "Reflection/Macros.h"

#include <functional>
#include <string>
#include <utility>

namespace NLS::UI
{
    class Label;
    // A value between minimum and maximum painted as a filled track.
    CLASS(NLS_UI_API ProgressBar final, ElementType("ProgressBar")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ProgressBar(std::move(name), nodeGuid);
        }

        explicit ProgressBar(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ProgressBar() override = default;

        void SetRange(float minimum, float maximum);
        void SetProgressValue(float value);
        bool SetValue(float value) override { SetProgressValue(value); return true; }
        [[nodiscard]] bool TryGetNumberValue(float& value) const override { value = m_value; return true; }
        void SetValueWithoutNotify(float value);
        [[nodiscard]] float GetProgressValue() const { return m_value; }
        [[nodiscard]] float GetMinimum() const { return m_minimum; }
        [[nodiscard]] float GetMaximum() const { return m_maximum; }
        void SetLowValue(float value);
        void SetHighValue(float value);
        void SetValueProperty(float value);
        [[nodiscard]] float GetLowValue() const { return m_minimum; }
        [[nodiscard]] float GetHighValue() const { return m_maximum; }
        [[nodiscard]] float GetNormalizedValue() const;

        // title and value surface styled like the reference skin.
        void SetTitle(std::string title);
        void SetTitleProperty(std::string title);
        [[nodiscard]] const std::string& GetTitle() const { return m_title; }
        void SetText(std::string text) override { SetTitle(std::move(text)); }
        [[nodiscard]] const std::string& GetText() const override { return m_title; }

        std::function<void(float)> OnValueChanged;

        void OnPaint(UiPaintContext& context) const override;

        /**
         * @brief Whether the shared background block paints for this element.
         * @return False: OnPaint draws the track itself from the background colour, and the
         * shared block would paint that colour as a square full-rect behind the rounded track.
         */
        [[nodiscard]] bool PaintsBackground() const override { return false; }

    private:
        PROPERTY(DisplayName("Title"), Getter(GetTitle), Setter(SetTitleProperty)) std::string m_title;
        PROPERTY(DisplayName("Low Value"), Getter(GetLowValue), Setter(SetLowValue)) float m_minimum = 0.0f;
        PROPERTY(DisplayName("High Value"), Getter(GetHighValue), Setter(SetHighValue)) float m_maximum = 1.0f;
        PROPERTY(DisplayName("Value"), Getter(GetProgressValue), Setter(SetValueProperty)) float m_value = 0.0f;
        Label* m_label = nullptr;
    };
}
