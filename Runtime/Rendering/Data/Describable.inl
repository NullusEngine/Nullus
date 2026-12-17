#pragma once

#include <Debug/Assertion.h>

#include "Rendering/Data/Describable.h"

namespace NLS::Render
{
template<typename T>
inline void Describable::AddDescriptor(T&& p_descriptor)
{
    using Value = std::decay_t<T>;
    if ((m_primary.has_value() || m_additional) && HasDescriptor<Value>())
    {
        NLS_ASSERT(false, "Descriptor already added");
        return;
    }
    if (!m_primary.has_value())
    {
        m_primary.emplace<Value>(std::forward<T>(p_descriptor));
        return;
    }
    if (!m_additional)
        m_additional.emplace();
    m_additional->try_emplace(typeid(Value), std::in_place_type<Value>, std::forward<T>(p_descriptor));
}

template<typename T>
inline void Describable::RemoveDescriptor()
{
    if (std::any_cast<T>(&m_primary))
    {
        m_primary.reset();
        return;
    }

    if (!m_additional || m_additional->erase(typeid(T)) == 0u)
    {
        NLS_ASSERT(false, "Descriptor doesn't exist.");
        return;
    }
    if (m_additional->empty())
        m_additional.reset();
}

template<typename T>
inline bool Describable::HasDescriptor() const
{
    return TryGetDescriptor<T>() != nullptr;
}

template<typename T>
inline const T& Describable::GetDescriptor() const
{
    const auto* descriptor = TryGetDescriptor<T>();
    NLS_ASSERT(descriptor != nullptr, "Couldn't find a descriptor matching the given type T.");
    return *descriptor;
}

template<typename T>
inline bool Describable::TryGetDescriptor(T& p_outDescriptor) const
{
    const auto* descriptor = TryGetDescriptor<T>();
    if (!descriptor)
        return false;
    p_outDescriptor = *descriptor;
    return true;
}

template<typename T>
inline const T* Describable::TryGetDescriptor() const
{
    const auto* first = std::any_cast<T>(&m_primary);
    if (first != nullptr || !m_additional)
        return first;
    const auto it = m_additional->find(typeid(T));
    return it == m_additional->end() ? nullptr : std::any_cast<T>(&it->second);
}

template<typename T>
inline T* Describable::TryGetDescriptor()
{
    return const_cast<T*>(std::as_const(*this).TryGetDescriptor<T>());
}
} // namespace NLS::Render
