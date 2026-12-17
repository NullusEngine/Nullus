#pragma once

#include "UI/UIDef.h"

#include <optional>
#include <utility>

namespace NLS::UI
{
    // A style property that distinguishes "unset" from an explicit value. Inheritance is a separate flag because a
    // child may explicitly ask for the parent's value rather than omitting the property.
    template <typename T>
    class StyleValue final
    {
    public:
        StyleValue() = default;
        explicit StyleValue(T value) : m_value(std::move(value)), m_set(true) {}
        explicit StyleValue(bool inherited) : m_inherited(inherited) {}

        [[nodiscard]] bool IsSet() const { return m_set; }
        [[nodiscard]] bool IsInherited() const { return m_inherited; }
        [[nodiscard]] const T& Get() const { return m_value; }
        [[nodiscard]] T& Get() { return m_value; }

        void Set(T value)
        {
            m_value = std::move(value);
            m_set = true;
            m_inherited = false;
        }

        void SetInherited()
        {
            m_set = false;
            m_inherited = true;
            m_value = T{};
        }

        void Unset()
        {
            m_set = false;
            m_inherited = false;
            m_value = T{};
        }

        friend bool operator==(const StyleValue&, const StyleValue&) = default;

    private:
        T m_value{};
        bool m_set = false;
        bool m_inherited = false;
    };
}
