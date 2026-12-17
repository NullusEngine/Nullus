#include "UI/Controls/TagLayerFields.h"

#include <algorithm>
#include <limits>

namespace NLS::UI
{
namespace
{
    std::string LayerDisplayName(const std::vector<std::string>& names, const uint32_t index)
    {
        return index < names.size() && !names[index].empty()
            ? names[index]
            : "Layer " + std::to_string(index);
    }
}

// TagField

TagField::TagField(std::string name, const NLS::Guid nodeGuid)
    : Dropdown(std::move(name), nodeGuid)
{
    AddClass("tag-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<TagField*>(event.currentTarget))
                self->ApplySelection();
        });
}

void TagField::Synchronize(const TagFieldOptions& options)
{
    m_options = options;
    DropdownOptions menu;
    menu.visibleRowCount = 12;
    menu.items = m_options.items;
    const auto found = std::find(menu.items.begin(), menu.items.end(), m_options.value);
    if (found == menu.items.end() && !m_options.value.empty())
    {
        menu.selected = static_cast<int32_t>(menu.items.size());
        menu.items.push_back(m_options.value);
    }
    else if (found != menu.items.end())
    {
        menu.selected = static_cast<int32_t>(std::distance(menu.items.begin(), found));
    }
    if (m_options.mixed)
        menu.placeholder = "Mixed";
    menu.control = m_options.control;
    (void)Dropdown::Synchronize(menu);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void TagField::SetTagValue(std::string value)
{
    TagFieldOptions options = m_options;
    options.value = std::move(value);
    options.mixed = false;
    Synchronize(options);
}

void TagField::ApplySelection()
{
    const std::string selected = GetSelectedText();
    const bool wasMixed = m_options.mixed;
    if (selected == m_options.value && !wasMixed)
        return;
    m_options.value = selected;
    m_options.mixed = false;
    if (OnSelectionChanged)
        OnSelectionChanged(m_options.value);
    Synchronize(m_options);
}

// LayerField

LayerField::LayerField(std::string name, const NLS::Guid nodeGuid)
    : Dropdown(std::move(name), nodeGuid)
{
    AddClass("layer-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<LayerField*>(event.currentTarget))
                self->ApplySelection();
        });
}

void LayerField::Synchronize(const LayerFieldOptions& options)
{
    m_options = options;
    DropdownOptions menu;
    menu.visibleRowCount = 12;
    menu.items = m_options.items;
    if (m_options.value >= 0 && static_cast<size_t>(m_options.value) < menu.items.size())
    {
        menu.selected = m_options.value;
    }
    else if (m_options.value >= 0)
    {
        menu.selected = static_cast<int32_t>(menu.items.size());
        menu.items.push_back("Layer " + std::to_string(m_options.value));
    }
    if (m_options.mixed)
        menu.placeholder = "Mixed";
    menu.control = m_options.control;
    (void)Dropdown::Synchronize(menu);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void LayerField::SetLayerValue(const int32_t value)
{
    LayerFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void LayerField::ApplySelection()
{
    const int32_t selected = GetSelected();
    const bool wasMixed = m_options.mixed;
    if (selected < 0 || (selected == m_options.value && !wasMixed))
        return;
    m_options.value = selected;
    m_options.mixed = false;
    if (OnSelectionChanged)
        OnSelectionChanged(m_options.value);
    Synchronize(m_options);
}

// LayerMaskField

LayerMaskField::LayerMaskField(std::string name, const NLS::Guid nodeGuid)
    : Dropdown(std::move(name), nodeGuid)
{
    AddClass("layer-mask-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<LayerMaskField*>(event.currentTarget))
                self->ApplySelection();
        });
}

void LayerMaskField::Synchronize(const LayerMaskFieldOptions& options)
{
    m_options = options;
    DropdownOptions menu;
    menu.visibleRowCount = 12;
    menu.items = { "Nothing", "Everything" };
    menu.checkedRows = {
        !m_options.mixed && m_options.mask == 0u,
        !m_options.mixed && m_options.mask == (std::numeric_limits<uint32_t>::max)() };
    std::string summary;
    for (uint32_t index = 0; index < 32u; ++index)
    {
        const std::string name = LayerDisplayName(m_options.layerNames, index);
        const bool selected = (m_options.mask & (uint32_t{ 1 } << index)) != 0u;
        menu.items.push_back(name);
        menu.checkedRows.push_back(!m_options.mixed && selected);
        if (selected)
        {
            if (!summary.empty())
                summary += " | ";
            summary += name;
        }
    }
    // Untouched dropdowns preview the value through their placeholder; the checked rows carry the
    // per-layer state once the menu opens.
    menu.placeholder = m_options.mixed ? "Mixed"
        : m_options.mask == 0u ? "Nothing"
        : m_options.mask == (std::numeric_limits<uint32_t>::max)() ? "Everything"
        : summary;
    menu.control = m_options.control;
    (void)Dropdown::Synchronize(menu);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void LayerMaskField::SetLayerMaskValue(const uint32_t mask)
{
    LayerMaskFieldOptions options = m_options;
    options.mask = mask;
    options.mixed = false;
    Synchronize(options);
}

void LayerMaskField::ApplySelection()
{
    const int32_t index = GetSelected();
    if (index < 0 || index >= 34)
        return;
    uint32_t changedBit = 0u;
    uint32_t nextMask = m_options.mask;
    if (index < 2)
    {
        nextMask = index == 0 ? 0u : (std::numeric_limits<uint32_t>::max)();
    }
    else
    {
        changedBit = uint32_t{ 1 } << static_cast<uint32_t>(index - 2);
        nextMask = m_options.mixed ? (m_options.mask | changedBit) : (m_options.mask ^ changedBit);
    }
    const bool wasMixed = m_options.mixed;
    if (nextMask == m_options.mask && !wasMixed)
        return;
    m_options.mask = nextMask;
    m_options.mixed = false;
    if (OnMaskChanged)
        OnMaskChanged(nextMask, changedBit);
    Synchronize(m_options);
}
}
