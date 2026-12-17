#include "UI/Controls/ValueFields.h"

#include "UI/Controls/TextField.h"
#include "UI/Controls/Button.h"
#include "UI/Controls/NumericExpression.h"
#include "UI/Controls/NumericField.h"
#include "UI/Controls/PropertyField.h"
#include "UI/Core/UIEvent.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <type_traits>

namespace NLS::UI
{
QuaternionEulerField::QuaternionEulerField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::QuaternionEulerField, std::move(name), nodeGuid)
{
    AddClass("quaternion-euler-field");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.spacing = 4.0f;
    SetLayout(layout);
    const char* labels[] = { "x", "y", "z", "w" };
    for (uint32_t index = 0; index < 4u; ++index)
    {
        auto field = std::make_unique<TextField>("quaternion-" + std::string(labels[index]));
        UILayoutParams fieldLayout;
        fieldLayout.size = { 56.0f, 20.0f };
        field->SetLayout(fieldLayout);
        field->AddEventListener(UIEventType::ValueChanged, [this](UIEvent&) { SyncFromFields(); });
        m_fields[index] = &static_cast<TextField&>(AddChild(std::move(field)));
    }
    SetQuaternionValue(m_value);
}

void QuaternionEulerField::SetQuaternionValue(const NLS::Maths::Vector4 value)
{
    m_value = value;
    m_syncing = true;
    if (m_fields[0]) m_fields[0]->SetText(std::to_string(value.x));
    if (m_fields[1]) m_fields[1]->SetText(std::to_string(value.y));
    if (m_fields[2]) m_fields[2]->SetText(std::to_string(value.z));
    if (m_fields[3]) m_fields[3]->SetText(std::to_string(value.w));
    m_syncing = false;
    MarkPaintDirty();
}

void QuaternionEulerField::SyncFromFields()
{
    if (m_syncing)
        return;
    const auto parse = [](TextField* field, float fallback)
    {
        if (!field)
            return fallback;
        return std::strtof(field->GetText().c_str(), nullptr);
    };
    SetQuaternionValue({ parse(m_fields[0], m_value.x), parse(m_fields[1], m_value.y),
        parse(m_fields[2], m_value.z), parse(m_fields[3], m_value.w) });
}

BoundsField::BoundsField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::BoundsField, std::move(name), nodeGuid)
{
    AddClass("bounds-field");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.spacing = 4.0f;
    SetLayout(layout);
    for (uint32_t index = 0; index < 6u; ++index)
    {
        auto field = std::make_unique<TextField>("bounds-" + std::to_string(index));
        UILayoutParams fieldLayout;
        fieldLayout.size = { 56.0f, 20.0f };
        field->SetLayout(fieldLayout);
        field->AddEventListener(UIEventType::ValueChanged, [this](UIEvent&) { SyncFromFields(); });
        m_fields[index] = &static_cast<TextField&>(AddChild(std::move(field)));
    }
    SetBoundsValue(m_value);
}

void BoundsField::SetBoundsValue(const UIBounds value)
{
    m_value = value;
    m_syncing = true;
    const float components[] = { value.center.x, value.center.y, value.center.z,
        value.extents.x, value.extents.y, value.extents.z };
    for (uint32_t index = 0; index < 6u; ++index)
        if (m_fields[index]) m_fields[index]->SetText(std::to_string(components[index]));
    m_syncing = false;
    MarkPaintDirty();
}

void BoundsField::SyncFromFields()
{
    if (m_syncing)
        return;
    const auto parse = [](TextField* field, float fallback)
    {
        return field ? std::strtof(field->GetText().c_str(), nullptr) : fallback;
    };
    UIBounds value;
    value.center = { parse(m_fields[0], m_value.center.x), parse(m_fields[1], m_value.center.y),
        parse(m_fields[2], m_value.center.z) };
    value.extents = { parse(m_fields[3], m_value.extents.x), parse(m_fields[4], m_value.extents.y),
        parse(m_fields[5], m_value.extents.z) };
    SetBoundsValue(value);
}

BoundsIntField::BoundsIntField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::BoundsIntField, std::move(name), nodeGuid)
{
    AddClass("bounds-int-field");
    UILayoutParams layout;
    layout.mode = UILayoutMode::Stack;
    layout.direction = UIStackDirection::Horizontal;
    layout.spacing = 4.0f;
    SetLayout(layout);
    for (uint32_t index = 0; index < 6u; ++index)
    {
        auto field = std::make_unique<TextField>("bounds-int-" + std::to_string(index));
        UILayoutParams fieldLayout;
        fieldLayout.size = { 56.0f, 20.0f };
        field->SetLayout(fieldLayout);
        field->AddEventListener(UIEventType::ValueChanged, [this](UIEvent&) { SyncFromFields(); });
        m_fields[index] = &static_cast<TextField&>(AddChild(std::move(field)));
    }
    SetBoundsIntValue(m_value);
}

