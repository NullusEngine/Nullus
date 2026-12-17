#include "UI/Controls/EditorFields.h"

#include "UI/Controls/Label.h"
#include "UI/Controls/Toggle.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
namespace
{
    template<class Owner>
    Owner* FindOwner(UIElement* from)
    {
        for (auto* ancestor = from; ancestor != nullptr; ancestor = ancestor->GetParent())
        {
            if (auto* owner = dynamic_cast<Owner*>(ancestor))
                return owner;
        }
        return nullptr;
    }

    const std::vector<std::string>& DefaultCursorNames()
    {
        static const std::vector<std::string> names{
            "Default", "Text", "Pointer", "Move", "ResizeHorizontal", "ResizeVertical", "NotAllowed", "NumericDrag" };
        return names;
    }
}

// CursorField

CursorField::CursorField(std::string name, const NLS::Guid nodeGuid)
    : Dropdown(std::move(name), nodeGuid)
{
    AddClass("cursor-field");
    SetElementType(UIElementType::CursorField);
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<CursorField*>(event.currentTarget))
                self->ApplySelection();
        });
}

void CursorField::Synchronize(const CursorFieldOptions& options)
{
    m_options = options;
    DropdownOptions menu;
    menu.visibleRowCount = 12;
    menu.items = m_options.items.empty() ? DefaultCursorNames() : m_options.items;
    menu.selected = m_options.value;
    if (m_options.mixed)
        menu.placeholder = "Mixed";
    menu.control = m_options.control;
    (void)Dropdown::Synchronize(menu);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void CursorField::SetCursorValue(const int32_t value)
{
    CursorFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void CursorField::ApplySelection()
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

// FontField

FontField::FontField(std::string name, const NLS::Guid nodeGuid)
    : Dropdown(std::move(name), nodeGuid)
{
    AddClass("font-field");
    SetElementType(UIElementType::FontField);
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<FontField*>(event.currentTarget))
                self->ApplySelection();
        });
}

void FontField::Synchronize(const FontFieldOptions& options)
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

void FontField::SetFontValue(std::string value)
{
    FontFieldOptions options = m_options;
    options.value = std::move(value);
    options.mixed = false;
    Synchronize(options);
}

void FontField::ApplySelection()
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

// LoadableSceneIdField

LoadableSceneIdField::LoadableSceneIdField(std::string name, const NLS::Guid nodeGuid)
    : Dropdown(std::move(name), nodeGuid)
{
    AddClass("loadable-scene-id-field");
    SetElementType(UIElementType::LoadableSceneIdField);
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<LoadableSceneIdField*>(event.currentTarget))
                self->ApplySelection();
        });
}

void LoadableSceneIdField::Synchronize(const LoadableSceneIdFieldOptions& options)
{
    m_options = options;
    DropdownOptions menu;
    menu.visibleRowCount = 12;
    menu.items = m_options.items;
    menu.selected = m_options.selectedIndex;
    if (m_options.mixed)
        menu.placeholder = "Mixed";
    menu.control = m_options.control;
    (void)Dropdown::Synchronize(menu);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void LoadableSceneIdField::SetSelectedIndex(const int32_t index)
{
    LoadableSceneIdFieldOptions options = m_options;
    options.selectedIndex = index;
    options.mixed = false;
    Synchronize(options);
}

void LoadableSceneIdField::ApplySelection()
{
    const int32_t selected = GetSelected();
    const bool wasMixed = m_options.mixed;
    if (selected < 0 || (selected == m_options.selectedIndex && !wasMixed))
        return;
    m_options.selectedIndex = selected;
    m_options.mixed = false;
    if (OnSelectionChanged)
        OnSelectionChanged(m_options.selectedIndex);
    Synchronize(m_options);
}

// LoadableObjectIdField

LoadableObjectIdField::LoadableObjectIdField(std::string name, const NLS::Guid nodeGuid)
    : Dropdown(std::move(name), nodeGuid)
{
    AddClass("loadable-object-id-field");
    SetElementType(UIElementType::LoadableObjectIdField);
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<LoadableObjectIdField*>(event.currentTarget))
                self->ApplySelection();
        });
}

