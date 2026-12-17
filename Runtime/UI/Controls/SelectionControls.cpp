#include "UI/Controls/SelectionControls.h"

#include "UI/Controls/Button.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/Toggle.h"
#include "UI/Events/InputEventQueue.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace NLS::UI
{
RadioButtonGroup::RadioButtonGroup(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::RadioButtonGroup, std::move(name), nodeGuid)
{
    AddClass("radio-button-group");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Vertical;
    SetLayout(layout);
}

uint32_t RadioButtonGroup::AddOption(std::string text)
{
    auto row = std::make_unique<UIElement>(UIElementType::Panel, "radio-row");
    UILayoutParams rowLayout;
    rowLayout.mode = UILayoutMode::Stack;
    rowLayout.direction = UIStackDirection::Horizontal;
    rowLayout.spacing = 6.0f;
    row->SetLayout(rowLayout);
    row->AddClass("radio-button-group__row");

    auto toggle = std::make_unique<Toggle>("radio-toggle");
    // A radio option is a ring with a dot, not a checkbox: the group tells the toggle which mark
    // to draw, and the toggle stays the one control that paints and flips.
    ToggleOptions toggleOptions;
    toggleOptions.markShape = EToggleMark::Radio;
    toggle->Synchronize(toggleOptions);
    UILayoutParams toggleLayout;
    toggleLayout.size = { 18.0f, 18.0f };
    toggle->SetLayout(toggleLayout);
    const uint32_t index = static_cast<uint32_t>(m_toggles.size());
    toggle->AddEventListener(UIEventType::ValueChanged, [this, index](UIEvent&) { SelectFromToggle(index); });
    Toggle* toggleRaw = &static_cast<Toggle&>(row->AddChild(std::move(toggle)));

    auto label = std::make_unique<Label>(std::move(text));
    label->SetLayout({ .size = { 0.0f, 18.0f } });
    row->AddChild(std::move(label));

    m_toggles.push_back(toggleRaw);
    AddChild(std::move(row));
    if (m_toggles.size() == 1u)
        SetSelected(0u);
    return index;
}

void RadioButtonGroup::SetSelected(const uint32_t index)
{
    if (index >= m_toggles.size())
        return;
    m_selected = index;
    m_syncing = true;
    for (uint32_t option = 0u; option < m_toggles.size(); ++option)
        (void)m_toggles[option]->SetOn(option == index);
    m_syncing = false;
    if (OnSelectionChanged)
        OnSelectionChanged(index);
}

void RadioButtonGroup::SelectFromToggle(const uint32_t index)
{
    if (m_syncing || index >= m_toggles.size() || !m_toggles[index]->GetOptions().isOn)
        return;
    SetSelected(index);
}

ButtonStripField::ButtonStripField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ButtonStripField, std::move(name), nodeGuid)
{
    AddClass("button-strip-field");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    SetLayout(layout);
}

uint32_t ButtonStripField::AddOption(std::string text)
{
    auto button = std::make_unique<Button>(text);
    button->SetText(text);
    button->SetTooltip(text);
    UILayoutParams layout;
    layout.size = { 80.0f, 24.0f };
    button->SetLayout(layout);
    const uint32_t index = static_cast<uint32_t>(m_buttons.size());
    button->AddEventListener(UIEventType::Click, [this, index](UIEvent&) { SelectOption(index); });
    m_buttons.push_back(&static_cast<Button&>(AddChild(std::move(button))));
    m_optionSelected.push_back(false);
    if (m_buttons.size() == 1u && !m_multipleSelection)
        SetSelected(0u);
    return index;
}

void ButtonStripField::SetSelected(const uint32_t index)
{
    if (index >= m_buttons.size())
        return;
    m_selected = index;
    std::fill(m_optionSelected.begin(), m_optionSelected.end(), false);
    m_optionSelected[index] = true;
    SyncSelectedStyles();
    if (OnSelectionChanged)
        OnSelectionChanged(index);
}

void ButtonStripField::SetMultipleSelection(const bool enabled)
{
    if (m_multipleSelection == enabled)
        return;

    m_multipleSelection = enabled;
    if (enabled)
    {
        std::fill(m_optionSelected.begin(), m_optionSelected.end(), false);
        if (m_selected < m_optionSelected.size())
            m_optionSelected[m_selected] = true;
        else
            m_selected = static_cast<uint32_t>(-1);
    }
    else if (!m_buttons.empty())
    {
        const auto selected = std::find(m_optionSelected.begin(), m_optionSelected.end(), true);
        const auto index = selected == m_optionSelected.end()
            ? 0u
            : static_cast<uint32_t>(std::distance(m_optionSelected.begin(), selected));
        m_selected = index;
        std::fill(m_optionSelected.begin(), m_optionSelected.end(), false);
        m_optionSelected[index] = true;
    }
    else
    {
        m_selected = static_cast<uint32_t>(-1);
    }
    SyncSelectedStyles();
}

void ButtonStripField::SetOptionSelected(const uint32_t index, const bool selected)
{
    if (index >= m_optionSelected.size())
        return;
    if (selected && !m_multipleSelection)
        std::fill(m_optionSelected.begin(), m_optionSelected.end(), false);
    m_optionSelected[index] = selected;
    if (selected)
        m_selected = index;
    else if (m_selected == index)
    {
        const auto next = std::find(m_optionSelected.begin(), m_optionSelected.end(), true);
        m_selected = next == m_optionSelected.end()
            ? static_cast<uint32_t>(-1)
            : static_cast<uint32_t>(std::distance(m_optionSelected.begin(), next));
    }
    SyncSelectedStyles();
}

bool ButtonStripField::IsOptionSelected(const uint32_t index) const
{
    return index < m_optionSelected.size() && m_optionSelected[index];
}

void ButtonStripField::ClearSelection()
{
    std::fill(m_optionSelected.begin(), m_optionSelected.end(), false);
    m_selected = static_cast<uint32_t>(-1);
    SyncSelectedStyles();
}

void ButtonStripField::SelectOption(const uint32_t index)
{
    if (index >= m_buttons.size())
        return;
    if (!m_multipleSelection)
    {
        SetSelected(index);
        return;
    }

    m_optionSelected[index] = !m_optionSelected[index];
    const auto selected = std::find(m_optionSelected.begin(), m_optionSelected.end(), true);
    m_selected = selected == m_optionSelected.end()
        ? static_cast<uint32_t>(-1)
        : static_cast<uint32_t>(std::distance(m_optionSelected.begin(), selected));
    SyncSelectedStyles();
    if (OnSelectionChanged)
        OnSelectionChanged(index);
}

void ButtonStripField::SyncSelectedStyles()
{
    for (uint32_t option = 0u; option < m_buttons.size(); ++option)
    {
        if (m_optionSelected[option])
            m_buttons[option]->AddClass("button-strip-field__selected");
        else
            m_buttons[option]->RemoveClass("button-strip-field__selected");
    }
}
}
