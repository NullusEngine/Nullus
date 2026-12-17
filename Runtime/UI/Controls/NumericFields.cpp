#include "UI/Controls/NumericFields.h"

#include "UI/Controls/NumericExpression.h"
#include "UI/Controls/NumericField.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

namespace NLS::UI
{
namespace
{
    template<class T>
    bool ParseClamped(const std::string_view text, const std::optional<T> minimum,
        const std::optional<T> maximum, T& out)
    {
        T value{};
        std::string error;
        if (!EvaluateExpressionAs(text, value, error))
            return false;
        if constexpr (std::is_floating_point_v<T>)
        {
            if (!std::isfinite(value))
                return false;
        }
        const T low = minimum ? *minimum : (std::numeric_limits<T>::lowest)();
        const T high = maximum ? *maximum : (std::numeric_limits<T>::max)();
        if (low > high)
            return false;
        out = (std::clamp)(value, low, high);
        return true;
    }

    template<class Options>
    TextFieldOptions MakeTextOptions(const Options& options)
    {
        TextFieldOptions textOptions;
        textOptions.commitMode = options.delayed
            ? ETextFieldCommitMode::SingleLine
            : ETextFieldCommitMode::Continuous;
        if (options.mixed)
            textOptions.placeholder = "Mixed";
        textOptions.control = options.control;
        return textOptions;
    }

    template<class Options>
    std::string FormatLeafValue(const Options& options)
    {
        return options.mixed ? std::string{} : NumericField::FormatValue(NumericValue(options.value));
    }

    template<class T, class Options>
    void SyncLeaf(TextField& field, const Options& options)
    {
        field.TextField::Synchronize(FormatLeafValue(options), MakeTextOptions(options));
    }
}

// FloatField

FloatField::FloatField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("float-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<FloatField*>(event.currentTarget))
                self->CommitBuffer();
        });
}

void FloatField::Synchronize(const FloatFieldOptions& options)
{
    m_options = options;
    SyncText();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void FloatField::SetNumericValue(const float value)
{
    FloatFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void FloatField::CommitBuffer()
{
    if (m_syncing)
        return;
    float value = 0.0f;
    if (!ParseClamped(GetEditBuffer(), m_options.minimum, m_options.maximum, value))
        return;
    const bool changed = value != m_options.value;
    m_options.value = value;
    const bool wasMixed = m_options.mixed;
    m_options.mixed = false;
    if ((changed || wasMixed) && OnValueChanged)
        OnValueChanged(value);
}

void FloatField::SyncText()
{
    m_syncing = true;
    SyncLeaf<float>(*this, m_options);
    m_syncing = false;
}

void FloatField::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::FocusLost)
        SyncText();
    TextField::OnDefaultAction(event);
}

// IntegerField

IntegerField::IntegerField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("integer-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<IntegerField*>(event.currentTarget))
                self->CommitBuffer();
        });
}

void IntegerField::Synchronize(const IntegerFieldOptions& options)
{
    m_options = options;
    SyncText();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void IntegerField::SetNumericValue(const int32_t value)
{
    IntegerFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void IntegerField::CommitBuffer()
{
    if (m_syncing)
        return;
    int32_t value = 0;
    if (!ParseClamped(GetEditBuffer(), m_options.minimum, m_options.maximum, value))
        return;
    const bool changed = value != m_options.value;
    m_options.value = value;
    const bool wasMixed = m_options.mixed;
    m_options.mixed = false;
    if ((changed || wasMixed) && OnValueChanged)
        OnValueChanged(value);
}

void IntegerField::SyncText()
{
    m_syncing = true;
    SyncLeaf<int32_t>(*this, m_options);
    m_syncing = false;
}

void IntegerField::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::FocusLost)
        SyncText();
    TextField::OnDefaultAction(event);
}

// DoubleField

DoubleField::DoubleField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("double-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<DoubleField*>(event.currentTarget))
                self->CommitBuffer();
        });
}

