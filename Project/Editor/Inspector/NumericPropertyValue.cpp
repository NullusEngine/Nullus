#include "Inspector/NumericPropertyValue.h"
#include <UI/Controls/NumericExpression.h>
#include <Math/ExternalReflection.h>
#include <Math/Quaternion.h>
#include <Math/Vector2.h>
#include <Math/Vector3.h>
#include <Math/Vector4.h>
#include <Math/Vector2Int.h>
#include <Math/Vector3Int.h>
#include <cmath>
#include <limits>
#include <type_traits>

namespace NLS::Editor
{
using NLS::UI::NumericValue;
using NLS::UI::NumericFieldOptions;

namespace
{
template<class T>
        T Endpoint(float number)
        {
            if (static_cast<long double>(number) >= (std::numeric_limits<T>::max)())
                return (std::numeric_limits<T>::max)();
            if (static_cast<long double>(number) <= (std::numeric_limits<T>::lowest)())
                return (std::numeric_limits<T>::lowest)();
            return static_cast<T>(number);
        }
}
    namespace
    {
        template<class T>
        NumericVectorValue Components(const T& value)
        {
            NumericVectorValue result;
            result.values[0] = value.x;
            result.values[1] = value.y;
            result.count = 2u;
            if constexpr (requires { value.z; })
            {
                result.values[2] = value.z;
                result.count = 3u;
            }
            if constexpr (requires { value.w; })
            {
                result.values[3] = value.w;
                result.count = 4u;
            }
            return result;
        }