void LoadableObjectIdField::Synchronize(const LoadableObjectIdFieldOptions& options)
{
    m_options = options;
    DropdownOptions menu;
    menu.visibleRowCount = 12;
    menu.items = m_options.items;
    menu.selected = m_options.selectedIndex;
    if (m_options.mixed)
        menu.placeholder = "Mixed";
    menu.control = m_options.control;
    (void)Dropdown::Synchronize(menu);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void LoadableObjectIdField::SetSelectedIndex(const int32_t index)
{
    LoadableObjectIdFieldOptions options = m_options;
    options.selectedIndex = index;
    options.mixed = false;
    Synchronize(options);
}

void LoadableObjectIdField::ApplySelection()
{
    const int32_t selected = GetSelected();
    const bool wasMixed = m_options.mixed;
    if (selected < 0 || (selected == m_options.selectedIndex && !wasMixed))
        return;
    m_options.selectedIndex = selected;
    m_options.mixed = false;
    if (OnSelectionChanged)
        OnSelectionChanged(m_options.selectedIndex);
    Synchronize(m_options);
}

// FontDefinitionField

FontDefinitionField::FontDefinitionField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::FontDefinitionField, std::move(name), nodeGuid)
{
    AddClass("font-definition-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.spacing = 4.0f;
    SetLayout(layout);

    auto font = std::make_unique<FontField>(GetName() + "/font");
    font->AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<FontDefinitionField>(event.currentTarget))
                owner->ApplyFontEdit();
        });
    m_font = &static_cast<FontField&>(AddChild(std::move(font)));

    auto size = std::make_unique<FloatField>(GetName() + "/size");
    size->AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<FontDefinitionField>(event.currentTarget))
                owner->ApplySizeEdit();
        });
    m_size = &static_cast<FloatField&>(AddChild(std::move(size)));
}

void FontDefinitionField::ResolveChildren()
{
    m_font = nullptr;
    m_size = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* font = dynamic_cast<FontField*>(child.get()))
            m_font = font;
        else if (auto* size = dynamic_cast<FloatField*>(child.get()))
            m_size = size;
    }
}

void FontDefinitionField::Synchronize(const FontDefinitionFieldOptions& options)
{
    ResolveChildren();
    m_options = options;
    if (m_font != nullptr)
    {
        FontFieldOptions fontOptions;
        fontOptions.items = m_options.fonts;
        fontOptions.value = m_options.value.font;
        fontOptions.mixed = m_options.mixed;
        fontOptions.control = m_options.control;
        m_font->Synchronize(fontOptions);
    }
    if (m_size != nullptr)
    {
        FloatFieldOptions sizeOptions;
        sizeOptions.value = m_options.value.size;
        sizeOptions.mixed = m_options.mixed;
        sizeOptions.control = m_options.control;
        m_size->Synchronize(sizeOptions);
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void FontDefinitionField::ApplyFontEdit()
{
    if (m_font == nullptr)
        return;
    m_options.value.font = m_font->GetFontValue();
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.value);
}

void FontDefinitionField::ApplySizeEdit()
{
    if (m_size == nullptr)
        return;
    m_options.value.size = m_size->GetNumericValue();
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.value);
}

// RatioField

RatioField::RatioField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::RatioField, std::move(name), nodeGuid)
{
    AddClass("ratio-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.spacing = 4.0f;
    SetLayout(layout);

    auto width = std::make_unique<IntegerField>(GetName() + "/width");
    width->AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<RatioField>(event.currentTarget))
                owner->ApplyWidthEdit();
        });
    m_widthField = &static_cast<IntegerField&>(AddChild(std::move(width)));

    auto height = std::make_unique<IntegerField>(GetName() + "/height");
    height->AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<RatioField>(event.currentTarget))
                owner->ApplyHeightEdit();
        });
    m_heightField = &static_cast<IntegerField&>(AddChild(std::move(height)));

    auto lock = std::make_unique<Toggle>(GetName() + "/lock");
    lock->AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<RatioField>(event.currentTarget))
                owner->ApplyLockEdit();
        });
    m_lockToggle = &static_cast<Toggle&>(AddChild(std::move(lock)));
}

void RatioField::ResolveChildren()
{
    m_widthField = nullptr;
    m_heightField = nullptr;
    m_lockToggle = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* field = dynamic_cast<IntegerField*>(child.get()))
        {
            if (m_widthField == nullptr)
                m_widthField = field;
            else if (m_heightField == nullptr)
                m_heightField = field;
        }
        else if (auto* toggle = dynamic_cast<Toggle*>(child.get()))
        {
            m_lockToggle = toggle;
        }
    }
}

