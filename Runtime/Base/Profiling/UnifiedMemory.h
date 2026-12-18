#pragma once

#include "BaseDef.h"
#include "Profiling/AllocationCategory.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Base
{
// Per-category accounting for allocations made through UnifiedMemory.
struct NLS_BASE_API MemoryCategoryStats
{
    size_t liveBytes = 0u;
    size_t liveAllocations = 0u;
    size_t peakBytes = 0u;
    uint64_t totalAllocations = 0u;
    uint64_t totalFrees = 0u;
};

// The engine's unified allocation entry point: every allocation carries a category and
// routes through AllocationTracker, so snapshots and per-frame counters see one consistent
// picture whether memory came from TrackingAllocator containers,
// manual UnifiedMemory calls, or FrameArena chunks. Backed by the system
// allocator in v1; the header word per allocation records size/category so
// Deallocate needs no size and Reallocate keeps the original category.
//
// Pointers passed to Deallocate must come from Allocate/Reallocate;
// foreign pointers are ignored (magic-checked) rather than freed.
// Thread-safe.
class NLS_BASE_API UnifiedMemory final
{
public:
    static void* Allocate(
        size_t size,
        AllocationCategory category,
        std::string_view tag = {},
        size_t alignment = alignof(void*));

    static void Deallocate(void* pointer) noexcept;

    // Allocates a new block (same category as the old block), copies
    // min(old, new) bytes, and frees the old block.
    static void* Reallocate(void* pointer, size_t newSize);

    static MemoryCategoryStats GetStats(AllocationCategory category);
    static MemoryCategoryStats GetTotalStats();

    // Clears accounting counters only (live blocks stay tracked); intended
    // for tests that start from a clean slate after freeing everything.
    static void ResetStatsForTesting();
};

// Bump allocator over growable chunks for transient per-frame data.
// Individual allocations are never freed; Reset() rewinds to the first
// chunk for reuse. Chunk allocations are registered with the tracker under
// the arena's category so snapshots show the arena reservoir.
class NLS_BASE_API FrameArena final
{
public:
    explicit FrameArena(
        AllocationCategory category = AllocationCategory::Unknown,
        std::string_view tag = {});
    ~FrameArena();

    FrameArena(const FrameArena&) = delete;
    FrameArena& operator=(const FrameArena&) = delete;

    [[nodiscard]] void* Allocate(size_t size, size_t alignment = alignof(void*));

    void Reset();

    [[nodiscard]] size_t UsedBytes() const { return m_usedBytes; }
    [[nodiscard]] size_t CapacityBytes() const { return m_capacityBytes; }
    [[nodiscard]] size_t ChunkCount() const { return m_chunks.size(); }

private:
    struct Chunk
    {
        void* base = nullptr;
        size_t capacity = 0u;
    };

    bool GrowFor(size_t minimumBytes);

    AllocationCategory m_category;
    std::string m_tag;
    std::vector<Chunk> m_chunks;
    size_t m_chunkIndex = 0u;
    size_t m_offsetInChunk = 0u;
    size_t m_usedBytes = 0u;
    size_t m_capacityBytes = 0u;
};
}
