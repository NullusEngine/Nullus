#include "Rendering/Context/FrameLatencyController.h"

#include <algorithm>
#include <utility>

#include <Debug/Logger.h>

#include "Profiling/Profiler.h"
#include "Rendering/Context/RenderingThreadSystem.h"

namespace NLS::Render
{
    FrameLatencyController::FrameLatencyController(const uint32_t maxFramesInFlight)
        : m_maxFramesInFlight((std::max)(1u, maxFramesInFlight))
    {
    }

    bool FrameLatencyController::BeginFrame(const std::chrono::nanoseconds maxWait)
    {
        return ReserveFrame(maxWait).has_value();
    }

    uint32_t FrameLatencyController::RefreshCompletedFramesLocked()
    {
        uint32_t completed = 0u;
        while (!m_openFrames.empty())
        {
            const auto& fence = m_openFrames.front().fence;
            if (!fence.has_value() || !fence->IsFenced())
                break;
            const bool succeeded = fence->Succeeded();
            const auto diagnostic = succeeded ? std::string {} : fence->GetDiagnostic();
            m_openFrames.pop_front();
            ++m_retiredFrameCount;
            ++completed;
            if (!succeeded)
            {
                m_failureDiagnostic = diagnostic.empty() ? "Frame latency fence failed" : diagnostic;
                m_stopped = true;
                NotifyFenceProgress();
                break;
            }
        }
        return completed;
    }

    std::optional<uint64_t> FrameLatencyController::ReserveFrame(
        const std::chrono::nanoseconds maxWait, const uint32_t reservedFrameCount)
    {
        std::unique_lock lock(m_mutex);
        (void)RefreshCompletedFramesLocked();
        if (m_stopped)
            return std::nullopt;

        // Consumers using the reserved budget must not reduce producer capacity twice.
        const auto hasCapacity = [this, reservedFrameCount]
        {
            if (m_openFrames.size() >= m_maxFramesInFlight)
                return false;
            if (reservedFrameCount == 0u)
                return true;
            const auto producerCount = std::count_if(m_openFrames.begin(), m_openFrames.end(),
                [](const auto& frame) { return !frame.usesReservedCapacity; });
            return static_cast<uint32_t>(producerCount) <
                m_maxFramesInFlight - (std::min)(reservedFrameCount, m_maxFramesInFlight);
        };
        if (!hasCapacity())
        {
            ++m_stalledFrameCount;
            if (maxWait <= std::chrono::nanoseconds::zero())
            {
                ++m_stallTimeoutCount;
                return std::nullopt;
            }
            const auto stallStart = std::chrono::steady_clock::now();
            const auto deadline = maxWait == std::chrono::nanoseconds::max()
                ? std::chrono::steady_clock::time_point::max() : stallStart + maxWait;
            auto nextReport = stallStart + std::chrono::seconds(2);
            bool timedOut = false;
            while (!m_stopped && !hasCapacity())
            {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline)
                {
                    timedOut = true;
                    break;
                }
                if (now >= nextReport)
                {
                    nextReport = now + std::chrono::seconds(5);
                    NLS_LOG_WARNING("FrameLatencyController: waiting for command fence; openFrames=" +
                        std::to_string(m_openFrames.size()) + " maxFramesInFlight=" +
                        std::to_string(m_maxFramesInFlight));
                }
                uint64_t progressGeneration;
                {
                    std::lock_guard progressLock(m_progress->mutex);
                    progressGeneration = m_progress->generation;
                }
                lock.unlock();
                (void)RenderingThreadSystem::PumpGameThreadTasks();
                lock.lock();
                (void)RefreshCompletedFramesLocked();
                if (!m_stopped && !hasCapacity())
                {
                    const char* waitReason = "FrameAdmission::WaitUnarmedReservation";
                    if (!m_openFrames.empty() && m_openFrames.front().fence.has_value())
                    {
                        const auto target = m_openFrames.front().fence->GetTargetSubmitSequence();
                        const auto* source = RenderCommandDispatcher::GetSequenceSource();
                        waitReason = source != nullptr && source->GetSubmitSequence() < target
                            ? "FrameAdmission::WaitSubmitSequence" : "FrameAdmission::WaitRenderMarker";
                    }
                    lock.unlock();
#if defined(NLS_ENABLE_TEST_HOOKS)
                    if (m_beforeProgressWait) m_beforeProgressWait();
                    const auto slice = m_progressWaitSlice;
#else
                    const auto slice = std::chrono::milliseconds(1);
#endif
                    {
                        NLS_PROFILE_NAMED_SCOPE("FrameAdmission::WaitForFenceProgress");
                        NLS_PROFILE_NAMED_SCOPE(waitReason);
                        std::unique_lock progressLock(m_progress->mutex);
                        // Preserve notifications arriving after the last fence
                        // check and before wait registration. Timed pumping is a
                        // fallback for game-thread tasks and standalone fences.
                        m_progress->condition.wait_until(progressLock,
                            (std::min)(deadline, std::chrono::steady_clock::now() + slice),
                            [&] { return m_progress->generation != progressGeneration; });
                    }
                    lock.lock();
                }
            }
            m_totalStallTimeNanoseconds += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - stallStart).count());
            if (timedOut)
            {
                ++m_stallTimeoutCount;
                return std::nullopt;
            }
            if (m_stopped)
                return std::nullopt;
        }
        const uint64_t id = m_nextFrameId++;
        m_openFrames.push_back({ id, std::nullopt, reservedFrameCount == 0u });
        ++m_openedFrameCount;
        return id;
    }

    void FrameLatencyController::NotifyFenceProgress()
    {
        m_progress->Notify();
    }

    bool FrameLatencyController::ArmFrameFence(const uint64_t frameId, RenderCommandFence fence)
    {
        if (!fence.IsValid())
            return false;
        std::lock_guard lock(m_mutex);
        const auto frame = std::find_if(m_openFrames.begin(), m_openFrames.end(),
            [frameId](const auto& candidate) { return candidate.id == frameId; });
        if (frame == m_openFrames.end() || frame->fence.has_value())
            return false;
        frame->fence = std::move(fence);

        {
            const std::weak_ptr<FenceProgressState> progress = m_progress;
            frame->fence->NotifyOnRenderCompletion([progress]
            {
                if (const auto state = progress.lock())
                {
                    NLS_PROFILE_NAMED_SCOPE("FrameAdmission::RenderMarkerReady");
                    state->Notify();
                }
            });
        }
        NotifyFenceProgress();
        return true;
    }

    bool FrameLatencyController::CancelFrame(const uint64_t frameId)
    {
        {
            std::lock_guard lock(m_mutex);
            const auto frame = std::find_if(m_openFrames.begin(), m_openFrames.end(),
                [frameId](const auto& candidate) { return candidate.id == frameId; });
            if (frame == m_openFrames.end())
                return false;
            m_openFrames.erase(frame);
            ++m_retiredFrameCount;
        }
        NotifyFenceProgress();
        return true;
    }

    uint32_t FrameLatencyController::PollCompletedFrames()
    {
        NLS_PROFILE_NAMED_SCOPE("FrameLatencyController::PollCompletedFrames");
        std::lock_guard lock(m_mutex);
        const uint32_t completed = RefreshCompletedFramesLocked();
        if (completed != 0u)
            NotifyFenceProgress();
        return completed;
    }

    std::string FrameLatencyController::GetFailureDiagnostic() const
    {
        std::lock_guard lock(m_mutex);
        return m_failureDiagnostic;
    }

