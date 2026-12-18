#pragma once

#include "BaseDef.h"

#include <memory>
#include <mutex>
#include <utility>

namespace NLS::Base
{
/**
 * @brief Holds a shared_ptr that can be read and written from several threads.
 * @tparam TType Pointee type; only the pointer itself is synchronised, not the object.
 * @note libc++ has no std::atomic<std::shared_ptr<T>> specialisation, so the pointer is guarded
 *       by a mutex. Reads and writes happen a few times per frame at most, where the lock is not
 *       measurable. Code that needs a lock-free pointer should use a different design rather than
 *       relying on std::atomic<std::shared_ptr<T>>.
 */
template<typename TType>
class AtomicSharedPtr final
{
public:
    AtomicSharedPtr() = default;

    explicit AtomicSharedPtr(std::shared_ptr<TType> value)
        : m_value(std::move(value))
    {
    }

    AtomicSharedPtr(const AtomicSharedPtr&) = delete;
    AtomicSharedPtr& operator=(const AtomicSharedPtr&) = delete;

    /// @brief Returns the current pointer, keeping the pointee alive for the caller.
    [[nodiscard]] std::shared_ptr<TType> Load() const
    {
        const std::lock_guard lock(m_mutex);
        return m_value;
    }

    /// @brief Replaces the pointer and releases the previous one after the lock is dropped.
    void Store(std::shared_ptr<TType> value)
    {
        std::shared_ptr<TType> previous;
        {
            const std::lock_guard lock(m_mutex);
            previous = std::move(m_value);
            m_value = std::move(value);
        }
    }

    /// @brief Replaces the pointer and returns the previous value.
    [[nodiscard]] std::shared_ptr<TType> Exchange(std::shared_ptr<TType> value)
    {
        const std::lock_guard lock(m_mutex);
        std::shared_ptr<TType> previous = std::move(m_value);
        m_value = std::move(value);
        return previous;
    }

    /**
     * @brief Replaces the pointer when it still equals @p expected.
     * @param expected Value the caller observed; updated to the current value on failure.
     * @param desired Value to install when the comparison succeeds.
     * @return True when the swap happened.
     */
    bool CompareExchange(std::shared_ptr<TType>& expected, std::shared_ptr<TType> desired)
    {
        const std::lock_guard lock(m_mutex);
        if (m_value != expected)
        {
            expected = m_value;
            return false;
        }
        m_value = std::move(desired);
        return true;
    }

    /// @brief True when no pointer is stored.
    [[nodiscard]] bool IsNull() const
    {
        const std::lock_guard lock(m_mutex);
        return m_value == nullptr;
    }

private:
    mutable std::mutex m_mutex;
    std::shared_ptr<TType> m_value;
};
}
