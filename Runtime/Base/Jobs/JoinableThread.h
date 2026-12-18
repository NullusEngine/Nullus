#pragma once

#include "BaseDef.h"

#include <thread>
#include <utility>
#include <vector>

namespace NLS::Base
{
/**
 * @brief A std::thread that joins on destruction.
 * @note std::jthread carries the same guarantee, but libc++ only ships it from LLVM 19, so the
 *       macOS toolchain cannot compile it. This wrapper keeps the join-at-scope-exit contract.
 */
class JoinableThread final
{
public:
    JoinableThread() = default;
    ~JoinableThread() { Join(); }

    JoinableThread(const JoinableThread&) = delete;
    JoinableThread& operator=(const JoinableThread&) = delete;

    /**
     * @brief Starts a new thread, joining the previous one first.
     * @param callable Work the thread runs.
     */
    template<typename Callable>
    void Start(Callable&& callable)
    {
        Join();
        m_thread = std::thread(std::forward<Callable>(callable));
    }

    /// @brief Waits for the thread to finish; safe to call more than once.
    void Join()
    {
        if (m_thread.joinable())
            m_thread.join();
    }

private:
    std::thread m_thread;
};

/**
 * @brief Runs work on several threads and joins them when the object leaves scope.
 * @note Same libc++ limitation as JoinableThread; this is the vector form.
 */
class JoinableThreadGroup final
{
public:
    JoinableThreadGroup() = default;
    ~JoinableThreadGroup() { JoinAll(); }

    JoinableThreadGroup(const JoinableThreadGroup&) = delete;
    JoinableThreadGroup& operator=(const JoinableThreadGroup&) = delete;

    /**
     * @brief Starts one more thread in the group.
     * @param callable Work the thread runs.
     */
    template<typename Callable>
    void Start(Callable&& callable)
    {
        m_threads.emplace_back(std::forward<Callable>(callable));
    }

    /// @brief Joins every thread in the group; safe to call more than once.
    void JoinAll()
    {
        for (auto& thread : m_threads)
        {
            if (thread.joinable())
                thread.join();
        }
        m_threads.clear();
    }

    /// @brief Joins and forgets every thread, leaving the group empty.
    void clear() { JoinAll(); }

    /// @brief True when the group holds no threads.
    [[nodiscard]] bool empty() const { return m_threads.empty(); }

    /// @brief Number of threads started so far.
    [[nodiscard]] size_t Size() const { return m_threads.size(); }

private:
    std::vector<std::thread> m_threads;
};
}
