#pragma once

#include "Profiling/AllocationTracker.h"

#include <algorithm>
#include <concepts>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace NLS
{
/**
 * @brief Vector whose storage routes through Base::TrackingAllocator.
 * @tparam T Element type.
 * @tparam Category Allocation category recorded in snapshots.
 */
template<typename T, Base::AllocationCategory Category>
class Vector : public std::vector<T, Base::TrackingAllocator<T, Category>>
{
public:
    using BaseType = std::vector<T, Base::TrackingAllocator<T, Category>>;
    using BaseType::BaseType;

    /**
     * @brief Constructs from a vector using a different allocator.
     * @tparam U Element type of the source vector.
     * @tparam SourceAllocator Allocator type of the source vector.
     * @param other Source vector whose elements are copied.
     */
    template<typename U, typename SourceAllocator>
    Vector(const std::vector<U, SourceAllocator>& other)
        : BaseType(other.begin(), other.end())
    {
    }

    /**
     * @brief Constructs by moving elements from a vector using a different allocator.
     * @tparam U Element type of the source vector.
     * @tparam SourceAllocator Allocator type of the source vector.
     * @param other Source vector whose elements are moved.
     */
    template<typename U, typename SourceAllocator>
    Vector(std::vector<U, SourceAllocator>&& other)
        : BaseType(std::make_move_iterator(other.begin()), std::make_move_iterator(other.end()))
    {
    }

    using BaseType::operator=;

    /**
     * @brief Assigns elements from a vector using a different allocator.
     * @tparam U Element type of the source vector.
     * @tparam SourceAllocator Allocator type of the source vector.
     * @param other Source vector whose elements are copied.
     * @return This vector.
     */
    template<typename U, typename SourceAllocator>
    Vector& operator=(const std::vector<U, SourceAllocator>& other)
    {
        BaseType::assign(other.begin(), other.end());
        return *this;
    }

    /**
     * @brief Assigns elements by moving them from a vector using a different allocator.
     * @tparam U Element type of the source vector.
     * @tparam SourceAllocator Allocator type of the source vector.
     * @param other Source vector whose elements are moved.
     * @return This vector.
     */
    template<typename U, typename SourceAllocator>
    Vector& operator=(std::vector<U, SourceAllocator>&& other)
    {
        BaseType::assign(std::make_move_iterator(other.begin()), std::make_move_iterator(other.end()));
        return *this;
    }
};

namespace Detail
{
template<typename AllocatorType>
struct IsTrackingAllocator : std::false_type
{
};

template<typename U, Base::AllocationCategory CategoryType>
struct IsTrackingAllocator<Base::TrackingAllocator<U, CategoryType>> : std::true_type
{
};
}

/**
 * @brief Compares a tracked vector with a vector using another allocator.
 * @tparam T Element type of the tracked vector.
 * @tparam Category Allocation category of the tracked vector.
 * @tparam U Element type of the other vector.
 * @tparam SourceAllocator Allocator type of the other vector.
 * @param lhs Tracked vector to compare.
 * @param rhs Other vector to compare against.
 * @return True when both vectors hold equal elements in the same order.
 */
template<typename T, Base::AllocationCategory Category, typename U, typename SourceAllocator>
    requires(!Detail::IsTrackingAllocator<SourceAllocator>::value)
[[nodiscard]] bool operator==(const Vector<T, Category>& lhs, const std::vector<U, SourceAllocator>& rhs)
{
    return lhs.size() == rhs.size() &&
        std::equal(lhs.begin(), lhs.end(), rhs.begin());
}

/**
 * @brief Compares a tracked vector with a vector using another allocator.
 * @tparam T Element type of the tracked vector.
 * @tparam Category Allocation category of the tracked vector.
 * @tparam U Element type of the other vector.
 * @tparam SourceAllocator Allocator type of the other vector.
 * @param lhs Other vector to compare.
 * @param rhs Tracked vector to compare against.
 * @return True when both vectors hold equal elements in the same order.
 */
template<typename U, typename SourceAllocator, typename T, Base::AllocationCategory Category>
    requires(!Detail::IsTrackingAllocator<SourceAllocator>::value)
[[nodiscard]] bool operator==(const std::vector<U, SourceAllocator>& lhs, const Vector<T, Category>& rhs)
{
    return rhs == lhs;
}

/**
 * @brief Compares a tracked vector with a vector using another allocator for inequality.
 * @tparam T Element type of the tracked vector.
 * @tparam Category Allocation category of the tracked vector.
 * @tparam U Element type of the other vector.
 * @tparam SourceAllocator Allocator type of the other vector.
 * @param lhs Tracked vector to compare.
 * @param rhs Other vector to compare against.
 * @return True when the vectors differ.
 */
template<typename T, Base::AllocationCategory Category, typename U, typename SourceAllocator>
    requires(!Detail::IsTrackingAllocator<SourceAllocator>::value)
[[nodiscard]] bool operator!=(const Vector<T, Category>& lhs, const std::vector<U, SourceAllocator>& rhs)
{
    return !(lhs == rhs);
}

/**
 * @brief Compares a tracked vector with a vector using another allocator for inequality.
 * @tparam T Element type of the tracked vector.
 * @tparam Category Allocation category of the tracked vector.
 * @tparam U Element type of the other vector.
 * @tparam SourceAllocator Allocator type of the other vector.
 * @param lhs Other vector to compare.
 * @param rhs Tracked vector to compare against.
 * @return True when the vectors differ.
 */
template<typename U, typename SourceAllocator, typename T, Base::AllocationCategory Category>
    requires(!Detail::IsTrackingAllocator<SourceAllocator>::value)
[[nodiscard]] bool operator!=(const std::vector<U, SourceAllocator>& lhs, const Vector<T, Category>& rhs)
{
    return !(rhs == lhs);
}
}
