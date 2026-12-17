#include "Profiling/AllocationTracker.h"

#include "Profiling/CrtAllocHook.h"
#include "Profiling/Profiler.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_set>

#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
#define NLS_TRACKER_HAS_CRT_IS_MEMORY_BLOCK 1
#endif

namespace NLS::Base
{
namespace
{
int64_t SteadyNowMicroseconds()
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(now).count();
}

struct TrackerState
{
    std::mutex mutex;
    std::unordered_map<void*, AllocationRecord> live;
    AllocationTotals liveTotals;
    std::unordered_map<void*, TrackedObjectRecord> objects;
    uint64_t nextSequence = 1u;
    uint64_t nextObjectSequence = 1u;
    uint64_t nextSnapshotSequence = 1u;
    uint64_t totalAllocations = 0u;
    uint64_t totalFrees = 0u;
    uint64_t totalAllocatedBytes = 0u;
};

TrackerState& State()
{
    // Intentionally leaked: tracked containers owned by other statics (the
    // Object registry, for example) deallocate through this tracker during
    // static destruction, which can run after a function-local static would
    // have been destroyed. A process-lifetime registry avoids that
    // destruction-order UB.
    static TrackerState* state = new TrackerState();
    return *state;
}

// Merges Debug-CRT hook records that are not already represented by explicit
// tracking: pointers already in the explicit live map are skipped, as are
// UnifiedMemory blocks (their header magic sits at the block base the CRT
// hook reports, while the explicit record is keyed by the user pointer).
std::vector<AllocationRecord> CollectHookRecords(
    const std::unordered_map<void*, AllocationRecord>& liveExplicit)
{
    std::vector<AllocationRecord> merged;
    if (!CrtAllocHook::IsInstalled())
        return merged;
    constexpr uint32_t kUnifiedAllocationMagic = 0x4E554D45u;
    for (const auto& record : CrtAllocHook::CopyLiveRecords())
    {
        if (record.pointer == nullptr || record.size == 0u)
            continue;
        if (liveExplicit.find(record.pointer) != liveExplicit.end())
            continue;
#if NLS_TRACKER_HAS_CRT_IS_MEMORY_BLOCK
        if (record.size > 0xFFFFFFFFull ||
            !_CrtIsMemoryBlock(record.pointer, static_cast<unsigned int>(record.size),
                nullptr, nullptr, nullptr))
            continue;
#endif
        const auto blockMagic = *static_cast<const uint32_t*>(record.pointer);
        if (blockMagic == kUnifiedAllocationMagic)
            continue;
        AllocationRecord mergedRecord;
        mergedRecord.pointer = record.pointer;
        mergedRecord.size = record.size;
        mergedRecord.category = AllocationCategory::Unknown;
        if (record.fileName != nullptr && record.fileName[0] != '\0')
        {
            mergedRecord.tag = record.fileName;
            if (record.line > 0u)
                mergedRecord.tag += ":" + std::to_string(record.line);
        }
        mergedRecord.sequence = record.sequence;
        mergedRecord.threadName = "crt:" + std::to_string(record.threadId);
        merged.push_back(std::move(mergedRecord));
    }
    return merged;
}

void AddLiveAllocation(AllocationTotals& totals, const AllocationRecord& record)
{
    totals.liveBytes += record.size;
    ++totals.liveAllocations;
    const auto index = static_cast<size_t>(record.category);
    if (index < totals.categoryBytes.size())
    {
        totals.categoryBytes[index] += record.size;
        ++totals.categoryCounts[index];
    }
}

void RemoveLiveAllocation(AllocationTotals& totals, const AllocationRecord& record)
{
    totals.liveBytes -= record.size;
    --totals.liveAllocations;
    const auto index = static_cast<size_t>(record.category);
    if (index < totals.categoryBytes.size())
    {
        totals.categoryBytes[index] -= record.size;
        --totals.categoryCounts[index];
    }
}
}

const char* AllocationCategoryName(AllocationCategory category)
{
    switch (category)
    {
    case AllocationCategory::Engine: return "Engine";
    case AllocationCategory::Rendering: return "Rendering";
    case AllocationCategory::Physics: return "Physics";
    case AllocationCategory::UI: return "UI";
    case AllocationCategory::Animation: return "Animation";
    case AllocationCategory::Scripting: return "Scripting";
    case AllocationCategory::Profiler: return "Profiler";
    case AllocationCategory::Jobs: return "Jobs";
    case AllocationCategory::Unknown:
    case AllocationCategory::Count:
    default: return "Unknown";
    }
}

