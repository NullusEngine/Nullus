#pragma once

#include "UI/UIDef.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace NLS::UI
{
    using UITimerHandle = uint64_t;

    // Delayed and repeating callbacks owned by one element or panel. The reference model exposes scheduling on the
    // visual element; Nullus keeps the timer table here and lets an element hold one lazily, so elements that never
    // schedule do not pay for a task vector.
    class NLS_UI_API UIScheduler final
    {
    public:
        UIScheduler();
        ~UIScheduler();

        UIScheduler(const UIScheduler&) = delete;
        UIScheduler& operator=(const UIScheduler&) = delete;

        [[nodiscard]] UITimerHandle ScheduleOnce(double delaySeconds, std::function<void()> callback);
        [[nodiscard]] UITimerHandle ScheduleRepeating(double intervalSeconds, std::function<void()> callback);
        bool Cancel(UITimerHandle handle);
        void Clear();

        // Advances the clock and runs every task whose due time has passed. Callbacks may schedule or cancel other
        // tasks; execution is collected before callbacks run so the table is not mutated while it is walked.
        void Update(double deltaSeconds);

        [[nodiscard]] std::size_t GetPendingCount() const { return m_tasks.size(); }
        [[nodiscard]] double GetElapsedSeconds() const { return m_elapsed; }

    private:
        struct Task
        {
            UITimerHandle handle = 0u;
            double due = 0.0;
            double interval = 0.0;
            std::function<void()> callback;
        };

        [[nodiscard]] UITimerHandle Allocate();

        std::vector<Task> m_tasks;
        uint64_t m_nextHandle = 1u;
        double m_elapsed = 0.0;
    };
}
