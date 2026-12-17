#pragma once

#include "Profiling/AllocationTracker.h"

#include <functional>
#include <map>
#include <utility>

namespace NLS
{
/**
 * @brief Ordered map whose node storage routes through Base::TrackingAllocator.
 * @tparam Key Key type.
 * @tparam Value Mapped type.
 * @tparam Category Allocation category recorded in snapshots.
 * @tparam Compare Key ordering functor.
 */
template<
    typename Key,
    typename Value,
    Base::AllocationCategory Category,
    typename Compare = std::less<Key>>
class OrderedMap : public std::map<
                       Key,
                       Value,
                       Compare,
                       Base::TrackingAllocator<std::pair<const Key, Value>, Category>>
{
public:
    using BaseType = std::map<
        Key,
        Value,
        Compare,
        Base::TrackingAllocator<std::pair<const Key, Value>, Category>>;
    using BaseType::BaseType;
};
}