void AllocationTracker::TrackAllocation(
    void* pointer,
    size_t size,
    AllocationCategory category,
    std::string_view tag)
{
    if (pointer == nullptr)
        return;
    // Resolve the thread name before taking the tracker lock so lock order
    // (tracker -> profiler) can never invert against scope recording.
    std::string threadName = Profiler::CurrentThreadName();

    TrackerState& state = State();
    std::lock_guard lock(state.mutex);
    AllocationRecord record;
    record.pointer = pointer;
    record.size = size;
    record.category = category;
    record.tag = std::string(tag);
    record.sequence = state.nextSequence++;
    record.timestampUs = SteadyNowMicroseconds();
    record.threadName = std::move(threadName);
    const auto [entry, inserted] = state.live.try_emplace(pointer, std::move(record));
    if (!inserted)
    {
        RemoveLiveAllocation(state.liveTotals, entry->second);
        entry->second = std::move(record);
    }
    AddLiveAllocation(state.liveTotals, entry->second);
    state.totalAllocations += 1u;
    state.totalAllocatedBytes += size;
}

void AllocationTracker::TrackDeallocation(void* pointer)
{
    if (pointer == nullptr)
        return;
    TrackerState& state = State();
    std::lock_guard lock(state.mutex);
    const auto entry = state.live.find(pointer);
    if (entry == state.live.end())
        return;
    RemoveLiveAllocation(state.liveTotals, entry->second);
    state.live.erase(entry);
    ++state.totalFrees;
}

void AllocationTracker::RegisterTrackedObject(
    void* pointer,
    const std::string_view typeName,
    const std::string_view name,
    const size_t size,
    const AllocationCategory category,
    const std::span<void*> references)
{
    if (pointer == nullptr)
        return;
    // Same lock-order discipline as TrackAllocation: resolve the thread
    // name before taking the tracker lock.
    std::string threadName = Profiler::CurrentThreadName();

    TrackerState& state = State();
    std::lock_guard lock(state.mutex);
    TrackedObjectRecord record;
    record.pointer = pointer;
    record.typeName = std::string(typeName);
    record.name = std::string(name);
    record.size = size;
    record.category = category;
    record.references.reserve(references.size());
    for (void* reference : references)
        record.references.push_back(reference);
    record.sequence = state.nextObjectSequence++;
    record.timestampUs = SteadyNowMicroseconds();
    record.threadName = std::move(threadName);
    state.objects[pointer] = std::move(record);
}

void AllocationTracker::UnregisterTrackedObject(void* pointer)
{
    if (pointer == nullptr)
        return;
    TrackerState& state = State();
    std::lock_guard lock(state.mutex);
    state.objects.erase(pointer);
}

std::vector<TrackedObjectRecord> AllocationTracker::CaptureTrackedObjects()
{
    TrackerState& state = State();
    std::lock_guard lock(state.mutex);
    std::vector<TrackedObjectRecord> objects;
    objects.reserve(state.objects.size());
    for (const auto& [pointer, record] : state.objects)
    {
        (void)pointer;
        objects.push_back(record);
    }
    std::sort(objects.begin(), objects.end(),
        [](const TrackedObjectRecord& left, const TrackedObjectRecord& right) {
            return left.sequence < right.sequence;
        });
    return objects;
}

TrackedObjectDiff AllocationTracker::DiffTrackedObjects(
    const std::span<const TrackedObjectRecord> older,
    const std::span<const TrackedObjectRecord> newer)
{
    TrackedObjectDiff diff;
    std::unordered_set<void*> olderPointers;
    olderPointers.reserve(older.size());
    for (const auto& record : older)
        olderPointers.insert(record.pointer);
    std::unordered_set<void*> newerPointers;
    newerPointers.reserve(newer.size());
    for (const auto& record : newer)
    {
        newerPointers.insert(record.pointer);
        if (olderPointers.find(record.pointer) == olderPointers.end())
            diff.added.push_back(record);
    }
    for (const auto& record : older)
    {
        if (newerPointers.find(record.pointer) == newerPointers.end())
            diff.removed.push_back(record);
    }
    return diff;
}