#if defined(NLS_ENABLE_TEST_HOOKS)
    bool FrameLatencyController::CompleteOldestFrame()
    {
        {
            std::lock_guard lock(m_mutex);
            if (m_openFrames.empty())
                return false;
            m_openFrames.pop_front();
            ++m_retiredFrameCount;
        }
        NotifyFenceProgress();
        return true;
    }

    uint32_t FrameLatencyController::ReconcileInFlight(const uint32_t observedInFlight)
    {
        uint32_t droppedCount = 0u;
        {
            std::lock_guard lock(m_mutex);
            while (m_openFrames.size() > observedInFlight)
            {
                m_openFrames.pop_front();
                ++m_retiredFrameCount;
                ++droppedCount;
            }
        }
        if (droppedCount != 0u)
            NotifyFenceProgress();
        return droppedCount;
    }
#endif

    void FrameLatencyController::Stop()
    {
        {
            std::lock_guard lock(m_mutex);
            m_stopped = true;
        }
        NotifyFenceProgress();
    }

    void FrameLatencyController::Reset()
    {
        {
            std::lock_guard lock(m_mutex);
            m_retiredFrameCount += m_openFrames.size();
            m_openFrames.clear();
            m_stopped = false;
            m_failureDiagnostic.clear();
        }
        NotifyFenceProgress();
    }

    void FrameLatencyController::SetMaxFramesInFlight(const uint32_t maxFramesInFlight)
    {
        {
            std::lock_guard lock(m_mutex);
            m_maxFramesInFlight = (std::max)(1u, maxFramesInFlight);
        }
        NotifyFenceProgress();
    }

    uint32_t FrameLatencyController::GetMaxFramesInFlight() const
    {
        std::lock_guard lock(m_mutex);
        return m_maxFramesInFlight;
    }

    uint32_t FrameLatencyController::GetInFlightFrameCount() const
    {
        std::lock_guard lock(m_mutex);
        return static_cast<uint32_t>(m_openFrames.size());
    }

    uint64_t FrameLatencyController::GetOpenedFrameCount() const
    {
        std::lock_guard lock(m_mutex);
        return m_openedFrameCount;
    }

    uint64_t FrameLatencyController::GetRetiredFrameCount() const
    {
        std::lock_guard lock(m_mutex);
        return m_retiredFrameCount;
    }

    uint64_t FrameLatencyController::GetStalledFrameCount() const
    {
        std::lock_guard lock(m_mutex);
        return m_stalledFrameCount;
    }

    uint64_t FrameLatencyController::GetStallTimeoutCount() const
    {
        std::lock_guard lock(m_mutex);
        return m_stallTimeoutCount;
    }

    uint64_t FrameLatencyController::GetTotalStallTimeNanoseconds() const
    {
        std::lock_guard lock(m_mutex);
        return m_totalStallTimeNanoseconds;
    }
}