void BoundsIntField::SetBoundsIntValue(const UIBoundsInt value)
{
    m_value = value;
    m_syncing = true;
    const int32_t components[] = { value.center[0], value.center[1], value.center[2],
        value.extents[0], value.extents[1], value.extents[2] };
    for (uint32_t index = 0; index < 6u; ++index)
        if (m_fields[index]) m_fields[index]->SetText(std::to_string(components[index]));
    m_syncing = false;
    MarkPaintDirty();
}

void BoundsIntField::SyncFromFields()
{
    if (m_syncing)
        return;
    const auto parse = [](TextField* field, int32_t fallback)
    {
        return field ? static_cast<int32_t>(std::strtol(field->GetText().c_str(), nullptr, 10)) : fallback;
    };
    UIBoundsInt value;
    value.center = { parse(m_fields[0], m_value.center[0]), parse(m_fields[1], m_value.center[1]),
        parse(m_fields[2], m_value.center[2]) };
    value.extents = { parse(m_fields[3], m_value.extents[0]), parse(m_fields[4], m_value.extents[1]),
        parse(m_fields[5], m_value.extents[2]) };
    SetBoundsIntValue(value);
}


namespace
{
    template<class Owner, class Number, std::size_t Count>
    void BuildVectorAxes(Owner& owner, const std::array<const char*, Count>& labels,
        std::array<TextField*, Count>& editors)
    {
        for (std::size_t component = 0; component < Count; ++component)
        {
            auto field = std::make_unique<PropertyField>(owner.GetName() + "/" + labels[component]);
            field->SetAxis(labels[component]);
            field->SetKind(std::is_integral_v<Number> ? UIPropertyKind::Int : UIPropertyKind::Float);
            auto editor = std::make_unique<TextField>(owner.GetName() + "/" + labels[component] + "/editor");
            TextFieldOptions editorOptions;
            editorOptions.commitMode = ETextFieldCommitMode::Continuous;
            editorOptions.textPadding = kAxisCaptionWidth;
            editor->Synchronize("", editorOptions);
            editor->AddClass("ui-text-field");
            editor->AddEventListener(UIEventType::ValueChanged,
                [component](UIEvent& event)
                {
                    for (auto* ancestor = event.currentTarget; ancestor != nullptr; ancestor = ancestor->GetParent())
                    {
                        if (auto* resolved = dynamic_cast<Owner*>(ancestor))
                        {
                            resolved->ApplyAxisEdit(static_cast<int32_t>(component),
                                static_cast<const TextField&>(*event.target).GetEditBuffer());
                            break;
                        }
                    }
                });
            field->SetValueEditor(std::move(editor));
            editors[component] = static_cast<TextField*>(field->GetValueEditor());

            UILayoutParams layout;
            layout.mode = UILayoutMode::Absolute;
            layout.anchorMin = { static_cast<float>(component) / static_cast<float>(Count), 0.0f };
            layout.anchorMax = { static_cast<float>(component + 1u) / static_cast<float>(Count), 1.0f };
            layout.offsetMax = { component + 1u == Count ? 0.0f : -2.0f, 0.0f };
            field->SetLayout(layout);
            owner.AddChild(std::move(field));
        }
    }


    template<class Owner>
    void SyncVectorMixed(Owner& owner, const bool mixed)
    {
        for (const auto& child : owner.GetChildren())
            if (auto* field = dynamic_cast<PropertyField*>(child.get()))
                field->SetMixed(mixed);
    }

    template<class Vector, class Number, std::size_t Count>
    void SyncVectorAxes(const Vector& value, const std::array<Number Vector::*, Count>& members,
        const std::array<TextField*, Count>& editors, const bool mixed)
    {
        for (std::size_t component = 0; component < Count; ++component)
        {
            if (editors[component] == nullptr)
                continue;
            TextFieldOptions options = editors[component]->GetOptions();
            options.commitMode = ETextFieldCommitMode::Continuous;
            options.textPadding = kAxisCaptionWidth;
            options.placeholder = mixed ? "Mixed" : std::string{};
            editors[component]->Synchronize(
                mixed ? std::string{} : NumericField::FormatValue(NumericValue(value.*members[component])),
                options);
        }
    }

