#include "Profiling/UnifiedMemory.h"
#include "Profiling/AllocationTracker.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace NLS::Base
{
namespace
{
constexpr uint32_t kAllocationMagic = 0x4E554D45u; // "NUME"

struct alignas(8) AllocationHeader
{
    uint64_t magic = kAllocationMagic;
    uint64_t size = 0u;
    uint32_t category = 0u;
    uint32_t alignment = 0u;
};

constexpr size_t kMinimumPrefix = sizeof(AllocationHeader) + sizeof(uint64_t);
constexpr std::array<size_t, 7u> kPoolClassSizes {64u, 128u, 256u, 512u, 1024u, 2048u, 4096u};
constexpr size_t kMaxPooledBlocksPerClass = 1024u;

struct StatsState
{
    std::mutex mutex;
    std::array<MemoryCategoryStats, static_cast<size_t>(AllocationCategory::Count)> categories{};
    std::array<void*, kPoolClassSizes.size()> poolHeads{};
    std::array<size_t, kPoolClassSizes.size()> poolCounts{};
};

StatsState& State()
{
    // Static containers can release their storage after the allocator's first-use statics are destroyed.
    static auto* const state = new StatsState();
    return *state;
}

int PoolClassIndexFor(const size_t blockSize)
{
    for (size_t index = 0u; index < kPoolClassSizes.size(); ++index)
    {
        if (blockSize <= kPoolClassSizes[index])
            return static_cast<int>(index);
    }
    return -1;
}

size_t NormalizeAlignment(const size_t alignment)
{
    const size_t minimum = alignof(void*);
    size_t result = minimum;
    while (result < alignment)
        result <<= 1u;
    return result;
}

AllocationHeader* HeaderFor(const void* userPointer)
{
    if (userPointer == nullptr)
        return nullptr;
    const auto* slot = static_cast<const uint64_t*>(userPointer) - 1;
    const uint64_t headerOffset = *slot;
    auto* base = static_cast<unsigned char*>(const_cast<void*>(userPointer)) - sizeof(uint64_t) - headerOffset;
    auto* header = reinterpret_cast<AllocationHeader*>(base);
    return header->magic == kAllocationMagic ? header : nullptr;
}

void AddLiveLocked(MemoryCategoryStats& stats, const size_t size)
{
    stats.liveBytes += size;
    stats.liveAllocations += 1u;
    stats.totalAllocations += 1u;
    stats.peakBytes = (std::max)(stats.peakBytes, stats.liveBytes);
}

void RemoveLiveLocked(MemoryCategoryStats& stats, const size_t size)
{
    stats.liveBytes = size <= stats.liveBytes ? stats.liveBytes - size : 0u;
    stats.liveAllocations = stats.liveAllocations > 0u ? stats.liveAllocations - 1u : 0u;
    stats.totalFrees += 1u;
}
}

void* UnifiedMemory::Allocate(
    const size_t size,
    const AllocationCategory category,
    const std::string_view tag,
    const size_t alignment)
{
    const size_t normalizedAlignment = NormalizeAlignment(alignment);
    const size_t requestedSize = size;
    const size_t userSize = size == 0u ? 1u : size;
    // Header + offset slot must fit before the aligned user pointer; the
    // block over-allocates by one alignment quantum for absolute alignment.
    const size_t minimumPrefix = kMinimumPrefix;
    const size_t blockSize = minimumPrefix + normalizedAlignment + userSize;
    const int poolClass = PoolClassIndexFor(blockSize);
    void* base = nullptr;
    if (poolClass >= 0)
    {
        StatsState& state = State();
        std::lock_guard lock(state.mutex);
        void*& head = state.poolHeads[static_cast<size_t>(poolClass)];
        if (head != nullptr)
        {
            base = head;
            head = *static_cast<void**>(base);
            --state.poolCounts[static_cast<size_t>(poolClass)];
        }
    }
    if (base == nullptr)
        base = std::malloc(poolClass >= 0 ? kPoolClassSizes[static_cast<size_t>(poolClass)] : blockSize);
    if (base == nullptr)
        return nullptr;

    const auto baseAddress = reinterpret_cast<uintptr_t>(base) + minimumPrefix;
    const auto alignedOffset = (normalizedAlignment - (baseAddress % normalizedAlignment)) % normalizedAlignment;
    auto* userBytes = static_cast<unsigned char*>(base) + minimumPrefix + alignedOffset;
    void* userPointer = userBytes;
    const uint64_t headerOffset = static_cast<uint64_t>(userBytes - static_cast<unsigned char*>(base) - sizeof(uint64_t));
    auto* slot = reinterpret_cast<uint64_t*>(userBytes) - 1;
    *slot = headerOffset;

    auto* header = new (base) AllocationHeader();
    header->size = requestedSize;
    header->category = static_cast<uint32_t>(category);
    header->alignment = static_cast<uint32_t>(normalizedAlignment);

    AllocationTracker::TrackAllocation(userPointer, requestedSize, category, tag);
    {
        StatsState& state = State();
        std::lock_guard lock(state.mutex);
        const auto index = static_cast<size_t>(category);
        if (index < state.categories.size())
            AddLiveLocked(state.categories[index], requestedSize);
    }
    return userPointer;
}

void UnifiedMemory::Deallocate(void* pointer) noexcept
{
    if (pointer == nullptr)
        return;
    AllocationHeader* header = HeaderFor(pointer);
    if (header == nullptr)
        return;
    const size_t size = static_cast<size_t>(header->size);
    const auto category = static_cast<AllocationCategory>(header->category);
    const size_t alignment = static_cast<size_t>(header->alignment);
    auto* base = static_cast<void*>(header);

    AllocationTracker::TrackDeallocation(pointer);
    {
        StatsState& state = State();
        std::lock_guard lock(state.mutex);
        const auto index = static_cast<size_t>(category);
        if (index < state.categories.size())
            RemoveLiveLocked(state.categories[index], size);
    }
    const size_t effectiveUserSize = size == 0u ? 1u : size;
    const int poolClass = PoolClassIndexFor(kMinimumPrefix + alignment + effectiveUserSize);
    if (poolClass >= 0)
    {
        StatsState& state = State();
        std::lock_guard lock(state.mutex);
        void*& head = state.poolHeads[static_cast<size_t>(poolClass)];
        if (state.poolCounts[static_cast<size_t>(poolClass)] < kMaxPooledBlocksPerClass)
        {
#if defined(_DEBUG)
            std::memset(
                static_cast<unsigned char*>(base) + kMinimumPrefix,
                0xCD,
                kPoolClassSizes[static_cast<size_t>(poolClass)] - kMinimumPrefix);
#endif
            *static_cast<void**>(base) = head;
            head = base;
            ++state.poolCounts[static_cast<size_t>(poolClass)];
            return;
        }
    }
    std::free(base);
}

void* UnifiedMemory::Reallocate(void* pointer, const size_t newSize)
{
    if (pointer == nullptr)
        return Allocate(newSize, AllocationCategory::Unknown);
    AllocationHeader* header = HeaderFor(pointer);
    if (header == nullptr)
        return nullptr;
    const size_t oldSize = static_cast<size_t>(header->size);
    const auto category = static_cast<AllocationCategory>(header->category);
    const size_t alignment = header->alignment;
    void* replacement = Allocate(newSize, category, {}, alignment);
    if (replacement == nullptr)
        return nullptr;
    std::memcpy(replacement, pointer, (std::min)(oldSize, newSize));
    Deallocate(pointer);
    return replacement;
}

MemoryCategoryStats UnifiedMemory::GetStats(const AllocationCategory category)
{
    StatsState& state = State();
    std::lock_guard lock(state.mutex);
    const auto index = static_cast<size_t>(category);
    return index < state.categories.size() ? state.categories[index] : MemoryCategoryStats{};
}

MemoryCategoryStats UnifiedMemory::GetTotalStats()
{
    StatsState& state = State();
    std::lock_guard lock(state.mutex);
    MemoryCategoryStats total;
    for (const auto& entry : state.categories)
    {
        total.liveBytes += entry.liveBytes;
        total.liveAllocations += entry.liveAllocations;
        total.peakBytes += entry.peakBytes;
        total.totalAllocations += entry.totalAllocations;
        total.totalFrees += entry.totalFrees;
    }
    return total;
}

void UnifiedMemory::ResetStatsForTesting()
{
    StatsState& state = State();
    std::lock_guard lock(state.mutex);
    state.categories = {};
    for (size_t classIndex = 0u; classIndex < kPoolClassSizes.size(); ++classIndex)
    {
        void* block = state.poolHeads[classIndex];
        while (block != nullptr)
        {
            void* next = *static_cast<void**>(block);
            std::free(block);
            block = next;
        }
        state.poolHeads[classIndex] = nullptr;
        state.poolCounts[classIndex] = 0u;
    }
}

FrameArena::FrameArena(
    const AllocationCategory category,
    const std::string_view tag)
    : m_category(category)
    , m_tag(tag)
{
}

FrameArena::~FrameArena()
{
    for (const auto& chunk : m_chunks)
    {
        AllocationTracker::TrackDeallocation(chunk.base);
        std::free(chunk.base);
    }
}

bool FrameArena::GrowFor(const size_t minimumBytes)
{
    constexpr size_t kMinimumChunkBytes = 64u * 1024u;
    const size_t capacity = (std::max)(minimumBytes, kMinimumChunkBytes);
    void* base = std::malloc(capacity);
    if (base == nullptr)
        return false;
    m_chunks.push_back({base, capacity});
    m_capacityBytes += capacity;
    AllocationTracker::TrackAllocation(base, capacity, m_category, m_tag);
    m_chunkIndex = m_chunks.size() - 1u;
    m_offsetInChunk = 0u;
    return true;
}

void* FrameArena::Allocate(const size_t size, const size_t alignment)
{
    const size_t normalizedAlignment = NormalizeAlignment(alignment);
    const size_t needed = size == 0u ? 1u : size;
    for (;;)
    {
        if (m_chunks.empty() || m_chunkIndex >= m_chunks.size())
        {
            if (!GrowFor(needed + normalizedAlignment))
                return nullptr;
        }
        Chunk& chunk = m_chunks[m_chunkIndex];
        const auto baseAddress = reinterpret_cast<uintptr_t>(chunk.base) + m_offsetInChunk;
        const size_t padding =
            (normalizedAlignment - (baseAddress % normalizedAlignment)) % normalizedAlignment;
        if (m_offsetInChunk + padding + needed <= chunk.capacity)
        {
            void* pointer = static_cast<unsigned char*>(chunk.base) + m_offsetInChunk + padding;
            m_offsetInChunk += padding + needed;
            m_usedBytes += padding + needed;
            return pointer;
        }
        if (m_chunkIndex + 1u < m_chunks.size())
        {
            ++m_chunkIndex;
            continue;
        }
        if (!GrowFor(needed + normalizedAlignment))
            return nullptr;
    }
}

void FrameArena::Reset()
{
    m_chunkIndex = 0u;
    m_offsetInChunk = 0u;
    m_usedBytes = 0u;
}
}