AllocationSnapshot AllocationTracker::CaptureSnapshot()
{
    TrackerState& state = State();
    std::lock_guard lock(state.mutex);

    AllocationSnapshot snapshot;
    snapshot.sequence = state.nextSnapshotSequence++;
    snapshot.timestampUs = SteadyNowMicroseconds();
    snapshot.totalAllocations = state.totalAllocations;
    snapshot.totalFrees = state.totalFrees;
    snapshot.totalAllocatedBytes = state.totalAllocatedBytes;

    const auto& totals = state.liveTotals;
    snapshot.liveBytes = totals.liveBytes;
    snapshot.liveAllocations = totals.liveAllocations;
    snapshot.categoryBytes = totals.categoryBytes;
    snapshot.categoryCounts = totals.categoryCounts;

    snapshot.records.reserve(state.live.size());
    for (const auto& [pointer, record] : state.live)
    {
        (void)pointer;
        snapshot.records.push_back(record);
    }
    std::sort(snapshot.records.begin(), snapshot.records.end(),
        [](const AllocationRecord& left, const AllocationRecord& right) {
            return left.sequence < right.sequence;
        });
    {
        const auto hookRecords = CollectHookRecords(state.live);
        const auto unknownIndex = static_cast<size_t>(AllocationCategory::Unknown);
        for (const auto& record : hookRecords)
        {
            snapshot.liveBytes += record.size;
            snapshot.liveAllocations += 1u;
            snapshot.categoryBytes[unknownIndex] += record.size;
            snapshot.categoryCounts[unknownIndex] += 1u;
            snapshot.records.push_back(record);
        }
        if (!hookRecords.empty())
            snapshot.totalAllocations += CrtAllocHook::GetRecordedAllocationCount();
    }
    return snapshot;
}

AllocationTotals AllocationTracker::GetLiveTotals()
{
    TrackerState& state = State();
    std::lock_guard lock(state.mutex);
    auto totals = state.liveTotals;
    const auto hookRecords = CollectHookRecords(state.live);
    const auto unknownIndex = static_cast<size_t>(AllocationCategory::Unknown);
    for (const auto& record : hookRecords)
    {
        totals.liveBytes += record.size;
        totals.liveAllocations += 1u;
        totals.categoryBytes[unknownIndex] += record.size;
        totals.categoryCounts[unknownIndex] += 1u;
    }
    return totals;
}

AllocationSnapshotDiff AllocationTracker::DiffSnapshots(
    const AllocationSnapshot& older,
    const AllocationSnapshot& newer)
{
    AllocationSnapshotDiff diff;
    diff.liveBytesDelta = static_cast<int64_t>(newer.liveBytes) - static_cast<int64_t>(older.liveBytes);
    diff.liveAllocationsDelta = static_cast<int64_t>(newer.liveAllocations) -
        static_cast<int64_t>(older.liveAllocations);

    std::unordered_set<void*> olderPointers;
    olderPointers.reserve(older.records.size());
    for (const auto& record : older.records)
        olderPointers.insert(record.pointer);

    std::unordered_set<void*> newerPointers;
    newerPointers.reserve(newer.records.size());
    for (const auto& record : newer.records)
    {
        newerPointers.insert(record.pointer);
        if (olderPointers.find(record.pointer) == olderPointers.end())
        {
            diff.newBytes += record.size;
            diff.newRecords.push_back(record);
        }
    }
    for (const auto& record : older.records)
    {
        if (newerPointers.find(record.pointer) == newerPointers.end())
        {
            diff.freedBytes += record.size;
            diff.freedRecords.push_back(record);
        }
    }

    const auto sortBySizeDesc = [](const AllocationRecord& left, const AllocationRecord& right) {
        return left.size > right.size;
    };
    std::sort(diff.newRecords.begin(), diff.newRecords.end(), sortBySizeDesc);
    std::sort(diff.freedRecords.begin(), diff.freedRecords.end(), sortBySizeDesc);

    for (size_t index = 0u; index < static_cast<size_t>(AllocationCategory::Count); ++index)
    {
        const int64_t bytesDelta = static_cast<int64_t>(newer.categoryBytes[index]) -
            static_cast<int64_t>(older.categoryBytes[index]);
        const int64_t countDelta = static_cast<int64_t>(newer.categoryCounts[index]) -
            static_cast<int64_t>(older.categoryCounts[index]);
        if (bytesDelta != 0 || countDelta != 0)
        {
            AllocationCategoryDelta entry;
            entry.category = static_cast<AllocationCategory>(index);
            entry.bytesDelta = bytesDelta;
            entry.countDelta = countDelta;
            diff.categories.push_back(entry);
        }
    }
    return diff;
}

