#pragma once

#include "Profiling/AllocationTracker.h"

#include <deque>

namespace NLS
{
/**
 * @brief Deque whose storage routes through Base::TrackingAllocator.
 * @tparam T Element type.
 * @tparam Category Allocation category recorded in snapshots.
 */
template<typename T, Base::AllocationCategory Category>
class Deque : public std::deque<T, Base::TrackingAllocator<T, Category>>
{
public:
    using BaseType = std::deque<T, Base::TrackingAllocator<T, Category>>;
    using BaseType::BaseType;
};
}
