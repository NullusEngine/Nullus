#pragma once

#include "Profiling/AllocationTracker.h"

#include <functional>
#include <unordered_set>

namespace NLS
{
/**
 * @brief Set whose node storage routes through Base::TrackingAllocator.
 * @tparam T Element type.
 * @tparam Category Allocation category recorded in snapshots.
 */
template<typename T, Base::AllocationCategory Category>
class Set : public std::unordered_set<T, std::hash<T>, std::equal_to<T>, Base::TrackingAllocator<T, Category>>
{
public:
    using BaseType = std::unordered_set<T, std::hash<T>, std::equal_to<T>, Base::TrackingAllocator<T, Category>>;
    using BaseType::BaseType;
};
}
