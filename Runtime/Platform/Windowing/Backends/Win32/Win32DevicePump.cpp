#include "Win32DevicePump.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <atomic>

namespace NLS::Platform
{
namespace
{
// Cached requested interval. Atomic because the render thread may read it while the main thread
// requests a change; the value is a single word so no lock is needed.
std::atomic<uint32_t> g_requestedSwapInterval{ 1u };
}

uint32_t PumpPendingMessages()
{
    uint32_t dispatched = 0u;
    MSG message{};
    // PM_REMOVE drains a bounded snapshot: messages posted while we iterate are handled next tick,
    // which is what keeps a fast message producer from starving the frame loop.
    while (PeekMessageW(&message, nullptr, 0u, 0u, PM_REMOVE))
    {
        // WM_QUIT arriving mid-frame must not be swallowed: the window procedure chain sees it,
        // and the caller polls ShouldClose separately. Translate/Dispatch deliver the rest.
        TranslateMessage(&message);
        DispatchMessageW(&message);
        ++dispatched;
    }
    return dispatched;
}

double GetMonotonicSeconds()
{
    // QueryPerformanceCounter is the only monotonic high-resolution source on Windows and does
    // not depend on the wall clock being adjusted.
    LARGE_INTEGER frequency{};
    LARGE_INTEGER counter{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    if (frequency.QuadPart == 0)
        return 0.0;
    return static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart);
}

void RequestVSyncInterval(const bool enabled)
{
    // 1 == wait for vblank, 0 == present immediately. These are the same values the Vulkan and
    // DXGI present modes expect, so the backend can pass the number through.
    g_requestedSwapInterval.store(enabled ? 1u : 0u);
}

uint32_t GetRequestedSwapInterval()
{
    return g_requestedSwapInterval.load();
}

bool WaitForEventOrTimeout(const uint32_t timeoutMilliseconds)
{
    // Nothing queued: block for a message (or the timeout) before touching the queue again.
    //
    // WaitMessage rather than GetMessage so this can be called from a loop that still needs to
    // service its own work on timeout: GetMessage only returns for a message, which is exactly the
    // INFINITE behaviour a frame loop cannot afford. WaitMessage returns FALSE when the wait is
    // interrupted (WM_QUIT posted), which is also worth reporting rather than blocking on.
    bool received = false;
    // lpMsg has to be a real MSG: PeekMessage's FIRST parameter is MSG*, and the HWND is the
    // SECOND. Passing nullptr there is not a documented call, and it made this pre-check always
    // behave as though nothing were queued -- which let an already-queued message survive the wait.
    MSG peek{};
    if (PeekMessageW(&peek, nullptr, 0u, 0u, PM_NOREMOVE) == FALSE)
    {
        if (timeoutMilliseconds == 0u)
            return false;

        // MsgWaitForMultipleObjects with zero handles is the documented way to wait for input
        // with a timeout: it returns when a message is queued or the deadline passes.
        const DWORD status = MsgWaitForMultipleObjects(0u, nullptr, FALSE, timeoutMilliseconds,
            QS_ALLINPUT);
        if (status != WAIT_OBJECT_0)
            return false;
        received = true;
    }

    // Dispatch whatever is queued now, including the message the wait just reported: a caller that
    // returns "an event arrived" but leaves it in the queue would have to pump anyway, and the
    // two-step split is how a wake-up gets lost between the check and the drain.
    if (PumpPendingMessages() != 0u)
        received = true;
    return received;
}

PumpTickResult PumpTick()
{
    PumpTickResult result;
    // Order matters: drain the queue first, then sample the clock. Sampling first would report the
    // previous frame's time whenever a burst of messages is processed.
    result.messagesDispatched = PumpPendingMessages();
    result.elapsedSeconds = GetMonotonicSeconds();
    return result;
}

} // namespace NLS::Platform

