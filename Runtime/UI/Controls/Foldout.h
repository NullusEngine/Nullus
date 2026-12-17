#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/Foldout.generated.h"
#include "Reflection/Macros.h"

#include <functional>

namespace NLS::UI
{
    class Label;
    // A header row that reveals a content container. The header stays visible while the content is collapsed, which
    // is why the content is a separate element whose visibility is toggled rather than a hidden subtree of the header.
    CLASS(NLS_UI_API Foldout final, ElementType("Foldout")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new Foldout(std::move(name), nodeGuid);
        }
        Foldout(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~Foldout() override = default;

        Foldout(const Foldout&) = delete;
        Foldout& operator=(const Foldout&) = delete;

        void SetExpanded(bool expanded);
        void SetExpandedWithoutNotify(bool expanded);
        [[nodiscard]] bool IsExpanded() const { return m_expanded; }

        // value surface styled like the reference skin: the folded state is a bool property and
        // writing it reports through listeners unless the caller asks for silence.
        void SetValue(bool value);
        void SetValueWithoutNotify(bool value) { SetExpandedWithoutNotify(value); }
        void SetValueProperty(bool value);
        [[nodiscard]] bool GetValue() const { return m_expanded; }
        void SetToggleOnLabelClick(bool enabled) { m_toggleOnLabelClick = enabled; }
        [[nodiscard]] bool GetToggleOnLabelClick() const { return m_toggleOnLabelClick; }
        void SetText(std::string text) override;
        void SetTextProperty(std::string text);
        [[nodiscard]] const std::string& GetText() const override { return m_text; }

        std::function<void(bool)> OnValueChanged;

        void AddContent(std::unique_ptr<UIElement> content);
        [[nodiscard]] UIElement* GetContent() const { return m_content; }
        [[nodiscard]] UIElement* GetHeader() const { return m_header; }
        void SetHeaderHeight(float height);

        [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;
        void OnPaint(UiPaintContext& context) const override;
        void OnDefaultAction(UIEvent& event) override;

    private:
        PROPERTY(DisplayName("Text"), Getter(GetText), Setter(SetTextProperty)) std::string m_text;
        PROPERTY(DisplayName("Value"), Getter(GetValue), Setter(SetValueProperty)) bool m_expanded = true;
        PROPERTY(DisplayName("Toggle On Label Click"),
            Getter(GetToggleOnLabelClick), Setter(SetToggleOnLabelClick)) bool m_toggleOnLabelClick = false;
        Label* m_label = nullptr;
        float m_arrowWidth = 16.0f;
        float m_headerHeight = 20.0f;
        UIElement* m_header = nullptr;
        UIElement* m_content = nullptr;
    };
}
