#include "UI/Controls/StyleFields.h"

#include "UI/Controls/Dropdown.h"

#include <algorithm>
#include <array>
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

    void FillLayout(UIElement& element)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Absolute;
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 1.0f, 1.0f };
        element.SetLayout(layout);
    }

    void StackLayout(UIElement& element)
    {
        UILayoutParams layout;
        layout.mode = UILayoutMode::Stack;
        layout.direction = UIStackDirection::Horizontal;
        layout.spacing = 4.0f;
        element.SetLayout(layout);
    }

    constexpr std::array<float, 4> kAngleFactors{ 1.0f, 57.29577951308232f, 0.9f, 360.0f };
}

// AngleField

AngleField::AngleField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::AngleField, std::move(name), nodeGuid)
{
    AddClass("angle-field");
    SetInteractive(true);
    StackLayout(*this);

    auto value = std::make_unique<FloatField>(GetName() + "/value");
    m_valueField = &static_cast<FloatField&>(AddChild(std::move(value)));

    auto unit = std::make_unique<Dropdown>(GetName() + "/unit");
    DropdownOptions unitOptions;
    unitOptions.items = { "°", "rad", "grad", "turn" };
    unitOptions.selected = 0;
    unit->Synchronize(unitOptions);
    m_unitDropdown = &static_cast<Dropdown&>(AddChild(std::move(unit)));

    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            auto* owner = FindOwner<AngleField>(event.currentTarget);
            if (owner == nullptr)
                return;
            if (dynamic_cast<Dropdown*>(event.target) != nullptr)
                owner->ApplyUnitEdit();
            else
                owner->ApplyValueEdit();
        });
}

void AngleField::ResolveChildren()
{
    m_valueField = nullptr;
    m_unitDropdown = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* field = dynamic_cast<FloatField*>(child.get()))
            m_valueField = field;
        else if (auto* dropdown = dynamic_cast<Dropdown*>(child.get()))
            m_unitDropdown = dropdown;
    }
}

void AngleField::Synchronize(const AngleFieldOptions& options)
{
    ResolveChildren();
    m_options = options;
    RefreshDisplay();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void AngleField::RefreshDisplay()
{
    if (m_valueField == nullptr)
        return;
    m_syncing = true;
    FloatFieldOptions valueOptions;
    valueOptions.value = m_options.degrees / kAngleFactors[static_cast<size_t>(std::clamp(m_unit, 0, 3))];
    valueOptions.mixed = m_options.mixed;
    valueOptions.control = m_options.control;
    m_valueField->Synchronize(valueOptions);
    if (m_unitDropdown != nullptr)
    {
        DropdownOptions unitOptions;
        unitOptions.items = { "°", "rad", "grad", "turn" };
        unitOptions.selected = m_unit;
        unitOptions.control = m_options.control;
        (void)m_unitDropdown->Synchronize(unitOptions);
    }
    m_syncing = false;
}

void AngleField::ApplyValueEdit()
{
    if (m_syncing || m_valueField == nullptr)
        return;
    m_options.degrees = m_valueField->GetNumericValue() * kAngleFactors[static_cast<size_t>(std::clamp(m_unit, 0, 3))];
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.degrees);
}

void AngleField::ApplyUnitEdit()
{
    if (m_unitDropdown == nullptr)
        return;
    const int32_t selected = m_unitDropdown->GetSelected();
    if (selected < 0 || selected > 3 || selected == m_unit)
        return;
    m_unit = selected;
    RefreshDisplay();
}

// LengthField

LengthField::LengthField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::LengthField, std::move(name), nodeGuid)
{
    AddClass("length-field");
    SetInteractive(true);
    StackLayout(*this);

    auto value = std::make_unique<FloatField>(GetName() + "/value");
    m_valueField = &static_cast<FloatField&>(AddChild(std::move(value)));

    auto unit = std::make_unique<Dropdown>(GetName() + "/unit");
    DropdownOptions unitOptions;
    unitOptions.items = { "px", "%" };
    unitOptions.selected = 0;
    unit->Synchronize(unitOptions);
    m_unitDropdown = &static_cast<Dropdown&>(AddChild(std::move(unit)));

    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            auto* owner = FindOwner<LengthField>(event.currentTarget);
            if (owner == nullptr)
                return;
            if (dynamic_cast<Dropdown*>(event.target) != nullptr)
                owner->ApplyUnitEdit();
            else
                owner->ApplyValueEdit();
        });
}

