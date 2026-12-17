#pragma once

#include "Profiling/AllocationTracker.h"

#include <functional>
#include <unordered_map>
#include <utility>

namespace NLS
{
/**
 * @brief Map whose node storage routes through Base::TrackingAllocator.
 * @tparam Key Key type.
 * @tparam Value Mapped type.
 * @tparam Category Allocation category recorded in snapshots.
 * @tparam Hash Key hash functor.
 */
template<
    typename Key,
    typename Value,
    Base::AllocationCategory Category,
    typename Hash = std::hash<Key>>
class Map : public std::unordered_map<
                Key,
                Value,
                Hash,
                std::equal_to<Key>,
                Base::TrackingAllocator<std::pair<const Key, Value>, Category>>
{
public:
    using BaseType = std::unordered_map<
        Key,
        Value,
        Hash,
        std::equal_to<Key>,
        Base::TrackingAllocator<std::pair<const Key, Value>, Category>>;
    using BaseType::BaseType;
};
}