void AllocationTracker::SubmitAllocationCounters()
{
    if (!Profiler::IsEnabled())
        return;

    const AllocationTotals totals = GetLiveTotals();
    Profiler::SubmitCounter(
        "Tracked Live Bytes", "Memory", static_cast<double>(totals.liveBytes));
    Profiler::SubmitCounter(
        "Tracked Live Allocations", "Memory", static_cast<double>(totals.liveAllocations));
    for (size_t index = 0u; index < static_cast<size_t>(AllocationCategory::Count); ++index)
    {
        if (totals.categoryCounts[index] == 0u)
            continue;
        const std::string name = std::string("Tracked ") +
            AllocationCategoryName(static_cast<AllocationCategory>(index)) + " Bytes";
        Profiler::SubmitCounter(
            name, "Memory", static_cast<double>(totals.categoryBytes[index]));
    }
    size_t trackedObjectCount = 0u;
    {
        TrackerState& state = State();
        std::lock_guard lock(state.mutex);
        trackedObjectCount = state.objects.size();
    }
    Profiler::SubmitCounter(
        "Tracked Object Count", "Memory", static_cast<double>(trackedObjectCount));
}

bool AllocationTracker::WriteCoverageReport(const std::string& outputPath)
{
    if (outputPath.empty())
        return false;
    const auto snapshot = CaptureSnapshot();
    const auto objects = CaptureTrackedObjects();

    std::ofstream stream(outputPath, std::ios::out | std::ios::trunc);
    if (!stream)
        return false;

    const size_t unknownIndex = static_cast<size_t>(AllocationCategory::Unknown);
    const double unknownShare = snapshot.liveBytes != 0u
        ? 100.0 * static_cast<double>(snapshot.categoryBytes[unknownIndex]) /
            static_cast<double>(snapshot.liveBytes)
        : 0.0;

    stream << "liveBytes=" << snapshot.liveBytes << "\n";
    stream << "liveAllocations=" << snapshot.liveAllocations << "\n";
    stream << "unknownSharePercent=" << unknownShare << "\n";
    stream << "crtHookEnabled=" << (CrtAllocHook::IsInstalled() ? 1 : 0) << "\n";
    stream << "trackedObjects=" << objects.size() << "\n";
    stream << "\n[category] bytes allocations sharePercent\n";
    for (size_t index = 0u; index < static_cast<size_t>(AllocationCategory::Count); ++index)
    {
        if (snapshot.categoryBytes[index] == 0u)
            continue;
        const double share = snapshot.liveBytes != 0u
            ? 100.0 * static_cast<double>(snapshot.categoryBytes[index]) /
                static_cast<double>(snapshot.liveBytes)
            : 0.0;
        stream << AllocationCategoryName(static_cast<AllocationCategory>(index)) << ' '
               << snapshot.categoryBytes[index] << ' '
               << snapshot.categoryCounts[index] << ' '
               << share << "\n";
    }

    std::vector<AllocationRecord> largest = snapshot.records;
    std::sort(largest.begin(), largest.end(),
        [](const AllocationRecord& left, const AllocationRecord& right) {
            return left.size > right.size;
        });
    stream << "\n[largestSites] bytes category tag\n";
    for (size_t index = 0u; index < largest.size() && index < 40u; ++index)
    {
        stream << largest[index].size << ' '
               << AllocationCategoryName(largest[index].category) << ' '
               << (largest[index].tag.empty() ? "<untagged>" : largest[index].tag) << "\n";
    }

    std::vector<std::pair<std::string, std::pair<size_t, uint64_t>>> typeGroups;
    for (const auto& record : objects)
    {
        auto found = std::find_if(typeGroups.begin(), typeGroups.end(),
            [&record](const auto& entry) { return entry.first == record.typeName; });
        if (found == typeGroups.end())
        {
            typeGroups.push_back({record.typeName, {1u, record.size}});
            continue;
        }
        found->second.first += 1u;
        found->second.second += record.size;
    }
    std::sort(typeGroups.begin(), typeGroups.end(),
        [](const auto& left, const auto& right) { return left.second.second > right.second.second; });
    stream << "\n[objectTypes] count bytes type\n";
    for (size_t index = 0u; index < typeGroups.size() && index < 40u; ++index)
    {
        stream << typeGroups[index].second.first << ' '
               << typeGroups[index].second.second << ' '
               << typeGroups[index].first << "\n";
    }
    return true;
}

void AllocationTracker::ResetForTesting()
{
    TrackerState& state = State();
    std::lock_guard lock(state.mutex);
    state.live.clear();
    state.liveTotals = {};
    state.objects.clear();
    state.nextSequence = 1u;
    state.nextObjectSequence = 1u;
    state.nextSnapshotSequence = 1u;
    state.totalAllocations = 0u;
    state.totalFrees = 0u;
    state.totalAllocatedBytes = 0u;
}
}