    template<class Vector, class Number, std::size_t Count>
    std::optional<Vector> EditedVectorValue(Vector current,
        const std::array<Number Vector::*, Count>& members, const int32_t component,
        const std::string_view text, const std::optional<Number> minimum,
        const std::optional<Number> maximum)
    {
        if (component < 0 || static_cast<size_t>(component) >= Count)
            return std::nullopt;
        Number number{};
        std::string error;
        if (!EvaluateExpressionAs(text, number, error))
            return std::nullopt;
        const Number low = minimum ? *minimum : (std::numeric_limits<Number>::lowest)();
        const Number high = maximum ? *maximum : (std::numeric_limits<Number>::max)();
        if (low > high)
            return std::nullopt;
        current.*members[static_cast<size_t>(component)] = (std::clamp)(number, low, high);
        return current;
    }

    template<class Owner, class Number, std::size_t Count>
    void ResolveVectorEditors(Owner& owner, std::array<TextField*, Count>& editors)
    {
        editors.fill(nullptr);
        std::size_t next = 0;
        for (const auto& child : owner.GetChildren())
        {
            if (child == nullptr || next >= Count)
                continue;
            if (auto* field = dynamic_cast<PropertyField*>(child.get()))
                editors[next++] = static_cast<TextField*>(field->GetValueEditor());
        }
    }
}

