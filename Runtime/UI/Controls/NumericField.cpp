#include "UI/Controls/NumericField.h"

#include "Common/ParseFloatingPoint.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>

namespace NLS::UI
{
    namespace
    {
        template<class T>
        bool Finite(T value)
        {
            if constexpr (std::is_floating_point_v<T>)
                return std::isfinite(value);
            return true;
        }

        // Map signed values to an ordered unsigned interval. Distance to an endpoint
        // can then be computed without signed overflow, even across INT64_MIN/0.
        template<class T>
        uint64_t Ordered(T value)
        {
            using U = std::make_unsigned_t<T>;
            const auto bits = static_cast<U>(value);
            if constexpr (std::is_signed_v<T>)
                return static_cast<U>(bits ^ (U(1) << std::numeric_limits<T>::digits));
            else
                return bits;
        }

        template<class T>
        T FromOrdered(uint64_t value)
        {
            using U = std::make_unsigned_t<T>;
            auto bits = static_cast<U>(value);
            if constexpr (std::is_signed_v<T>)
            {
                bits = static_cast<U>(bits ^ (U(1) << std::numeric_limits<T>::digits));
                return std::bit_cast<T>(bits);
            }
            else
                return bits;
        }

        template<class T>
        T AdvanceInteger(T value, T low, T high, double delta)
        {
            const auto magnitude = std::fabs(delta) >= std::ldexp(1.0, 64)
                ? (std::numeric_limits<uint64_t>::max)()
                : static_cast<uint64_t>(std::fabs(delta));
            const auto position = Ordered(value);
            return FromOrdered<T>(delta >= 0.0
                ? position + (std::min)(magnitude, Ordered(high) - position)
                : position - (std::min)(magnitude, position - Ordered(low)));
        }
    }

    bool NumericField::Synchronize(NumericValue value, NumericFieldOptions options, bool mixed)
    {
        if (!std::isfinite(options.speed) || options.speed <= 0.0 ||
            (options.minimum && options.minimum->index() != value.index()) ||
            (options.maximum && options.maximum->index() != value.index()))
        {
            m_error = "Invalid numeric options";
            return false;
        }
        const bool valid = std::visit([&]<class T>(T number)
        {
            const T low = options.minimum ? std::get<T>(*options.minimum) : (std::numeric_limits<T>::lowest)();
            const T high = options.maximum ? std::get<T>(*options.maximum) : (std::numeric_limits<T>::max)();
            return Finite(number) && Finite(low) && Finite(high) && low <= high;
        }, value);
        if (!valid || (IsActive() && value.index() != m_value.index()))
        {
            m_error = "Invalid numeric value or range";
            return false;
        }
        m_options = std::move(options);
        if (!IsActive())
        {
            m_value = std::move(value);
            m_mixed = mixed;
            m_error.clear();
        }
        return true;
    }

    void NumericField::Begin(Mode mode)
    {
        if (IsActive())
            return;
        m_initial = m_value;
        m_initialMixed = m_mixed;
        m_remainder = 0.0;
        m_changed = false;
        m_error.clear();
        m_mode = mode;
    }

    void NumericField::BeginDrag() { Begin(Mode::Drag); }
    void NumericField::BeginTextEdit() { Begin(Mode::Text); }

    NumericFieldEdit NumericField::Result(bool changed, bool completed, bool canceled) const
    {
        return {m_value, changed, completed, canceled, IsActive()};
    }

