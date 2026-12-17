#pragma once

#include "BaseDef.h"
#include "Profiling/ProfilerCallStack.h"

#include <cstdint>
#include <string>
#include <vector>

namespace NLS::Base
{
// Role a thread declares when it registers its profiler name: Main Thread, Render Thread,
// Job threads, Scripting threads and loading workers. Classification by name is the
// fallback for threads that only registered a name.
enum class ProfilerThreadRole : uint8_t
{
    Unknown = 0u,
    Main,
    Render,
    Job,
    Scripting,
    Loading,
    Other
};

[[nodiscard]] NLS_BASE_API ProfilerThreadRole ClassifyProfilerThreadRole(const std::string& threadName);
[[nodiscard]] NLS_BASE_API const char* ProfilerThreadRoleName(ProfilerThreadRole role);

// One named numeric value submitted for a frame (draw calls, batches, triangles,
// One named numeric value submitted for a frame (draw calls, batches, triangles, custom
// subsystem gauges). Category groups series into Render, Scripts, Physics and so on.
struct NLS_BASE_API ProfilerCounterSample
{
    std::string name;
    std::string category;
    double value = 0.0;
};

// One recorded CPU scope instance. This is the analysis-facing shape of a scope:
// the editor timeline destination fills it from ProfilerScopeEvent begin/end calls,
// and every aggregate below is derived from these samples alone so the numbers a
// panel shows can be unit-tested without a window, a GPU, or a running editor.
struct NLS_BASE_API ProfilerSpanSample
{
    std::string name;
    std::string sourceFunction;
    std::string threadName;
    ProfilerThreadRole threadRole = ProfilerThreadRole::Unknown;
    uint32_t depth = 0u;
    int64_t startUs = 0;
    int64_t endUs = 0;
    // Deep Profile stack captured at scope entry; empty unless Deep Profile
    // was enabled while the frame was recorded.
    std::vector<ProfilerStackFrame> callStack;

