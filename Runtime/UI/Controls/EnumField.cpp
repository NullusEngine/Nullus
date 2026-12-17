#include "UI/Controls/EnumField.h"

#include "UI/Controls/Dropdown.h"
#include "UI/Controls/SelectionControls.h"

#include <algorithm>

namespace NLS::UI
{
namespace
{
    void FillLayout(UIElement& element)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 1.0f, 1.0f };
        element.SetLayout(layout);
    }
}

EnumField::EnumField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::EnumField, std::move(name), nodeGuid)
{
    AddClass("enum-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
}

bool EnumField::ClipsChildren() const
{
    if (GetLayout().mode == UILayoutMode::Scroll || GetChildren().size() != 1u)
        return UIElement::ClipsChildren();
    const auto* dropdown = dynamic_cast<const Dropdown*>(GetChildren().front().get());
    return (!dropdown || !dropdown->IsOpen()) && UIElement::ClipsChildren();
}
void EnumField::ResolveChildren()
{
    // The reconciler may have replaced a child (it always replaces button strips, whose buttons
    // capture their strip), leaving the cached pointer at a destroyed element. Re-resolving from
    // the live child list keeps Synchronize talking to the child in the tree.
    m_dropdown = nullptr;
    m_strip = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* dropdown = dynamic_cast<Dropdown*>(child.get()))
            m_dropdown = dropdown;
        else if (auto* strip = dynamic_cast<ButtonStripField*>(child.get()))
            m_strip = strip;
    }
}

void EnumField::Synchronize(const EnumFieldOptions& options)
{
    ResolveChildren();
    const bool structureChanged = m_dropdown == nullptr && m_strip == nullptr
        ? !options.items.empty()
        : (options.useButtons != (m_strip != nullptr) || options.multipleSelection != m_options.multipleSelection
            || options.items.size() != m_options.items.size());
    m_options = options;
    if (structureChanged)
        RebuildChild();
    ApplySelection();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void EnumField::RebuildChild()
{
    ClearChildren();
    m_dropdown = nullptr;
    m_strip = nullptr;
    if (m_options.items.empty())
        return;

    if (m_options.useButtons)
    {
        auto strip = std::make_unique<ButtonStripField>(GetName() + "/strip");
        strip->SetMultipleSelection(m_options.multipleSelection);
        FillLayout(*strip);
        for (const auto& item : m_options.items)
            strip->AddOption(item);
        const auto count = strip->GetOptionCount();
        for (uint32_t index = 0; index < count; ++index)
        {
            auto& button = *strip->GetChildren()[index];
            button.AddClass("enum-field__segment");
            UILayoutParams buttonLayout;
            buttonLayout.mode = UILayoutMode::Absolute;
            buttonLayout.anchorMin = { static_cast<float>(index) / static_cast<float>(count), 0.0f };
            buttonLayout.anchorMax = { static_cast<float>(index + 1u) / static_cast<float>(count), 1.0f };
            buttonLayout.offsetMax = { index + 1u == count ? 0.0f : -1.0f, 0.0f };
            button.SetLayout(buttonLayout);
        }
        m_strip = &static_cast<ButtonStripField&>(AddChild(std::move(strip)));
        // Resolved through the strip's live parent at fire time, never a captured EnumField: the
        // reconciler replaces strips with the declaration's, whose captured owner is already gone.
        ButtonStripField* stripOwner = m_strip;
        stripOwner->OnSelectionChanged = [stripOwner](const uint32_t index)
        {
            auto* field = dynamic_cast<EnumField*>(stripOwner->GetParent());
            if (field == nullptr || field->m_syncing)
                return;
            if (field->m_options.multipleSelection)
            {
                if (field->OnItemToggled)
                    field->OnItemToggled(static_cast<int32_t>(index), stripOwner->IsOptionSelected(index));
            }
            else if (field->OnSelectionChanged)
            {
                field->OnSelectionChanged(static_cast<int32_t>(index));
            }
        };
    }
    else
    {
        auto dropdown = std::make_unique<Dropdown>(GetName() + "/dropdown");
        FillLayout(*dropdown);
        // The owner is resolved from the dropdown's live parent at fire time: listener refresh
        // copies this declaration's listener onto the retained dropdown, and a captured EnumField
        // would be the destroyed declaration, not the element in the tree.
        dropdown->AddEventListener(UIEventType::ValueChanged,
            [](UIEvent& event)
            {
                auto* dropdown = dynamic_cast<Dropdown*>(event.currentTarget);
                if (dropdown == nullptr)
                    return;
                auto* field = dynamic_cast<EnumField*>(dropdown->GetParent());
                if (field == nullptr || field->m_syncing)
                    return;
                if (field->OnSelectionChanged)
                    field->OnSelectionChanged(dropdown->GetSelected());
            });
        m_dropdown = &static_cast<Dropdown&>(AddChild(std::move(dropdown)));
    }
}

void EnumField::ApplySelection()
{
    m_syncing = true;
    if (m_dropdown != nullptr)
    {
        DropdownOptions options;
        options.items = m_options.items;
        options.selected = m_options.selected;
        options.checkedRows = m_options.checkedRows;
        options.placeholder = m_options.mixed ? "Mixed" : m_options.placeholder;
        options.visibleRowCount = 12;
        options.control = m_options.control;
        (void)m_dropdown->Synchronize(options);
    }
    else if (m_strip != nullptr)
    {
        m_strip->ClearSelection();
        if (!m_options.mixed)
        {
            if (m_options.multipleSelection)
            {
                const auto count = m_strip->GetOptionCount();
                for (uint32_t index = 0; index < count && index < m_options.checkedRows.size(); ++index)
                {
                    if (m_options.checkedRows[index])
                        m_strip->SetOptionSelected(index, true);
                }
            }
            else if (m_options.selected >= 0
                && static_cast<size_t>(m_options.selected) < m_strip->GetOptionCount())
            {
                m_strip->SetOptionSelected(static_cast<uint32_t>(m_options.selected), true);
            }
        }
    }
    m_syncing = false;
}
}