    NumericFieldEdit NumericField::Drag(double pixels, bool fine, bool fast)
    {
        if (!IsDragging() || !std::isfinite(pixels) || pixels == 0.0)
            return Result();
        const double scale = (fine ? 0.1 : 1.0) * (fast ? 10.0 : 1.0);
        m_remainder += pixels * m_options.speed * scale;
        if (std::isnan(m_remainder))
            m_remainder = 0.0;
        const auto next = std::visit([&]<class T>(T number) -> NumericValue
        {
            const T low = m_options.minimum ? std::get<T>(*m_options.minimum) : (std::numeric_limits<T>::lowest)();
            const T high = m_options.maximum ? std::get<T>(*m_options.maximum) : (std::numeric_limits<T>::max)();
            const T baseline = std::clamp(number, low, high);
            if constexpr (std::is_integral_v<T>)
            {
                const double nearest = std::round(m_remainder);
                const double tolerance = 4.0 * std::numeric_limits<double>::epsilon() *
                    (std::max)(1.0, std::fabs(m_remainder));
                const double whole = std::fabs(nearest - m_remainder) <= tolerance
                    ? nearest : std::trunc(m_remainder);
                const T result = AdvanceInteger(baseline, low, high, whole);
                m_remainder = std::isfinite(whole) ? m_remainder - whole : 0.0;
                if ((result == low && m_remainder < 0.0) || (result == high && m_remainder > 0.0))
                    m_remainder = 0.0;
                return result;
            }
            else
            {
                const double candidate = static_cast<double>(baseline) + m_remainder;
                const double bounded = std::clamp(candidate, static_cast<double>(low), static_cast<double>(high));
                const T result = static_cast<T>(bounded);
                // Preserve movement smaller than one representable step, but discard
                // travel beyond a limit so reversing direction responds immediately.
                m_remainder = bounded != candidate ? 0.0
                    : m_remainder - (static_cast<double>(result) - static_cast<double>(baseline));
                return result;
            }
        }, m_value);
        const bool changed = next != m_value;
        if (changed)
        {
            m_value = next;
            m_mixed = false;
            m_changed = true;
        }
        return Result(changed);
    }

    NumericFieldEdit NumericField::EndDrag()
    {
        if (!IsDragging())
            return Result();
        m_mode = Mode::Idle;
        return Result(false, m_changed);
    }

    NumericFieldEdit NumericField::CommitText(std::string_view text)
    {
        if (!IsTextEditing())
            return Result();
        const auto first = text.find_first_not_of(" \t\r\n");
        const auto last = text.find_last_not_of(" \t\r\n");
        text = first == std::string_view::npos ? std::string_view{} : text.substr(first, last - first + 1u);
        if (!text.empty() && text.front() == '+')
            text.remove_prefix(1u);
        NumericValue parsed = m_value;
        const bool valid = !text.empty() && std::visit([&]<class T>(T) -> bool
        {
            T number {};
            if constexpr (std::is_floating_point_v<T>)
            {
                // std::from_chars has no floating-point overload in libc++.
                if (!NLS::Base::ParseFloatingPoint(text, number) || !Finite(number))
                    return false;
            }
            else
            {
                const auto result = std::from_chars(text.data(), text.data() + text.size(), number);
                if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || !Finite(number))
                    return false;
            }
            const T low = m_options.minimum ? std::get<T>(*m_options.minimum) : (std::numeric_limits<T>::lowest)();
            const T high = m_options.maximum ? std::get<T>(*m_options.maximum) : (std::numeric_limits<T>::max)();
            parsed = std::clamp(number, low, high);
            return true;
        }, m_value);
        if (!valid)
        {
            m_error = "Enter a finite number within the property's numeric type";
            return Result();
        }
        const bool changed = parsed != m_initial || m_initialMixed;
        m_value = std::move(parsed);
        m_mixed = false;
        m_error.clear();
        m_mode = Mode::Idle;
        return Result(changed, changed);
    }

    NumericFieldEdit NumericField::Cancel()
    {
        if (!IsActive())
            return Result();
        m_value = m_initial;
        m_mixed = m_initialMixed;
        m_mode = Mode::Idle;
        m_remainder = 0.0;
        m_error.clear();
        return Result(false, false, true);
    }

    std::string NumericField::FormatValue() const
    {
        return FormatValue(m_value);
    }

    std::string NumericField::FormatValue(const NumericValue& value)
    {
        const auto format = [](auto number) -> std::string
        {
            if constexpr (std::is_floating_point_v<decltype(number)>)
                return NLS::Base::FormatFloatingPoint(number);
            else
                return std::to_string(number);
        };
        return std::visit(format, value);
    }
}
