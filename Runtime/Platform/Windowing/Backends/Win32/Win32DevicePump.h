#pragma once
#include "PlatformDef.h"

#include <cstdint>

namespace NLS::Platform
{
// S1: the Win32 replacements for the three Device operations that need no window ownership —
// event pumping, elapsed time, and vsync interval.
//
// Scope note. `Device` owns no windowing-library lifecycle: the native backends own
// creation, cursors, monitor queries and teardown.
// Replacing all of that at once would require a native monitor/cursor backend in the same step.
// What is separable — and what this header covers — are the three calls the frame loop actually
// makes every tick:
//
//   * `PollEvents()`        -> pump the thread message queue
//   * `GetElapsedTime()`    -> a monotonic clock
//   * `SetVsync()`          -> record the interval for the swapchain
//
// These have exact Win32 equivalents with no hidden state, which lets them be implemented and
// verified independently of the Device lifecycle. They are additive: nothing
// calls them yet, so the production path is unchanged until the switch is made deliberately.

// Pump all pending messages for the calling thread.
//
// Returns the number of messages dispatched. Dropping the count would hide a common bug: a pump
// that returns without dispatching looks identical to an idle frame.
//
// This is deliberately narrower than a library poll: that would also advance internal timers, joystick
// state and window callbacks. Callers that need those must drive them separately as well
// until that state has a native owner. The count lets a caller assert the pump is actually
// draining the queue.
NLS_PLATFORM_API uint32_t PumpPendingMessages();

// Monotonic seconds since an arbitrary fixed origin (process start of the timer).
//
// The origin is arbitrary but MONOTONIC, which is all the engine uses it for (delta time). It must
// not be treated as wall-clock since epoch.
NLS_PLATFORM_API double GetMonotonicSeconds();

// Request a vsync interval for the primary swapchain.
//
// `enabled` maps to interval 1 (wait for vblank) and 0 (present immediately). This is stored and
// queried here; applying it requires a swapchain, so the backend consumes
// `GetRequestedSwapInterval()` when it creates or rebuilds one.
//
// Kept separate from the query because a request that cannot be applied yet (no swapchain) must
// still be remembered rather than silently lost.
NLS_PLATFORM_API void RequestVSyncInterval(bool enabled);
NLS_PLATFORM_API uint32_t GetRequestedSwapInterval();

// Blocks until a window message arrives or the timeout expires, then dispatches what arrived.
//
// This is the platform half of event-driven waiting (parity plan stage 6). The reference blocks the player
// loop on GetMessage only while the app is NOT active, and polls with PeekMessage while it is
// (PlatformDependent/WinPlayer/WinMain.cpp:1002-1006), which is why "block when idle" does not
// conflict with producing frames: an active window never blocks at all.
//
// Returns true when a message was received (and was translated and dispatched), false when the
// timeout expired first. A caller that must keep rendering passes a short timeout or simply does
// not call this -- that is the equivalent of a "do not wait for messages" switch.
//
// The timeout is deliberate where The reference uses an INFINITE GetMessage: a frame-driven engine also
// has timers, resize follow-up frames and close requests to service, so an unbounded wait could
// wedge the loop. Passing 0 is equivalent to a single non-blocking pump.
NLS_PLATFORM_API bool WaitForEventOrTimeout(uint32_t timeoutMilliseconds);

// An event-pump tick, for tests and for the backend loop:
//   1. pump messages,
//   2. sample the time.
// Bundled so the ordering cannot be got wrong at the call site: sampling before pumping would
// report the previous frame's time whenever a long message burst is processed.
struct PumpTickResult
{
    uint32_t messagesDispatched = 0u;
    double elapsedSeconds = 0.0;
};

NLS_PLATFORM_API PumpTickResult PumpTick();

} // namespace NLS::Platform