void LengthField::ResolveChildren()
{
    m_valueField = nullptr;
    m_unitDropdown = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* field = dynamic_cast<FloatField*>(child.get()))
            m_valueField = field;
        else if (auto* dropdown = dynamic_cast<Dropdown*>(child.get()))
            m_unitDropdown = dropdown;
    }
}

void LengthField::Synchronize(const LengthFieldOptions& options)
{
    ResolveChildren();
    m_options = options;
    if (m_valueField != nullptr)
    {
        FloatFieldOptions valueOptions;
        valueOptions.value = m_options.value.value;
        valueOptions.mixed = m_options.mixed;
        valueOptions.control = m_options.control;
        m_valueField->Synchronize(valueOptions);
    }
    if (m_unitDropdown != nullptr)
    {
        DropdownOptions unitOptions;
        unitOptions.items = { "px", "%" };
        unitOptions.selected = m_options.value.percent ? 1 : 0;
        unitOptions.control = m_options.control;
        (void)m_unitDropdown->Synchronize(unitOptions);
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void LengthField::ApplyValueEdit()
{
    if (m_syncing || m_valueField == nullptr)
        return;
    m_options.value.value = m_valueField->GetNumericValue();
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.value);
}

void LengthField::ApplyUnitEdit()
{
    if (m_syncing || m_unitDropdown == nullptr)
        return;
    const int32_t selected = m_unitDropdown->GetSelected();
    if (selected < 0 || selected > 1)
        return;
    m_options.value.percent = selected == 1;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.value);
}

// TimeValueField

TimeValueField::TimeValueField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::TimeValueField, std::move(name), nodeGuid)
{
    AddClass("time-value-field");
    SetInteractive(true);
    StackLayout(*this);

    auto value = std::make_unique<FloatField>(GetName() + "/value");
    m_valueField = &static_cast<FloatField&>(AddChild(std::move(value)));

    auto unit = std::make_unique<Dropdown>(GetName() + "/unit");
    DropdownOptions unitOptions;
    unitOptions.items = { "s", "ms" };
    unitOptions.selected = 0;
    unit->Synchronize(unitOptions);
    m_unitDropdown = &static_cast<Dropdown&>(AddChild(std::move(unit)));

    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            auto* owner = FindOwner<TimeValueField>(event.currentTarget);
            if (owner == nullptr)
                return;
            if (dynamic_cast<Dropdown*>(event.target) != nullptr)
                owner->ApplyUnitEdit();
            else
                owner->ApplyValueEdit();
        });
}

void TimeValueField::ResolveChildren()
{
    m_valueField = nullptr;
    m_unitDropdown = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* field = dynamic_cast<FloatField*>(child.get()))
            m_valueField = field;
        else if (auto* dropdown = dynamic_cast<Dropdown*>(child.get()))
            m_unitDropdown = dropdown;
    }
}

void TimeValueField::RefreshDisplay()
{
    if (m_valueField == nullptr)
        return;
    m_syncing = true;
    FloatFieldOptions valueOptions;
    valueOptions.value = m_unit == 1 ? m_options.seconds * 1000.0f : m_options.seconds;
    valueOptions.mixed = m_options.mixed;
    valueOptions.control = m_options.control;
    m_valueField->Synchronize(valueOptions);
    if (m_unitDropdown != nullptr)
    {
        DropdownOptions unitOptions;
        unitOptions.items = { "s", "ms" };
        unitOptions.selected = m_unit;
        unitOptions.control = m_options.control;
        (void)m_unitDropdown->Synchronize(unitOptions);
    }
    m_syncing = false;
}

void TimeValueField::Synchronize(const TimeValueFieldOptions& options)
{
    ResolveChildren();
    m_options = options;
    RefreshDisplay();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void TimeValueField::ApplyValueEdit()
{
    if (m_syncing || m_valueField == nullptr)
        return;
    const float display = m_valueField->GetNumericValue();
    m_options.seconds = m_unit == 1 ? display / 1000.0f : display;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.seconds);
}

void TimeValueField::ApplyUnitEdit()
{
    if (m_unitDropdown == nullptr)
        return;
    const int32_t selected = m_unitDropdown->GetSelected();
    if (selected < 0 || selected > 1 || selected == m_unit)
        return;
    m_unit = selected;
    RefreshDisplay();
}

// EnumToggleField

EnumToggleField::EnumToggleField(std::string name, const NLS::Guid nodeGuid)
    : EnumField(std::move(name), nodeGuid)
{
    AddClass("enum-toggle-field");
    SetElementType(UIElementType::EnumToggleField);
}

