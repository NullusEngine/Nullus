#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/PropertyField.generated.h"

#include <cstdint>
#include <functional>
#include <string>

namespace NLS::UI
{
    class Label;

    enum class UIPropertyKind : uint8_t
    {
        Bool,
        Int,
        Float,
        String,
        Enum,
        Color,
        ObjectReference
    };

    // The leading cell an axis caption occupies inside its value field, in logical points.
    // A vector row puts its axis letter there rather than in a gutter outside the box, which
    // is what makes the letter part of the field instead of a label beside it.
    inline constexpr float kAxisCaptionWidth = 14.0f;

    // One labelled property row. The field owns presentation and change notification; the editor owns binding values to
    // the target. A concrete drawer can replace the value side without replacing the row contract.
    CLASS(NLS_UI_API PropertyField final, ElementType("PropertyField")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new PropertyField(std::move(name), nodeGuid);
        }

        explicit PropertyField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void SetLabel(std::string label);
        [[nodiscard]] const std::string& GetLabel() const { return m_label; }

        // A single-component caption drawn inside the value field's leading cell. Setting one
        // stretches the editor across the whole row and gives its text the caption's width as
        // leading space, so the row reads as one box with the component's letter in it. The
        // caption is an interactive child, which is what lets a host bind a scrub gesture to
        // the letter while presses on the number still reach the editor. An empty axis
        // restores the ordinary label-gutter layout.
        void SetAxis(std::string axis);
        [[nodiscard]] const std::string& GetAxis() const { return m_axis; }
        // The caption element, or null for a row with no axis.
        [[nodiscard]] Label* GetAxisCaption() const { return m_axisCaption; }

        void SetValueText(std::string value);
        [[nodiscard]] const std::string& GetValueText() const { return m_valueText; }

        void SetKind(UIPropertyKind kind);
        [[nodiscard]] UIPropertyKind GetKind() const { return m_kind; }

        void SetMixed(bool mixed);
        [[nodiscard]] bool IsMixed() const { return m_mixed; }

        void SetReadOnly(bool readOnly);
        [[nodiscard]] bool IsReadOnly() const { return m_readOnly; }

        void SetValueSelected(bool selected);
        [[nodiscard]] bool IsValueSelected() const { return m_valueSelected; }

        // Installs the interactive editor the value column hosts. The row keeps
        // ownership of presentation; the editor owns its own edit state.
        void SetValueEditor(std::unique_ptr<UIElement> editor);
        [[nodiscard]] UIElement* GetValueEditor() const { return m_valueEditor; }

        [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;
        void OnPaint(UiPaintContext& context) const override;
        void OnDefaultAction(UIEvent& event) override;

        std::function<void(const std::string& value)> OnValueChanged;

    private:
        // Places the editor and gives its text the leading space the caption occupies.
        void LayoutValueEditor();
        // Creates, updates or removes the caption element for the current axis.
        void RefreshAxisCaption();

        std::string m_label;
        std::string m_axis;
        std::string m_valueText;
        UIPropertyKind m_kind = UIPropertyKind::String;
        bool m_mixed = false;
        bool m_readOnly = false;
        bool m_valueSelected = false;
        UIElement* m_valueEditor = nullptr;
        Label* m_axisCaption = nullptr;
    };
}
