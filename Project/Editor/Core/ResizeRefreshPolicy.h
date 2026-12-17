#pragma once

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <utility>

#include "Rendering/Context/SwapchainResizePolicy.h"

namespace NLS::Editor
{
/** @brief Limits scene target reallocations during continuous panel resizing. */
class SceneViewResizePolicy
{
public:
    using Size = std::pair<uint16_t, uint16_t>;
    using Time = std::chrono::steady_clock::time_point;

    /**
     * @brief Selects the render resolution while the image follows the live panel bounds.
     * @param active Current scene render target size in pixels.
     * @param requested Latest panel content size in pixels.
     * @param now Monotonic frame time.
     * @return The target size to use for this frame.
     */
    Size Resolve(Size active, Size requested, Time now)
    {
        constexpr auto settle = std::chrono::milliseconds(120);
        constexpr auto interval = std::chrono::milliseconds(250);
        const bool changed = requested != m_lastRequest;
        const bool isolated = changed && (m_lastRequest == Size{} || now - m_lastChange >= settle);
        if (changed)
        {
            m_lastRequest = requested;
            m_lastChange = now;
        }

        if (active == requested)
            return active;

        // Bound stretching on sudden layout changes, including maximize and restore.
        const auto largeChange = [](int current, int next)
        { return next == 0 || std::abs(next - current) > current / 8; };
        if (isolated || largeChange(active.first, requested.first) || largeChange(active.second, requested.second) || Render::ShouldApplyPendingSwapchainResizeWithThrottle(now - m_lastChange, now - m_lastApply, settle, interval))
        {
            m_lastApply = now;
            return requested;
        }
        return active;
    }

private:
    Size m_lastRequest{};
    Time m_lastChange{};
    Time m_lastApply{};
};

inline bool ShouldRefreshNativeResizeFrame(
    bool sizeChanged,
    std::chrono::steady_clock::duration elapsedSinceLastFrame)
{
    return sizeChanged || elapsedSinceLastFrame >= std::chrono::milliseconds(16);
}

inline bool ShouldTickResizeImmediately(
    bool nativeResizeInProgress,
    bool isTicking,
    bool isPollingEvents,
    bool isResizeTicking)
{
    // Re-entering the resize tick from inside the resize tick is the one case that would corrupt
    // state rather than merely waste a frame, so it wins over everything else.
    if (isResizeTicking)
        return false;

    // A resize refresh may never run inside a frame that is already ticking. Presenting from inside
    // a Present is the failure this rule exists to prevent, and "polling events" does not make the
    // outer frame disappear: the Win32 event pump runs inside TickFrame (PreUpdate ->
    // Device::PollEvents -> PumpPendingMessages), so a WM_SIZE dispatched there arrives with
    // isTicking already true. The old form of this line returned true for exactly that combination
    // -- `nativeResizeInProgress && (!isTicking || isPollingEvents)` -- which nested a Present inside
    // a Present whenever a resize message was drained during the poll that TickFrame performs.
    //
    // Everything else still splits the old way: refresh now when no frame is running, defer to the
    // host loop when one is.
    //
    // isPollingEvents stays in the signature because the decision it used to make is now made by
    // isTicking alone, and callers already pass it; removing it would be churn across the call site
    // and the tests that pin this table. It is deliberately unused.
    (void)isPollingEvents;
    return nativeResizeInProgress && !isTicking;
}

inline bool ShouldRunResizeFollowUpFrame(
    bool platformResizeTriggered,
    bool resizeCursorActive,
    bool primaryMouseDown,
    bool nativeResizeInProgress = false)
{
    if (nativeResizeInProgress)
        return false;
    return platformResizeTriggered || (resizeCursorActive && primaryMouseDown);
}
} // namespace NLS::Editor
