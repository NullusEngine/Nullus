#pragma once

#include "BaseDef.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <typeinfo>
#include <unordered_map>
#include <vector>

namespace NLS::Base
{
enum class AllocationCategory : uint8_t
{
    Unknown = 0u,
    Engine,
    Rendering,
    Physics,
    UI,
    Animation,
    Scripting,
    Profiler,
    Jobs,
    Count
};

[[nodiscard]] NLS_BASE_API const char* AllocationCategoryName(AllocationCategory category);

struct NLS_BASE_API AllocationRecord
{
    void* pointer = nullptr;
    size_t size = 0u;
    AllocationCategory category = AllocationCategory::Unknown;
    std::string tag;
    uint64_t sequence = 0u;
    int64_t timestampUs = 0;
    std::string threadName;
};

// Point-in-time view of every tracked live allocation. Records are copies,
// so a snapshot stays valid after the allocations it describes are freed.
struct NLS_BASE_API AllocationSnapshot
{
    uint64_t sequence = 0u;
    int64_t timestampUs = 0;
    size_t liveBytes = 0u;
    size_t liveAllocations = 0u;
    uint64_t totalAllocations = 0u;
    uint64_t totalFrees = 0u;
    uint64_t totalAllocatedBytes = 0u;
    std::array<size_t, static_cast<size_t>(AllocationCategory::Count)> categoryBytes{};
    std::array<size_t, static_cast<size_t>(AllocationCategory::Count)> categoryCounts{};
    std::vector<AllocationRecord> records;
};

struct NLS_BASE_API AllocationCategoryDelta
{
    AllocationCategory category = AllocationCategory::Unknown;
    int64_t bytesDelta = 0;
    int64_t countDelta = 0;
};

// Difference between two snapshots: allocations present in newer but not
// older (newRecords/newBytes) versus present in older but not newer
// (freedRecords/freedBytes), plus per-category live deltas.
struct NLS_BASE_API AllocationSnapshotDiff
{
    int64_t liveBytesDelta = 0;
    int64_t liveAllocationsDelta = 0;
    uint64_t newBytes = 0u;
    uint64_t freedBytes = 0u;
    std::vector<AllocationCategoryDelta> categories;
    std::vector<AllocationRecord> newRecords;
    std::vector<AllocationRecord> freedRecords;
};

/**
 * @brief One live object registered with RegisterTrackedObject.
 * @note Records are copies; captures stay valid after the described objects die.
 */
struct NLS_BASE_API TrackedObjectRecord
{
    void* pointer = nullptr;
    std::string typeName;
    std::string name;
    size_t size = 0u;
    AllocationCategory category = AllocationCategory::Unknown;
    std::vector<void*> references;
    uint64_t sequence = 0u;
    int64_t timestampUs = 0;
    std::string threadName;
};

/**
 * @brief Pointer-identity difference between two tracked-object captures.
 * @note Re-registering a pointer updates its record in place and is not a diff.
 */
struct NLS_BASE_API TrackedObjectDiff
{
    std::vector<TrackedObjectRecord> added;
    std::vector<TrackedObjectRecord> removed;
};

// Lightweight aggregates for per-frame counter submission (no record copies).
struct NLS_BASE_API AllocationTotals
{
    size_t liveBytes = 0u;
    size_t liveAllocations = 0u;
    std::array<size_t, static_cast<size_t>(AllocationCategory::Count)> categoryBytes{};
    std::array<size_t, static_cast<size_t>(AllocationCategory::Count)> categoryCounts{};
};

// Registry of live tracked allocations. Thread-safe. Tracking is opt-in:
// allocations made through TrackingAllocator (below) or recorded manually
// with TrackAllocation are visible to snapshots; everything else (including
// the tracker's own internal containers, which use the default allocator)
// stays untracked, so recording can never recurse into itself.
class NLS_BASE_API AllocationTracker final
{
public:
    static void TrackAllocation(
        void* pointer,
        size_t size,
        AllocationCategory category = AllocationCategory::Unknown,
        std::string_view tag = {});
    // Records are keyed by pointer; unknown pointers are ignored so foreign
    // frees through a tracking allocator cannot corrupt the registry.
    static void TrackDeallocation(void* pointer);