void EnumToggleField::Synchronize(const EnumFieldOptions& options)
{
    EnumFieldOptions strip = options;
    strip.useButtons = true;
    EnumField::Synchronize(strip);
}

// ScaleField

ScaleField::ScaleField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::ScaleField, std::move(name), nodeGuid)
{
    AddClass("scale-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);

    auto child = std::make_unique<Vector3Field>(GetName() + "/value");
    FillLayout(*child);
    m_valueField = &static_cast<Vector3Field&>(AddChild(std::move(child)));

    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<ScaleField>(event.currentTarget))
                owner->ApplyChildEdit();
        });
}

void ScaleField::ResolveChild()
{
    m_valueField = nullptr;
    for (const auto& child : GetChildren())
        if (child != nullptr)
            if (auto* field = dynamic_cast<Vector3Field*>(child.get()))
                m_valueField = field;
}

void ScaleField::Synchronize(const ScaleFieldOptions& options)
{
    ResolveChild();
    m_options = options;
    if (m_valueField != nullptr)
    {
        Vector3FieldOptions childOptions;
        childOptions.value = m_options.value;
        childOptions.mixed = m_options.mixed;
        childOptions.control = m_options.control;
        m_valueField->Synchronize(childOptions);
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void ScaleField::ApplyChildEdit()
{
    if (m_valueField == nullptr)
        return;
    m_options.value = m_valueField->GetVectorValue();
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.value);
}

// RotateField

RotateField::RotateField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::RotateField, std::move(name), nodeGuid)
{
    AddClass("rotate-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);

    auto child = std::make_unique<Vector3Field>(GetName() + "/value");
    FillLayout(*child);
    m_valueField = &static_cast<Vector3Field&>(AddChild(std::move(child)));

    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<RotateField>(event.currentTarget))
                owner->ApplyChildEdit();
        });
}

void RotateField::ResolveChild()
{
    m_valueField = nullptr;
    for (const auto& child : GetChildren())
        if (child != nullptr)
            if (auto* field = dynamic_cast<Vector3Field*>(child.get()))
                m_valueField = field;
}

void RotateField::Synchronize(const RotateFieldOptions& options)
{
    ResolveChild();
    m_options = options;
    if (m_valueField != nullptr)
    {
        Vector3FieldOptions childOptions;
        childOptions.value = m_options.value;
        childOptions.mixed = m_options.mixed;
        childOptions.control = m_options.control;
        m_valueField->Synchronize(childOptions);
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void RotateField::ApplyChildEdit()
{
    if (m_valueField == nullptr)
        return;
    m_options.value = m_valueField->GetVectorValue();
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.value);
}

// TranslateField

TranslateField::TranslateField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::TranslateField, std::move(name), nodeGuid)
{
    AddClass("translate-field");
    SetInteractive(true);
    StackLayout(*this);

    auto x = std::make_unique<LengthField>(GetName() + "/x");
    m_xField = &static_cast<LengthField&>(AddChild(std::move(x)));
    auto y = std::make_unique<LengthField>(GetName() + "/y");
    m_yField = &static_cast<LengthField&>(AddChild(std::move(y)));

    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* owner = FindOwner<TranslateField>(event.currentTarget))
                owner->ApplyChildEdit();
        });
}

void TranslateField::ResolveChildren()
{
    m_xField = nullptr;
    m_yField = nullptr;
    for (const auto& child : GetChildren())
    {
        if (child == nullptr)
            continue;
        if (auto* field = dynamic_cast<LengthField*>(child.get()))
        {
            if (m_xField == nullptr)
                m_xField = field;
            else if (m_yField == nullptr)
                m_yField = field;
        }
    }
}

void TranslateField::Synchronize(const TranslateFieldOptions& options)
{
    ResolveChildren();
    m_options = options;
    if (m_xField != nullptr)
    {
        LengthFieldOptions childOptions;
        childOptions.value = m_options.x;
        childOptions.mixed = m_options.mixed;
        childOptions.control = m_options.control;
        m_xField->Synchronize(childOptions);
    }
    if (m_yField != nullptr)
    {
        LengthFieldOptions childOptions;
        childOptions.value = m_options.y;
        childOptions.mixed = m_options.mixed;
        childOptions.control = m_options.control;
        m_yField->Synchronize(childOptions);
    }
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void TranslateField::ApplyChildEdit()
{
    if (m_xField == nullptr || m_yField == nullptr)
        return;
    m_options.x = m_xField->GetLengthValue();
    m_options.y = m_yField->GetLengthValue();
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(m_options.x, m_options.y);
}
}
