#include "UI/Core/UIScheduler.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
UIScheduler::UIScheduler() = default;
UIScheduler::~UIScheduler() = default;

UITimerHandle UIScheduler::Allocate()
{
    return m_nextHandle++;
}

UITimerHandle UIScheduler::ScheduleOnce(const double delaySeconds, std::function<void()> callback)
{
    if (!callback)
        return 0u;
    Task task;
    task.handle = Allocate();
    task.due = m_elapsed + (std::max)(0.0, delaySeconds);
    task.callback = std::move(callback);
    m_tasks.push_back(std::move(task));
    return m_tasks.back().handle;
}

UITimerHandle UIScheduler::ScheduleRepeating(const double intervalSeconds, std::function<void()> callback)
{
    if (!callback || intervalSeconds <= 0.0)
        return 0u;
    Task task;
    task.handle = Allocate();
    task.due = m_elapsed + intervalSeconds;
    task.interval = intervalSeconds;
    task.callback = std::move(callback);
    m_tasks.push_back(std::move(task));
    return m_tasks.back().handle;
}

bool UIScheduler::Cancel(const UITimerHandle handle)
{
    const auto found = std::find_if(m_tasks.begin(), m_tasks.end(),
        [handle](const Task& task) { return task.handle == handle; });
    if (found == m_tasks.end())
        return false;
    m_tasks.erase(found);
    return true;
}

void UIScheduler::Clear()
{
    m_tasks.clear();
}

void UIScheduler::Update(const double deltaSeconds)
{
    if (deltaSeconds > 0.0)
        m_elapsed += deltaSeconds;
    if (m_tasks.empty())
        return;

    // Collect the handles due this tick before invoking anything. A callback that cancels or schedules during the
    // pass then mutates a table that is not currently being iterated.
    std::vector<UITimerHandle> due;
    for (const auto& task : m_tasks)
    {
        if (task.due <= m_elapsed)
            due.push_back(task.handle);
    }

    for (const auto handle : due)
    {
        const auto found = std::find_if(m_tasks.begin(), m_tasks.end(),
            [handle](const Task& task) { return task.handle == handle; });
        if (found == m_tasks.end())
            continue;

        const auto callback = found->callback;
        const double interval = found->interval;
        if (interval > 0.0)
        {
            found->due += interval;
            if (found->due <= m_elapsed)
            {
                // Do not spin when a large frame delta skipped several intervals: advance to the next future tick.
                const double skipped = std::floor((m_elapsed - found->due) / interval) + 1.0;
                found->due += skipped * interval;
            }
        }
        else
        {
            m_tasks.erase(found);
        }

        if (callback)
            callback();
    }
}
}