    /**
     * @brief Registers (or replaces) one live object for snapshot inspection.
     * @param pointer Object identity; null is ignored.
     * @param typeName Concrete type name shown in object browsers.
     * @param name Display name (path, instance id, ...).
     * @param size Owner-reported size in bytes; excluded from allocation totals.
     * @param category Memory category of the object.
     * @param references Outgoing object pointers (edges), may be empty.
     * @note Thread-safe; owners unregister at destruction.
     */
    static void RegisterTrackedObject(
        void* pointer,
        std::string_view typeName,
        std::string_view name,
        size_t size,
        AllocationCategory category = AllocationCategory::Unknown,
        std::span<void*> references = {});
    /**
     * @brief Removes one registered object.
     * @param pointer Object identity; unknown pointers are a no-op.
     */
    static void UnregisterTrackedObject(void* pointer);
    /**
     * @brief Copies all currently registered objects in registration order.
     * @return Snapshot records, valid after the objects die.
     */
    [[nodiscard]] static std::vector<TrackedObjectRecord> CaptureTrackedObjects();
    /**
     * @brief Diffs two captures by pointer identity.
     * @param older Earlier capture.
     * @param newer Later capture.
     * @return Objects only in newer (added) and only in older (removed).
     */
    [[nodiscard]] static TrackedObjectDiff DiffTrackedObjects(
        std::span<const TrackedObjectRecord> older,
        std::span<const TrackedObjectRecord> newer);

    [[nodiscard]] static AllocationSnapshot CaptureSnapshot();
    [[nodiscard]] static AllocationTotals GetLiveTotals();
    [[nodiscard]] static AllocationSnapshotDiff DiffSnapshots(
        const AllocationSnapshot& older,
        const AllocationSnapshot& newer);

    // Submits tracked-live totals to the Profiler facade as Memory-category
    // counters for the frame being recorded.
    static void SubmitAllocationCounters();

    /**
     * @brief Writes a plain-text coverage report: live bytes per category,
     *        Unknown share, and the largest live allocation sites/tags.
     * @param outputPath Destination file; parent directories are created.
     * @return True when the report was written.
     */
    [[nodiscard]] static bool WriteCoverageReport(const std::string& outputPath);

    static void ResetForTesting();
};

class UnifiedMemory;

// STL-compatible allocator routing every allocation through the unified
// memory system (which records into AllocationTracker). The category is a
// compile-time property of the allocator type; the tag is the allocated
// type's RTTI name.
template<typename T, AllocationCategory Category = AllocationCategory::Unknown>
class TrackingAllocator
{
public:
    using value_type = T;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using propagate_on_container_swap = std::true_type;
    using is_always_equal = std::true_type;

    TrackingAllocator() noexcept = default;

    template<typename U>
    TrackingAllocator(const TrackingAllocator<U, Category>&) noexcept
    {
    }

    template<typename U>
    struct rebind
    {
        using other = TrackingAllocator<U, Category>;
    };

    [[nodiscard]] T* allocate(size_t count)
    {
        void* pointer = UnifiedMemory::Allocate(
            count * sizeof(T), Category, typeid(T).name(), alignof(T));
        if (pointer == nullptr)
            throw std::bad_alloc();
        return static_cast<T*>(pointer);
    }

    void deallocate(T* pointer, std::size_t) noexcept
    {
        UnifiedMemory::Deallocate(pointer);
    }
};

template<typename T, AllocationCategory Category, typename U>
bool operator==(
    const TrackingAllocator<T, Category>&,
    const TrackingAllocator<U, Category>&) noexcept
{
    return true;
}

template<typename T, AllocationCategory Category, typename U>
bool operator!=(
    const TrackingAllocator<T, Category>&,
    const TrackingAllocator<U, Category>&) noexcept
{
    return false;
}
}

#include "Profiling/UnifiedMemory.h"