void DoubleField::Synchronize(const DoubleFieldOptions& options)
{
    m_options = options;
    SyncText();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void DoubleField::SetNumericValue(const double value)
{
    DoubleFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void DoubleField::CommitBuffer()
{
    if (m_syncing)
        return;
    double value = 0.0;
    if (!ParseClamped(GetEditBuffer(), m_options.minimum, m_options.maximum, value))
        return;
    const bool changed = value != m_options.value;
    m_options.value = value;
    const bool wasMixed = m_options.mixed;
    m_options.mixed = false;
    if ((changed || wasMixed) && OnValueChanged)
        OnValueChanged(value);
}

void DoubleField::SyncText()
{
    m_syncing = true;
    SyncLeaf<double>(*this, m_options);
    m_syncing = false;
}

void DoubleField::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::FocusLost)
        SyncText();
    TextField::OnDefaultAction(event);
}

// LongField

LongField::LongField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("long-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<LongField*>(event.currentTarget))
                self->CommitBuffer();
        });
}

void LongField::Synchronize(const LongFieldOptions& options)
{
    m_options = options;
    SyncText();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void LongField::SetNumericValue(const int64_t value)
{
    LongFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void LongField::CommitBuffer()
{
    if (m_syncing)
        return;
    int64_t value = 0;
    if (!ParseClamped(GetEditBuffer(), m_options.minimum, m_options.maximum, value))
        return;
    const bool changed = value != m_options.value;
    m_options.value = value;
    const bool wasMixed = m_options.mixed;
    m_options.mixed = false;
    if ((changed || wasMixed) && OnValueChanged)
        OnValueChanged(value);
}

void LongField::SyncText()
{
    m_syncing = true;
    SyncLeaf<int64_t>(*this, m_options);
    m_syncing = false;
}

void LongField::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::FocusLost)
        SyncText();
    TextField::OnDefaultAction(event);
}

// UnsignedIntegerField

UnsignedIntegerField::UnsignedIntegerField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("unsigned-integer-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<UnsignedIntegerField*>(event.currentTarget))
                self->CommitBuffer();
        });
}

void UnsignedIntegerField::Synchronize(const UnsignedIntegerFieldOptions& options)
{
    m_options = options;
    SyncText();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void UnsignedIntegerField::SetNumericValue(const uint32_t value)
{
    UnsignedIntegerFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void UnsignedIntegerField::CommitBuffer()
{
    if (m_syncing)
        return;
    uint32_t value = 0;
    if (!ParseClamped(GetEditBuffer(), m_options.minimum, m_options.maximum, value))
        return;
    const bool changed = value != m_options.value;
    m_options.value = value;
    const bool wasMixed = m_options.mixed;
    m_options.mixed = false;
    if ((changed || wasMixed) && OnValueChanged)
        OnValueChanged(value);
}

void UnsignedIntegerField::SyncText()
{
    m_syncing = true;
    SyncLeaf<uint32_t>(*this, m_options);
    m_syncing = false;
}

void UnsignedIntegerField::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::FocusLost)
        SyncText();
    TextField::OnDefaultAction(event);
}

// UnsignedLongField

UnsignedLongField::UnsignedLongField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("unsigned-long-field");
    AddEventListener(UIEventType::ValueChanged,
        [](UIEvent& event)
        {
            if (auto* self = dynamic_cast<UnsignedLongField*>(event.currentTarget))
                self->CommitBuffer();
        });
}

void UnsignedLongField::Synchronize(const UnsignedLongFieldOptions& options)
{
    m_options = options;
    SyncText();
    SetEnabled(!options.control.disabled && !options.control.readOnly);
}

void UnsignedLongField::SetNumericValue(const uint64_t value)
{
    UnsignedLongFieldOptions options = m_options;
    options.value = value;
    options.mixed = false;
    Synchronize(options);
}

void UnsignedLongField::CommitBuffer()
{
    if (m_syncing)
        return;
    uint64_t value = 0;
    if (!ParseClamped(GetEditBuffer(), m_options.minimum, m_options.maximum, value))
        return;
    const bool changed = value != m_options.value;
    m_options.value = value;
    const bool wasMixed = m_options.mixed;
    m_options.mixed = false;
    if ((changed || wasMixed) && OnValueChanged)
        OnValueChanged(value);
}

void UnsignedLongField::SyncText()
{
    m_syncing = true;
    SyncLeaf<uint64_t>(*this, m_options);
    m_syncing = false;
}

void UnsignedLongField::OnDefaultAction(UIEvent& event)
{
    if (event.type == UIEventType::FocusLost)
        SyncText();
    TextField::OnDefaultAction(event);
}
}