        template<class T>
        std::optional<T> Replace(T value, const NumericVectorValue& replacement, uint64_t mask)
        {
            using Number = decltype(value.x);
            const size_t count = Components(value).count;
            if (replacement.count != count || (mask >> count) != 0u)
                return std::nullopt;
            const auto assign = [&](Number& component, size_t index)
            {
                if ((mask & (1ull << index)) == 0u) return true;
                const auto* number = std::get_if<Number>(&replacement.values[index]);
                if (!number) return false;
                component = *number;
                return true;
            };
            if (!assign(value.x, 0u) || !assign(value.y, 1u)) return std::nullopt;
            if constexpr (requires { value.z; }) if (!assign(value.z, 2u)) return std::nullopt;
            if constexpr (requires { value.w; }) if (!assign(value.w, 3u)) return std::nullopt;
            return value;
        }
    }


bool NumericPropertyValue::SupportsNumeric(InspectorPropertyKind kind)
    {
        switch (kind)
        {
        case InspectorPropertyKind::SignedInteger8:
        case InspectorPropertyKind::UnsignedInteger8:
        case InspectorPropertyKind::SignedInteger16:
        case InspectorPropertyKind::UnsignedInteger16:
        case InspectorPropertyKind::SignedInteger32:
        case InspectorPropertyKind::UnsignedInteger32:
        case InspectorPropertyKind::SignedInteger64:
        case InspectorPropertyKind::UnsignedInteger64:
        case InspectorPropertyKind::Float:
        case InspectorPropertyKind::Double:
            return true;
        default:
            return false;
        }
    }

std::optional<NumericValue> NumericPropertyValue::ReadNumeric(const meta::Variant& value)
    {
        if (!value.IsValid() || value.IsArray())
            return std::nullopt;
#define NLS_READ_NATIVE_NUMBER(T) if (value.GetType() == NLS_TYPEOF(T)) return NumericValue{value.GetValue<T>()}
        NLS_READ_NATIVE_NUMBER(int8_t);
        NLS_READ_NATIVE_NUMBER(uint8_t);
        NLS_READ_NATIVE_NUMBER(int16_t);
        NLS_READ_NATIVE_NUMBER(uint16_t);
        NLS_READ_NATIVE_NUMBER(int32_t);
        NLS_READ_NATIVE_NUMBER(uint32_t);
        NLS_READ_NATIVE_NUMBER(int64_t);
        NLS_READ_NATIVE_NUMBER(uint64_t);
        NLS_READ_NATIVE_NUMBER(float);
        NLS_READ_NATIVE_NUMBER(double);
#undef NLS_READ_NATIVE_NUMBER
        return std::nullopt;
    }

meta::Variant NumericPropertyValue::WriteNumeric(const NumericValue& value)
    {
        return std::visit([](auto number) { return meta::Variant(number); }, value);
    }

bool NumericPropertyValue::NumericOptions(const PropertyNode& property, const NumericValue& value,
        NumericFieldOptions& options, std::string& error)
    {
        return std::visit([&]<class T>(T)
        {
            T low = (std::numeric_limits<T>::lowest)();
            T high = (std::numeric_limits<T>::max)();
            const auto minimum = property.metadata.rangeMin ? property.metadata.rangeMin : property.metadata.min;
            const auto maximum = property.metadata.rangeMax ? property.metadata.rangeMax : property.metadata.max;
            if ((minimum && !std::isfinite(*minimum)) || (maximum && !std::isfinite(*maximum)))
            {
                error = "Numeric limits must be finite";
                return false;
            }
            if (minimum) low = Endpoint<T>(*minimum);
            if (maximum) high = Endpoint<T>(*maximum);
            if (property.metadata.numericMinimum &&
                !NLS::UI::EvaluateExpressionAs(*property.metadata.numericMinimum, low, error))
                return false;
            if (property.metadata.numericMaximum &&
                !NLS::UI::EvaluateExpressionAs(*property.metadata.numericMaximum, high, error))
                return false;
            options.minimum = low;
            options.maximum = high;
            options.speed = property.metadata.step ? static_cast<double>(*property.metadata.step)
                : (std::is_integral_v<T> ? 1.0 : 0.01);
            if (low > high || !std::isfinite(options.speed) || options.speed <= 0.0)
            {
                error = "Invalid numeric limits or drag step";
                return false;
            }
            return true;
        }, value);
    }

bool NumericPropertyValue::SupportsVector(InspectorPropertyKind kind)
    {
        return kind == InspectorPropertyKind::Vector2 || kind == InspectorPropertyKind::Vector3 ||
            kind == InspectorPropertyKind::Vector4 || kind == InspectorPropertyKind::Vector2Int ||
            kind == InspectorPropertyKind::Vector3Int || kind == InspectorPropertyKind::Quaternion;
    }

std::optional<NumericVectorValue> NumericPropertyValue::ReadVector(const meta::Variant& value)
    {
        if (!value.IsValid() || value.IsArray()) return std::nullopt;
#define NLS_READ_VECTOR(T) if (value.GetType() == NLS_TYPEOF(T)) return Components(value.GetValue<T>())
        NLS_READ_VECTOR(Maths::Vector2);
        NLS_READ_VECTOR(Maths::Vector3);
        NLS_READ_VECTOR(Maths::Vector4);
        NLS_READ_VECTOR(Maths::Vector2Int);
        NLS_READ_VECTOR(Maths::Vector3Int);
#undef NLS_READ_VECTOR
        if (value.GetType() == NLS_TYPEOF(Maths::Quaternion))
            return Components(Maths::Quaternion::EulerAngles(value.GetValue<Maths::Quaternion>()));
        return std::nullopt;
    }

std::optional<meta::Variant> NumericPropertyValue::WriteVector(const meta::Variant& original,
        const NumericVectorValue& value, uint64_t components)
    {
        if (!original.IsValid() || original.IsArray() || components == 0u) return std::nullopt;
#define NLS_WRITE_VECTOR(T) \
        if (original.GetType() == NLS_TYPEOF(T)) { \
            const auto changed = Replace(original.GetValue<T>(), value, components); \
            return changed ? std::optional<meta::Variant>{meta::Variant(*changed)} : std::nullopt; }
        NLS_WRITE_VECTOR(Maths::Vector2);
        NLS_WRITE_VECTOR(Maths::Vector3);
        NLS_WRITE_VECTOR(Maths::Vector4);
        NLS_WRITE_VECTOR(Maths::Vector2Int);
        NLS_WRITE_VECTOR(Maths::Vector3Int);
#undef NLS_WRITE_VECTOR
        if (original.GetType() == NLS_TYPEOF(Maths::Quaternion))
        {
            const auto angles = Replace(Maths::Quaternion::EulerAngles(original.GetValue<Maths::Quaternion>()),
                value, components);
            if (angles) return meta::Variant(Maths::Quaternion(*angles));
        }
        return std::nullopt;
    }

uint64_t NumericPropertyValue::MixedVectorComponents(const meta::Variant& primary,
        std::span<const meta::Variant> targets)
    {
        const auto baseline = ReadVector(primary);
        if (!baseline) return 0u;
        uint64_t mask = 0u;
        for (const auto& target : targets)
        {
            const auto value = ReadVector(target);
            if (!value || target.GetType() != primary.GetType() || value->count != baseline->count)
                return (1ull << baseline->count) - 1u;
            for (size_t index = 0u; index < baseline->count; ++index)
            {
                const bool different = primary.GetType() == NLS_TYPEOF(Maths::Quaternion)
                    ? std::fabs(std::remainder(std::get<float>(value->values[index]) -
                        std::get<float>(baseline->values[index]), 360.0f)) > 0.001f
                    : value->values[index] != baseline->values[index];
                if (different) mask |= 1ull << index;
            }
        }
        return mask;
    }
}
