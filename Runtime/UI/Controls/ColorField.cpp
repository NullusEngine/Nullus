#include "UI/Controls/ColorField.h"

#include "UI/Controls/Button.h"
#include "UI/Controls/NumericExpression.h"
#include "UI/Controls/NumericField.h"
#include "UI/Controls/PropertyField.h"
#include "UI/Controls/TextField.h"

#include <algorithm>
#include <utility>

namespace NLS::UI
{
namespace
{
    constexpr std::array<const char*, 4> kAxisNames{ "R", "G", "B", "A" };
    constexpr std::array<float NLS::Maths::Color::*, 4> kMembers{
        &NLS::Maths::Color::r, &NLS::Maths::Color::g, &NLS::Maths::Color::b, &NLS::Maths::Color::a };
}

ColorField::ColorField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ColorField, std::move(name), nodeGuid)
{
    AddClass("color-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
}

void ColorField::Synchronize(const ColorFieldOptions& options)
{
    const bool rebuilt = m_swatch == nullptr || options.showAlpha != m_options.showAlpha;
    m_options = options;
    if (rebuilt)
        RebuildChildren();
    else
    {
        UpdateSample();
        SyncChannelTexts();
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void ColorField::RebuildChildren()
{
    m_syncing = true;
    ClearChildren();
    m_swatch = nullptr;
    m_sample = nullptr;
    m_alphaBar = nullptr;
    m_channelFields = {};
    m_channelEditors = {};

    const std::string id = GetName();
    auto swatch = std::make_unique<Button>(id + "/color-preview");
    swatch->SetText(m_options.mixed ? "—" : "");
    swatch->SetTooltip(m_options.mixed ? "Mixed colors" : "Color preview");
    swatch->SetEnabled(m_options.pickerEnabled && !m_options.control.disabled && !m_options.control.readOnly);
    UILayoutParams swatchLayout;
    swatchLayout.mode = UILayoutMode::Absolute;
    swatchLayout.anchorMin = { 0.0f, 0.0f };
    swatchLayout.anchorMax = { 0.14f, 1.0f };
    swatchLayout.offsetMax = { -2.0f, 0.0f };
    swatch->SetLayout(swatchLayout);
    // The owner is resolved from the button's live parent at fire time: listener refresh copies
    // this declaration's listener onto the retained button, and a captured ColorField would be
    // the destroyed declaration, not the element in the tree.
    swatch->AddEventListener(UIEventType::Click,
        [](UIEvent& event)
        {
            auto* field = dynamic_cast<ColorField*>(event.currentTarget != nullptr ? event.currentTarget->GetParent() : nullptr);
            if (field != nullptr && field->OnOpenPicker)
                field->OnOpenPicker(event.position);
        });
    m_swatch = &static_cast<Button&>(AddChild(std::move(swatch)));

    if (!m_options.mixed)
    {
        auto sample = std::make_unique<UIElement>(UIElementType::Panel, id + "/sample");
        sample->SetInteractive(false);
        UILayoutParams sampleLayout;
        sampleLayout.mode = UILayoutMode::Absolute;
        sampleLayout.anchorMax = { 1.0f, 1.0f };
        sampleLayout.offsetMin = { 1.0f, 1.0f };
        sampleLayout.offsetMax = { -1.0f, m_options.showAlpha ? -4.0f : -1.0f };
        sample->SetLayout(sampleLayout);
        m_sample = &static_cast<UIElement&>(m_swatch->AddChild(std::move(sample)));

        if (m_options.showAlpha)
        {
            auto bar = std::make_unique<UIElement>(UIElementType::Panel, id + "/alpha");
            bar->SetInteractive(false);
            bar->SetBackgroundColor({ 1, 1, 1, 1 });
            UILayoutParams barLayout;
            barLayout.mode = UILayoutMode::Absolute;
            barLayout.anchorMin = { 0.0f, 1.0f };
            barLayout.anchorMax = { m_options.color.a, 1.0f };
            barLayout.offsetMin = { 1.0f, -4.0f };
            barLayout.offsetMax = { -1.0f, -1.0f };
            barLayout.size.y = 3.0f;
            bar->SetLayout(barLayout);
            m_alphaBar = &static_cast<UIElement&>(m_swatch->AddChild(std::move(bar)));
        }
    }

    const std::size_t visibleComponents = m_options.showAlpha ? 4u : 3u;
    const float componentWidth = 0.86f / static_cast<float>(visibleComponents);
    for (std::size_t component = 0; component < visibleComponents; ++component)
    {
        const auto member = kMembers[component];
        auto field = std::make_unique<PropertyField>(id + "/" + kAxisNames[component]);
        field->SetAxis(kAxisNames[component]);
        field->SetKind(UIPropertyKind::Float);
        field->AddClass("color-field__channel");
        field->AddClass(std::string("color-field__channel-") + kAxisNames[component]);
        if (!m_options.accessibleName.empty())
            field->SetAccessibilityLabel(m_options.accessibleName + " " + kAxisNames[component]);
        field->SetMixed(m_options.mixed);
        const auto text = m_options.mixed ? std::string{} : NumericField::FormatValue(m_options.color.*member);
        field->SetValueText(text);

        auto editor = std::make_unique<TextField>(id + "/" + kAxisNames[component] + "/editor");
        TextFieldOptions editorOptions;
        editorOptions.commitMode = ETextFieldCommitMode::Continuous;
        editorOptions.control = m_options.control;
        editorOptions.textPadding = kAxisCaptionWidth;
        if (m_options.mixed)
            editorOptions.placeholder = "Mixed";
        editor->Synchronize(text, editorOptions);
        editor->AddClass("ui-text-field");
        editor->AddEventListener(UIEventType::ValueChanged,
            [member, component](UIEvent& event)
            {
                // Resolved from the editor's live ancestry (editor -> PropertyField -> ColorField)
                // for the same listener-refresh reason as the swatch above.
                ColorField* field = nullptr;
                for (auto* ancestor = event.target; ancestor != nullptr && field == nullptr; ancestor = ancestor->GetParent())
                    field = dynamic_cast<ColorField*>(ancestor);
                if (field == nullptr || field->m_syncing || !field->OnColorChanged)
                    return;
                float number = 0.0f;
                std::string error;
                if (!EvaluateExpressionAs(static_cast<const TextField&>(*event.target).GetEditBuffer(), number, error))
                    return;
                if (component == 3u || !field->m_options.hdr)
                    number = (std::clamp)(number, 0.0f, 1.0f);
                auto next = field->m_options.color;
                next.*member = number;
                field->m_options.color = next;
                field->UpdateSample();
                field->OnColorChanged(next, static_cast<int32_t>(component));
            });
        field->SetValueEditor(std::move(editor));

        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.anchorMin = { 0.14f + componentWidth * static_cast<float>(component), 0.0f };
        layout.anchorMax = { 0.14f + componentWidth * static_cast<float>(component + 1u), 1.0f };
        layout.offsetMax = { component + 1u == visibleComponents ? 0.0f : -2.0f, 0.0f };
        field->SetLayout(layout);
        m_channelFields[component] = &static_cast<PropertyField&>(AddChild(std::move(field)));
        m_channelEditors[component] = static_cast<TextField*>(m_channelFields[component]->GetValueEditor());
    }
    m_syncing = false;
    UpdateSample();
}

void ColorField::UpdateSample() const
{
    if (m_sample != nullptr)
    {
        auto colour = m_options.color;
        colour.a = 1.0f;
        m_sample->SetBackgroundColor(colour);
    }
    if (m_alphaBar != nullptr)
    {
        auto layout = m_alphaBar->GetLayout();
        layout.anchorMax.x = (std::clamp)(m_options.color.a, 0.0f, 1.0f);
        m_alphaBar->SetLayout(layout);
    }
}

void ColorField::SyncChannelTexts()
{
    const std::size_t visibleComponents = m_options.showAlpha ? 4u : 3u;
    for (std::size_t component = 0; component < visibleComponents; ++component)
    {
        if (m_channelEditors[component] == nullptr)
            continue;
        const auto member = kMembers[component];
        const auto text = m_options.mixed ? std::string{} : NumericField::FormatValue(m_options.color.*member);
        if (m_channelFields[component] != nullptr)
            m_channelFields[component]->SetValueText(text);
        TextFieldOptions editorOptions;
        editorOptions.commitMode = ETextFieldCommitMode::Continuous;
        editorOptions.control = m_options.control;
        editorOptions.textPadding = kAxisCaptionWidth;
        if (m_options.mixed)
            editorOptions.placeholder = "Mixed";
        m_channelEditors[component]->Synchronize(text, editorOptions);
    }
}
}