Vector2Field::Vector2Field(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Vector2Field, std::move(name), nodeGuid)
{
    AddClass("vector2-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
    BuildVectorAxes<Vector2Field, float, 2>(*this, { "X", "Y" }, m_editors);
}

void Vector2Field::ResolveEditors()
{
    ResolveVectorEditors<Vector2Field, float, 2>(*this, m_editors);
}

void Vector2Field::Synchronize(const Vector2FieldOptions& options)
{
    ResolveEditors();
    m_options = options;
    m_syncing = true;
    SyncVectorAxes(m_options.value, std::array{ &Maths::Vector2::x, &Maths::Vector2::y }, m_editors, m_options.mixed);
    m_syncing = false;
    SyncVectorMixed(*this, m_options.mixed);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void Vector2Field::SetValue(const Maths::Vector2 value)
{
    Vector2FieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void Vector2Field::ApplyAxisEdit(const int32_t component, const std::string_view text)
{
    if (m_syncing)
        return;
    auto next = EditedVectorValue(m_options.value, std::array{ &Maths::Vector2::x, &Maths::Vector2::y },
        component, text, m_options.minimum, m_options.maximum);
    if (!next)
        return;
    m_options.value = *next;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(*next, component);
}

Vector3Field::Vector3Field(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Vector3Field, std::move(name), nodeGuid)
{
    AddClass("vector3-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
    BuildVectorAxes<Vector3Field, float, 3>(*this, { "X", "Y", "Z" }, m_editors);
}

void Vector3Field::ResolveEditors()
{
    ResolveVectorEditors<Vector3Field, float, 3>(*this, m_editors);
}

void Vector3Field::Synchronize(const Vector3FieldOptions& options)
{
    ResolveEditors();
    m_options = options;
    m_syncing = true;
    SyncVectorAxes(m_options.value, std::array{ &Maths::Vector3::x, &Maths::Vector3::y, &Maths::Vector3::z }, m_editors, m_options.mixed);
    m_syncing = false;
    SyncVectorMixed(*this, m_options.mixed);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void Vector3Field::SetValue(const Maths::Vector3 value)
{
    Vector3FieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void Vector3Field::ApplyAxisEdit(const int32_t component, const std::string_view text)
{
    if (m_syncing)
        return;
    auto next = EditedVectorValue(m_options.value, std::array{ &Maths::Vector3::x, &Maths::Vector3::y, &Maths::Vector3::z },
        component, text, m_options.minimum, m_options.maximum);
    if (!next)
        return;
    m_options.value = *next;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(*next, component);
}

Vector4Field::Vector4Field(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Vector4Field, std::move(name), nodeGuid)
{
    AddClass("vector4-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
    BuildVectorAxes<Vector4Field, float, 4>(*this, { "X", "Y", "Z", "W" }, m_editors);
}

void Vector4Field::ResolveEditors()
{
    ResolveVectorEditors<Vector4Field, float, 4>(*this, m_editors);
}

void Vector4Field::Synchronize(const Vector4FieldOptions& options)
{
    ResolveEditors();
    m_options = options;
    m_syncing = true;
    SyncVectorAxes(m_options.value, std::array{ &Maths::Vector4::x, &Maths::Vector4::y, &Maths::Vector4::z, &Maths::Vector4::w }, m_editors, m_options.mixed);
    m_syncing = false;
    SyncVectorMixed(*this, m_options.mixed);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void Vector4Field::SetValue(const Maths::Vector4 value)
{
    Vector4FieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void Vector4Field::ApplyAxisEdit(const int32_t component, const std::string_view text)
{
    if (m_syncing)
        return;
    auto next = EditedVectorValue(m_options.value, std::array{ &Maths::Vector4::x, &Maths::Vector4::y, &Maths::Vector4::z, &Maths::Vector4::w },
        component, text, m_options.minimum, m_options.maximum);
    if (!next)
        return;
    m_options.value = *next;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(*next, component);
}

Vector2IntField::Vector2IntField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Vector2IntField, std::move(name), nodeGuid)
{
    AddClass("vector2-int-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
    BuildVectorAxes<Vector2IntField, int32_t, 2>(*this, { "X", "Y" }, m_editors);
}

void Vector2IntField::ResolveEditors()
{
    ResolveVectorEditors<Vector2IntField, int32_t, 2>(*this, m_editors);
}

void Vector2IntField::Synchronize(const Vector2IntFieldOptions& options)
{
    ResolveEditors();
    m_options = options;
    m_syncing = true;
    SyncVectorAxes(m_options.value, std::array{ &Maths::Vector2Int::x, &Maths::Vector2Int::y }, m_editors, m_options.mixed);
    m_syncing = false;
    SyncVectorMixed(*this, m_options.mixed);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void Vector2IntField::SetValue(const Maths::Vector2Int value)
{
    Vector2IntFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void Vector2IntField::ApplyAxisEdit(const int32_t component, const std::string_view text)
{
    if (m_syncing)
        return;
    auto next = EditedVectorValue(m_options.value, std::array{ &Maths::Vector2Int::x, &Maths::Vector2Int::y },
        component, text, m_options.minimum, m_options.maximum);
    if (!next)
        return;
    m_options.value = *next;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(*next, component);
}

Vector3IntField::Vector3IntField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::Vector3IntField, std::move(name), nodeGuid)
{
    AddClass("vector3-int-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
    BuildVectorAxes<Vector3IntField, int32_t, 3>(*this, { "X", "Y", "Z" }, m_editors);
}

void Vector3IntField::ResolveEditors()
{
    ResolveVectorEditors<Vector3IntField, int32_t, 3>(*this, m_editors);
}

void Vector3IntField::Synchronize(const Vector3IntFieldOptions& options)
{
    ResolveEditors();
    m_options = options;
    m_syncing = true;
    SyncVectorAxes(m_options.value, std::array{ &Maths::Vector3Int::x, &Maths::Vector3Int::y, &Maths::Vector3Int::z }, m_editors, m_options.mixed);
    m_syncing = false;
    SyncVectorMixed(*this, m_options.mixed);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void Vector3IntField::SetValue(const Maths::Vector3Int value)
{
    Vector3IntFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void Vector3IntField::ApplyAxisEdit(const int32_t component, const std::string_view text)
{
    if (m_syncing)
        return;
    auto next = EditedVectorValue(m_options.value, std::array{ &Maths::Vector3Int::x, &Maths::Vector3Int::y, &Maths::Vector3Int::z },
        component, text, m_options.minimum, m_options.maximum);
    if (!next)
        return;
    m_options.value = *next;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(*next, component);
}

RectField::RectField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::RectField, std::move(name), nodeGuid)
{
    AddClass("rect-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
    BuildVectorAxes<RectField, float, 4>(*this, { "X", "Y", "W", "H" }, m_editors);
}

void RectField::ResolveEditors()
{
    ResolveVectorEditors<RectField, float, 4>(*this, m_editors);
}

void RectField::Synchronize(const RectFieldOptions& options)
{
    ResolveEditors();
    m_options = options;
    m_syncing = true;
    SyncVectorAxes(m_options.value, std::array{ &Maths::Rect::x, &Maths::Rect::y, &Maths::Rect::width, &Maths::Rect::height }, m_editors, m_options.mixed);
    m_syncing = false;
    SyncVectorMixed(*this, m_options.mixed);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void RectField::SetValue(const Maths::Rect value)
{
    RectFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void RectField::ApplyAxisEdit(const int32_t component, const std::string_view text)
{
    if (m_syncing)
        return;
    auto next = EditedVectorValue(m_options.value, std::array{ &Maths::Rect::x, &Maths::Rect::y, &Maths::Rect::width, &Maths::Rect::height },
        component, text, m_options.minimum, m_options.maximum);
    if (!next)
        return;
    m_options.value = *next;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(*next, component);
}

RectIntField::RectIntField(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::RectIntField, std::move(name), nodeGuid)
{
    AddClass("rect-int-field");
    SetInteractive(true);
    UILayoutParams layout;
    layout.mode = UILayoutMode::Absolute;
    SetLayout(layout);
    BuildVectorAxes<RectIntField, int32_t, 4>(*this, { "X", "Y", "W", "H" }, m_editors);
}

void RectIntField::ResolveEditors()
{
    ResolveVectorEditors<RectIntField, int32_t, 4>(*this, m_editors);
}

void RectIntField::Synchronize(const RectIntFieldOptions& options)
{
    ResolveEditors();
    m_options = options;
    m_syncing = true;
    SyncVectorAxes(m_options.value, std::array{ &Maths::RectInt::x, &Maths::RectInt::y, &Maths::RectInt::width, &Maths::RectInt::height }, m_editors, m_options.mixed);
    m_syncing = false;
    SyncVectorMixed(*this, m_options.mixed);
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void RectIntField::SetValue(const Maths::RectInt value)
{
    RectIntFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void RectIntField::ApplyAxisEdit(const int32_t component, const std::string_view text)
{
    if (m_syncing)
        return;
    auto next = EditedVectorValue(m_options.value, std::array{ &Maths::RectInt::x, &Maths::RectInt::y, &Maths::RectInt::width, &Maths::RectInt::height },
        component, text, m_options.minimum, m_options.maximum);
    if (!next)
        return;
    m_options.value = *next;
    m_options.mixed = false;
    if (OnValueChanged)
        OnValueChanged(*next, component);
}

MaskField::MaskField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("mask-field");
    auto menu = std::make_unique<UIElement>(UIElementType::Panel, "mask-menu");
    UILayoutParams menuLayout;
    menuLayout.mode = UILayoutMode::Absolute;
    menuLayout.offsetMin = { 0.0f, 22.0f };
    menuLayout.size = { 180.0f, 24.0f };
    menuLayout.clipChildren = true;
    menu->SetLayout(menuLayout);
    menu->AddClass("mask-field__menu");
    m_menu = &AddChild(std::move(menu));
    m_menu->SetVisible(false);
}

void MaskField::SetMaskValue(const int32_t value)
{
    m_mask = value;
    RefreshDisplay();
}

void MaskField::SetMixed(const bool mixed)
{
    m_mixed = mixed;
    RefreshDisplay();
}

void MaskField::SetOptions(std::vector<std::string> options)
{
    if (options.size() > 32u)
        options.resize(32u);
    m_options = std::move(options);
    if (m_menu == nullptr)
        return;
    m_menu->ClearChildren();
    UILayoutParams menuLayout = m_menu->GetLayout();
    menuLayout.size.y = static_cast<float>(m_options.size()) * 24.0f;
    m_menu->SetLayout(menuLayout);
    for (uint32_t index = 0; index < m_options.size(); ++index)
    {
        const auto option = m_options[index];
        const auto bit = uint32_t{1u} << index;
        const bool selected = (static_cast<uint32_t>(m_mask) & bit) != 0u;
        auto item = std::make_unique<Button>((m_mixed ? "— " : selected ? "✓ " : "   ") + option);
        UILayoutParams itemLayout;
        itemLayout.mode = UILayoutMode::Absolute;
        itemLayout.size = { 180.0f, 24.0f };
        itemLayout.offsetMin = { 0.0f, static_cast<float>(index) * 24.0f };
        item->SetLayout(itemLayout);
        item->AddEventListener(UIEventType::Click, [this, index, bit, option](UIEvent& event)
        {
            const bool enabled = m_mixed || (static_cast<uint32_t>(m_mask) & bit) == 0u;
            if (enabled)
                m_mask = static_cast<int32_t>(static_cast<uint32_t>(m_mask) | bit);
            else
                m_mask = static_cast<int32_t>(static_cast<uint32_t>(m_mask) & ~bit);
            m_mixed = false;
            if (auto* button = dynamic_cast<Button*>(event.target))
                button->SetText(std::string(enabled ? "✓ " : "   ") + option);
            RefreshDisplay();
            SetMenuOpen(false);
            if (m_onMaskChanged)
                m_onMaskChanged(index, enabled);
            event.consumed = true;
        });
        m_menu->AddChild(std::move(item));
    }
    RefreshDisplay();
}

void MaskField::RefreshDisplay()
{
    if (m_mixed)
    {
        SetText("Mixed");
        return;
    }
    if (m_options.empty())
    {
        SetText(std::to_string(m_mask));
        return;
    }
    const auto bits = static_cast<uint32_t>(m_mask);
    const auto allBits = m_options.size() == 32u
        ? UINT32_MAX
        : (m_options.empty() ? 0u : ((uint32_t{1u} << m_options.size()) - 1u));
    if (bits == 0u)
    {
        SetText("Nothing");
        return;
    }
    if (bits == allBits)
    {
        SetText("Everything");
        return;
    }
    std::string summary;
    for (uint32_t index = 0; index < m_options.size(); ++index)
    {
        if ((bits & (uint32_t{1u} << index)) == 0u)
            continue;
        if (!summary.empty())
            summary += " | ";
        summary += m_options[index];
    }
    SetText(std::move(summary));
}

void MaskField::SetMenuOpen(const bool open)
{
    m_menuOpen = open;
    if (m_menu != nullptr)
        m_menu->SetVisible(open);
}

void MaskField::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::KeyDown && event.keyCode == 27u)
    {
        SetMenuOpen(false);
        event.consumed = true;
        return;
    }
    if (event.type == UIEventType::Click && !m_options.empty())
    {
        SetMenuOpen(!m_menuOpen);
        event.consumed = true;
        return;
    }
    TextField::OnDefaultAction(event);
}

Mask64Field::Mask64Field(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("mask64-field");
    auto menu = std::make_unique<UIElement>(UIElementType::Panel, "mask64-menu");
    UILayoutParams menuLayout;
    menuLayout.mode = UILayoutMode::Absolute;
    menuLayout.offsetMin = { 0.0f, 22.0f };
    menuLayout.size = { 180.0f, 24.0f };
    menuLayout.clipChildren = true;
    menu->SetLayout(menuLayout);
    menu->AddClass("mask64-field__menu");
    m_menu = &AddChild(std::move(menu));
    m_menu->SetVisible(false);
}

void Mask64Field::SetMask64Value(const uint64_t value)
{
    m_mask = value;
    RefreshDisplay();
}

void Mask64Field::SetOptions(std::vector<std::string> options)
{
    m_options = std::move(options);
    if (m_menu == nullptr)
        return;
    m_menu->ClearChildren();
    UILayoutParams menuLayout = m_menu->GetLayout();
    menuLayout.size.y = static_cast<float>(m_options.size()) * 24.0f;
    m_menu->SetLayout(menuLayout);
    for (uint32_t index = 0; index < m_options.size() && index < 64u; ++index)
    {
        auto item = std::make_unique<Button>(m_options[index]);
        UILayoutParams itemLayout;
        itemLayout.mode = UILayoutMode::Absolute;
        itemLayout.size = { 180.0f, 24.0f };
        itemLayout.offsetMin = { 0.0f, static_cast<float>(index) * 24.0f };
        item->SetLayout(itemLayout);
        item->AddEventListener(UIEventType::Click, [this, index](UIEvent& event)
        {
            m_mask ^= (uint64_t{ 1u } << index);
            RefreshDisplay();
            SetMenuOpen(false);
            event.consumed = true;
        });
        m_menu->AddChild(std::move(item));
    }
    RefreshDisplay();
}

void Mask64Field::RefreshDisplay()
{
    if (m_options.empty())
    {
        SetText(std::to_string(m_mask));
        return;
    }
    std::string summary;
    for (uint32_t index = 0; index < m_options.size() && index < 64u; ++index)
    {
        if ((m_mask & (uint64_t{ 1u } << index)) == 0u)
            continue;
        if (!summary.empty())
            summary += " | ";
        summary += m_options[index];
    }
    SetText(std::move(summary));
}

void Mask64Field::SetMenuOpen(const bool open)
{
    if (m_menu != nullptr)
        m_menu->SetVisible(open);
}

void Mask64Field::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::KeyDown && event.keyCode == 27u)
    {
        SetMenuOpen(false);
        event.consumed = true;
        return;
    }
    TextField::OnDefaultAction(event);
}
}