    [[nodiscard]] int64_t DurationUs() const { return endUs > startUs ? endUs - startUs : 0; }
};

// A producer->consumer handoff between threads: the producing thread finished the named
// work, the consuming thread picked it up.
struct NLS_BASE_API ProfilerFlowSample
{
    std::string name;
    std::string fromThread;
    std::string toThread;
    int64_t timestampUs = 0;
};

struct NLS_BASE_API ProfilerFrameSample
{
    std::vector<ProfilerSpanSample> spans;
    std::vector<ProfilerCounterSample> counters;
    std::vector<ProfilerFlowSample> flows;
};

// Per-instance enrichment: which span encloses this one, and how much of its
// duration is its own (duration minus direct children). Indices refer to
// ProfilerFrameSample::spans in the caller's original order.
struct NLS_BASE_API ProfilerSpanInstance
{
    int32_t parentIndex = -1;
    int64_t selfUs = 0;
};

// Wall-clock span of a frame: latest end minus earliest start over all threads.
[[nodiscard]] NLS_BASE_API int64_t ProfilerFrameDurationUs(const ProfilerFrameSample& frame);

// Reconstructs the scope tree of one frame. Spans are ordered by start time
// (parents first at equal starts); a span's parent is the nearest enclosing
// span of smaller depth on the same thread. Self time is the instance duration
// minus the durations of its direct children, clamped at zero.
[[nodiscard]] NLS_BASE_API std::vector<ProfilerSpanInstance> BuildProfilerSpanInstances(
    const ProfilerFrameSample& frame);

// One row of the flat, name-aggregated view: every instance of a name contributes its
// total (inclusive) and self time, so nested same-name scopes count at each level.
struct NLS_BASE_API ProfilerAggregatedEntry
{
    std::string name;
    int64_t totalUs = 0;
    int64_t selfUs = 0;
    int64_t maxUs = 0;
    uint64_t calls = 0u;
    uint64_t threadCount = 0u;
};

// Sorted by totalUs descending, then name ascending.
[[nodiscard]] NLS_BASE_API std::vector<ProfilerAggregatedEntry> AggregateProfilerSpansByName(
    const ProfilerFrameSample& frame);

// One row of the hierarchy view (Name, Total %, Self %, Calls, Total ms, Self ms for the CPU
// module): instances are aggregated by their full parent path within one thread, percents
// are relative to that thread's wall-clock frame duration.
struct NLS_BASE_API ProfilerHierarchyEntry
{
    std::string name;
    std::string threadName;
    // Ancestor names from the thread root down to (and including) this row,
    // joined with '/'. Stable identity used for selection across frames.
    std::string path;
    uint32_t depth = 0u;
    int64_t totalUs = 0;
    int64_t selfUs = 0;
    uint64_t calls = 0u;
    double totalPercent = 0.0;
    double selfPercent = 0.0;
};

enum class ProfilerHierarchySort : uint8_t
{
    Total = 0u,
    Self,
    Calls,
    Name
};

// Depth-first rows; siblings are ordered by the requested sort column
// (Total descending by default, matching the hierarchy view's default sort).
[[nodiscard]] NLS_BASE_API std::vector<ProfilerHierarchyEntry> BuildProfilerHierarchy(
    const ProfilerFrameSample& frame,
    ProfilerHierarchySort sort = ProfilerHierarchySort::Total,
    bool ascending = false);

// One unaggregated span instance in timeline order, for the Raw Hierarchy view.
struct NLS_BASE_API ProfilerRawEntry
{
    size_t spanIndex = 0u;
    std::string name;
    std::string threadName;
    ProfilerThreadRole threadRole = ProfilerThreadRole::Unknown;
    std::string path;
    uint32_t depth = 0u;
    int64_t startOffsetUs = 0;
    int64_t durationUs = 0;
    int64_t selfUs = 0;
};

[[nodiscard]] NLS_BASE_API std::vector<ProfilerRawEntry> BuildProfilerRawHierarchy(
    const ProfilerFrameSample& frame);

// Inverted (bottom-up) hierarchy: roots are leaf sample names, children are
// their callers. Entry shape matches ProfilerHierarchyEntry, with path built
// leaf-first ("Leaf/Caller/Root") and depth counting distance from the leaf.
[[nodiscard]] NLS_BASE_API std::vector<ProfilerHierarchyEntry> BuildInvertedHierarchy(
    const ProfilerFrameSample& frame);

// Name aggregates merged over several frames (the Bottlenecks top-markers
// table). Spans from different frames never contain each other because frame
// timestamps are monotonic, so self times stay per-frame correct.
[[nodiscard]] NLS_BASE_API std::vector<ProfilerAggregatedEntry> AggregateProfilerSpansByNameRange(
    const std::vector<ProfilerFrameSample>& frames);

// Name aggregates over the parts of spans overlapping [startUs, endUs]
// (clipped durations), for the timeline rectangle-selection summary.
[[nodiscard]] NLS_BASE_API std::vector<ProfilerAggregatedEntry> AggregateProfilerSpansInTimeRange(
    const ProfilerFrameSample& frame, int64_t startUs, int64_t endUs);

struct NLS_BASE_API ProfilerFrameBottleneckSample
{
    int64_t frameDurationUs = 0;
    // Sum of root-span durations on Main-role threads, capped at the frame wall.
    int64_t mainThreadBusyUs = 0;
    double mainThreadUtilization = 0.0;
    int64_t slowestSpanUs = 0;
    std::string slowestSpanName;
};

[[nodiscard]] NLS_BASE_API ProfilerFrameBottleneckSample ComputeProfilerFrameBottleneck(
    const ProfilerFrameSample& frame);

struct NLS_BASE_API ProfilerBoxPlotStats
{
    size_t count = 0u;
    int64_t minUs = 0;
    int64_t q1Us = 0;
    int64_t medianUs = 0;
    int64_t q3Us = 0;
    int64_t maxUs = 0;
    double meanUs = 0.0;
};

[[nodiscard]] NLS_BASE_API ProfilerBoxPlotStats ComputeProfilerBoxPlotStats(std::vector<int64_t> valuesUs);

struct NLS_BASE_API ProfilerRangeSummary
{
    size_t frameCount = 0u;
    int64_t averageUs = 0;
    int64_t maxUs = 0;
    // Ordinal of the slowest frame inside the input vector (not an absolute index).
    size_t slowestFrameOrdinal = 0u;
};

[[nodiscard]] NLS_BASE_API ProfilerRangeSummary ComputeProfilerRangeSummary(
    const std::vector<ProfilerFrameSample>& frames);

// Case-insensitive substring match used by the profiler search field.
// An empty search matches every name.
[[nodiscard]] NLS_BASE_API bool ProfilerNameMatchesSearch(const std::string& name, const std::string& search);

// Details for one selected span instance: this instance, all instances of the name on its
// thread, and all instances of the name in the frame.
struct NLS_BASE_API ProfilerSpanSelectionDetails
{
    bool valid = false;
    std::string name;
    std::string sourceFunction;
    std::string threadName;
    uint32_t depth = 0u;
    int64_t startOffsetUs = 0;
    int64_t durationUs = 0;
    int64_t selfUs = 0;
    int64_t totalOnThreadUs = 0;
    uint64_t instancesOnThread = 0u;
    int64_t totalInFrameUs = 0;
    uint64_t instancesInFrame = 0u;
    int64_t frameDurationUs = 0;
};

[[nodiscard]] NLS_BASE_API ProfilerSpanSelectionDetails GetProfilerSpanSelectionDetails(
    const ProfilerFrameSample& frame, size_t spanIndex);
}
