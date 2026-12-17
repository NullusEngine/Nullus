#pragma once

#include "Jobs/BackgroundJobQueue.h"
#include "Jobs/JobSystem.h"

#include <exception>
#include <future>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace NLS::Editor
{
/// @brief Execution queues used by thumbnail preparation and persistence.
enum class ThumbnailJobQueue
{
    Background,
    Foreground
};

/**
 * @brief Schedules preview work and resolves its future on completion or cancellation.
 * @param debugName Stable name for the lifetime of the job.
 * @param function Callable owning its inputs.
 * @param priority Priority within the selected queue.
 * @param queue Queue that owns this operation.
 * @return Future carrying the callable result or exception.
 */
template<typename Function>
auto ScheduleThumbnailJobFuture(
    const char* debugName,
    Function&& function,
    const NLS::Base::JobPriority priority = NLS::Base::JobPriority::Normal,
    const ThumbnailJobQueue queue = ThumbnailJobQueue::Background)
{
    using Result = std::invoke_result_t<std::decay_t<Function>&>;

    struct JobState
    {
        std::promise<Result> promise;
        std::decay_t<Function> function;
    };

    auto state = std::make_unique<JobState>(JobState{
        std::promise<Result>{},
        std::forward<Function>(function),
    });
    auto future = state->promise.get_future();
    auto* statePtr = state.release();

    const auto runFunction = [](void* userData)
    {
        std::unique_ptr<JobState> ownedState(static_cast<JobState*>(userData));
        try
        {
            if constexpr (std::is_void_v<Result>)
            {
                ownedState->function();
                ownedState->promise.set_value();
            }
            else
            {
                ownedState->promise.set_value(ownedState->function());
            }
        }
        catch (...)
        {
            ownedState->promise.set_exception(std::current_exception());
        }
    };
    const auto cancelFunction = [](void* userData)
    {
        std::unique_ptr<JobState> ownedState(static_cast<JobState*>(userData));
        try
        {
            throw std::runtime_error("thumbnail background job cancelled before execution");
        }
        catch (...)
        {
            ownedState->promise.set_exception(std::current_exception());
        }
    };

    NLS::Base::JobHandle handle;
    if (queue == ThumbnailJobQueue::Foreground)
    {
        NLS::Base::JobScheduleDesc desc{};
        desc.userData = statePtr;
        desc.debugName = debugName;
        desc.priority = priority;
        desc.function = runFunction;
        desc.cancelUserData = statePtr;
        desc.cancelFunction = cancelFunction;
        handle = NLS::Base::ScheduleJob(desc);
    }
    else
    {
        NLS::Base::BackgroundJobDesc desc{};
        desc.userData = statePtr;
        desc.debugName = debugName;
        desc.priority = priority;
        desc.function = runFunction;
        desc.cancelUserData = statePtr;
        desc.cancelFunction = cancelFunction;
        handle = NLS::Base::ScheduleBackgroundJob(desc);
    }
    if (handle.id == 0u)
    {
        std::unique_ptr<JobState> ownedState(statePtr);
        throw std::runtime_error(NLS::Base::IsJobSystemInitialized() ? "thumbnail job scheduling rejected" : "thumbnail job scheduling requires initialized JobSystem");
    }

    return future;
}
} // namespace NLS::Editor