void RatioField::Synchronize(const RatioFieldOptions& options)
{
    ResolveChildren();
    m_options = options;
    if (m_widthField != nullptr)
    {
        IntegerFieldOptions fieldOptions;
        fieldOptions.value = m_options.width;
        fieldOptions.mixed = m_options.mixed;
        fieldOptions.control = m_options.control;
        m_widthField->Synchronize(fieldOptions);
    }
    if (m_heightField != nullptr)
    {
        IntegerFieldOptions fieldOptions;
        fieldOptions.value = m_options.height;
        fieldOptions.mixed = m_options.mixed;
        fieldOptions.control = m_options.control;
        m_heightField->Synchronize(fieldOptions);
    }
    if (m_lockToggle != nullptr)
    {
        ToggleOptions toggleOptions;
        toggleOptions.isOn = m_options.locked;
        toggleOptions.control = m_options.control;
        m_lockToggle->Synchronize(toggleOptions);
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void RatioField::ApplyWidthEdit()
{
    if (m_widthField == nullptr)
        return;
    const int32_t width = m_widthField->GetNumericValue();
    int32_t height = m_options.height;
    if (m_options.locked && m_options.width != 0)
        height = static_cast<int32_t>(std::lround(
            static_cast<double>(width) * static_cast<double>(m_options.height) / static_cast<double>(m_options.width)));
    m_options.width = width;
    m_options.height = height;
    m_options.mixed = false;
    if (m_heightField != nullptr)
        m_heightField->SetNumericValue(height);
    if (OnValueChanged)
        OnValueChanged(m_options.width, m_options.height, m_options.locked);
}

void RatioField::ApplyHeightEdit()
{
    if (m_heightField == nullptr)
        return;
    const int32_t height = m_heightField->GetNumericValue();
    int32_t width = m_options.width;
    if (m_options.locked && m_options.height != 0)
        width = static_cast<int32_t>(std::lround(
            static_cast<double>(height) * static_cast<double>(m_options.width) / static_cast<double>(m_options.height)));
    m_options.width = width;
    m_options.height = height;
    m_options.mixed = false;
    if (m_widthField != nullptr)
        m_widthField->SetNumericValue(width);
    if (OnValueChanged)
        OnValueChanged(m_options.width, m_options.height, m_options.locked);
}

void RatioField::ApplyLockEdit()
{
    if (m_lockToggle == nullptr)
        return;
    m_options.locked = m_lockToggle->IsOn();
    if (OnValueChanged)
        OnValueChanged(m_options.width, m_options.height, m_options.locked);
}

// AnimationIterationCountField

AnimationIterationCountField::AnimationIterationCountField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::AnimationIterationCountField, std::move(name), nodeGuid)
{
    AddClass("animation-iteration-count-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.spacing = 4.0f;
    SetLayout(layout);

    auto count = std::make_unique<IntegerField>(GetName() + "/count");
    count->AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<AnimationIterationCountField>(event.currentTarget))
                owner->ApplyCountEdit();
        });
    m_countField = &static_cast<IntegerField&>(AddChild(std::move(count)));

    auto infinite = std::make_unique<Toggle>(GetName() + "/infinite");
    infinite->AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<AnimationIterationCountField>(event.currentTarget))
                owner->ApplyInfiniteEdit();
        });
    m_infiniteToggle = &static_cast<Toggle&>(AddChild(std::move(infinite)));

    auto label = std::make_unique<Label>(GetName() + "/infinite-label");
    label->SetText("Infinite");
    AddChild(std::move(label));
}

void AnimationIterationCountField::ResolveChildren()
{
    m_countField = nullptr;
    m_infiniteToggle = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* field = dynamic_cast<IntegerField*>(child.get()))
            m_countField = field;
        else if (auto* toggle = dynamic_cast<Toggle*>(child.get()))
            m_infiniteToggle = toggle;
    }
}

