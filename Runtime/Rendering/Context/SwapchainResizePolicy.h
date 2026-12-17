#pragma once

#include <chrono>

namespace NLS::Render
{
inline constexpr std::chrono::milliseconds GetInteractiveSwapchainResizeDebounce()
{
    // An interactive window-edge drag must reach the swapchain before the next
    // frame is presented. A debounce here leaves DXGI stretching the previous
    // backbuffer for one or more frames, which reads as UI ghosting while the
    // user is still dragging. The minimum interval below still bounds how often
    // an unchanged request is retried.
    return std::chrono::milliseconds(0);
}

inline constexpr std::chrono::milliseconds GetInteractiveSwapchainResizeInterval()
{
    return std::chrono::milliseconds(33);
}

inline bool ShouldApplyPendingSwapchainResize(
    const std::chrono::steady_clock::duration elapsedSinceLastRequest,
    const std::chrono::steady_clock::duration debounce = GetInteractiveSwapchainResizeDebounce())
{
    return elapsedSinceLastRequest >= debounce;
}

inline bool ShouldApplyPendingSwapchainResizeWithThrottle(
    const std::chrono::steady_clock::duration elapsedSinceLastRequest,
    const std::chrono::steady_clock::duration elapsedSinceLastAttempt,
    const std::chrono::steady_clock::duration debounce = GetInteractiveSwapchainResizeDebounce(),
    const std::chrono::steady_clock::duration minimumInterval = GetInteractiveSwapchainResizeInterval())
{
    return elapsedSinceLastRequest >= debounce || elapsedSinceLastAttempt >= minimumInterval;
}
} // namespace NLS::Render