void AnimationIterationCountField::Synchronize(const AnimationIterationCountFieldOptions& options)
{
    ResolveChildren();
    m_options = options;
    if (m_countField != nullptr)
    {
        IntegerFieldOptions fieldOptions;
        fieldOptions.value = m_options.iterations;
        fieldOptions.mixed = m_options.mixed;
        fieldOptions.control = m_options.control;
        fieldOptions.control.disabled = fieldOptions.control.disabled || m_options.infinite;
        fieldOptions.control.readOnly = fieldOptions.control.readOnly || m_options.infinite;
        m_countField->Synchronize(fieldOptions);
    }
    if (m_infiniteToggle != nullptr)
    {
        ToggleOptions toggleOptions;
        toggleOptions.isOn = m_options.infinite;
        toggleOptions.control = m_options.control;
        m_infiniteToggle->Synchronize(toggleOptions);
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void AnimationIterationCountField::ApplyCountEdit()
{
    if (m_countField == nullptr || m_options.infinite)
        return;
    m_options.iterations = m_countField->GetNumericValue();
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.iterations, m_options.infinite);
}

void AnimationIterationCountField::ApplyInfiniteEdit()
{
    if (m_infiniteToggle == nullptr)
        return;
    m_options.infinite = m_infiniteToggle->IsOn();
    m_options.mixed = false;
    if (m_countField != nullptr)
    {
        IntegerFieldOptions fieldOptions;
        fieldOptions.value = m_options.iterations;
        fieldOptions.control = m_options.control;
        fieldOptions.control.disabled = fieldOptions.control.disabled || m_options.infinite;
        fieldOptions.control.readOnly = fieldOptions.control.readOnly || m_options.infinite;
        m_countField->Synchronize(fieldOptions);
    }
    if (OnValueChanged)
        OnValueChanged(m_options.iterations, m_options.infinite);
}

// BackgroundField

BackgroundField::BackgroundField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::BackgroundField, std::move(name), nodeGuid)
{
    AddClass("background-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.spacing = 4.0f;
    SetLayout(layout);

    auto preview = std::make_unique<UIElement>(UIElementType::Panel, GetName() + "/preview");
    UILayoutParams previewLayout;
    previewLayout.mode = UILayoutMode::Absolute;
    previewLayout.size = { 64.0f, 22.0f };
    preview->SetLayout(previewLayout);
    preview->SetInteractive(true);
    preview->AddEventListener(UIEventType::Click,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<BackgroundField>(event.currentTarget))
            {
                if (owner->OnOpenEditor && owner->GetStyle().enabled)
                    owner->OnOpenEditor(event.position);
            }
        });
    m_preview = &AddChild(std::move(preview));

    auto mode = std::make_unique<Dropdown>(GetName() + "/mode");
    mode->AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<BackgroundField>(event.currentTarget))
                owner->ApplyModeEdit();
        });
    m_modeDropdown = &static_cast<Dropdown&>(AddChild(std::move(mode)));
    RefreshPreview();
}

void BackgroundField::ResolveChildren()
{
    m_preview = nullptr;
    m_modeDropdown = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* dropdown = dynamic_cast<Dropdown*>(child.get()))
            m_modeDropdown = dropdown;
        else if (m_preview == nullptr)
            m_preview = child.get();
    }
}

void BackgroundField::Synchronize(const BackgroundFieldOptions& options)
{
    ResolveChildren();
    m_options = options;
    if (m_modeDropdown != nullptr)
    {
        DropdownOptions menu;
        menu.items = { "None", "Color", "Texture" };
        menu.selected = (std::clamp)(m_options.mode, 0, 2);
        if (m_options.mixed)
            menu.placeholder = "Mixed";
        menu.control = m_options.control;
        (void)m_modeDropdown->Synchronize(menu);
    }
    RefreshPreview();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void BackgroundField::RefreshPreview()
{
    if (m_preview == nullptr)
        return;
    const Maths::Color color = m_options.mode == 1 ? m_options.color
        : m_options.mode == 2 ? Maths::Color{ 0.5f, 0.5f, 0.5f, 1.0f }
        : Maths::Color{ 0.15f, 0.15f, 0.15f, 1.0f };
    m_preview->SetBackgroundColor(color);
}

void BackgroundField::ApplyModeEdit()
{
    if (m_modeDropdown == nullptr)
        return;
    const int32_t selected = m_modeDropdown->GetSelected();
    if (selected < 0 || selected > 2 || selected == m_options.mode)
        return;
    m_options.mode = selected;
    m_options.mixed = false;
    RefreshPreview();
    if (OnBackgroundChanged)
        OnBackgroundChanged(m_options);
}
}
