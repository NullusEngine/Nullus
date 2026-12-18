#include "Profiling/ProfilerFrameAnalysis.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace NLS::Base
{
namespace
{
bool ContainsInterval(const ProfilerSpanSample& outer, const ProfilerSpanSample& inner)
{
    return outer.startUs <= inner.startUs && inner.endUs <= outer.endUs;
}

std::string Lowered(const std::string& value)
{
    std::string lowered = value;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lowered;
}

bool NameContains(const std::string& lowered, const char* needle)
{
    return lowered.find(needle) != std::string::npos;
}
}

ProfilerThreadRole ClassifyProfilerThreadRole(const std::string& threadName)
{
    if (threadName.empty() || threadName.rfind("Thread ", 0) == 0)
        return ProfilerThreadRole::Unknown;
    const std::string lowered = Lowered(threadName);
    if (NameContains(lowered, "main"))
        return ProfilerThreadRole::Main;
    if (NameContains(lowered, "render") || NameContains(lowered, "rhi"))
        return ProfilerThreadRole::Render;
    if (NameContains(lowered, "job"))
        return ProfilerThreadRole::Job;
    if (NameContains(lowered, "script"))
        return ProfilerThreadRole::Scripting;
    if (NameContains(lowered, "loading") || NameContains(lowered, "import") ||
        NameContains(lowered, "worker") || NameContains(lowered, "asset"))
        return ProfilerThreadRole::Loading;
    return ProfilerThreadRole::Other;
}

const char* ProfilerThreadRoleName(const ProfilerThreadRole role)
{
    switch (role)
    {
    case ProfilerThreadRole::Main: return "Main Thread";
    case ProfilerThreadRole::Render: return "Render Thread";
    case ProfilerThreadRole::Job: return "Job Threads";
    case ProfilerThreadRole::Scripting: return "Scripting Threads";
    case ProfilerThreadRole::Loading: return "Loading Threads";
    case ProfilerThreadRole::Other: return "Other Threads";
    case ProfilerThreadRole::Unknown: return "Other Threads";
    }
    return "Other Threads";
}

namespace
{

int64_t ThreadDurationUs(const ProfilerFrameSample& frame, const std::string& threadName)
{
    int64_t earliest = 0;
    int64_t latest = 0;
    bool seen = false;
    for (const auto& span : frame.spans)
    {
        if (span.threadName != threadName)
            continue;
        if (!seen)
        {
            earliest = span.startUs;
            latest = span.endUs;
            seen = true;
        }
        else
        {
            earliest = (std::min)(earliest, span.startUs);
            latest = (std::max)(latest, span.endUs);
        }
    }
    return seen && latest > earliest ? latest - earliest : 0;
}
}

int64_t ProfilerFrameDurationUs(const ProfilerFrameSample& frame)
{
    if (frame.spans.empty())
        return 0;
    int64_t earliest = frame.spans.front().startUs;
    int64_t latest = frame.spans.front().endUs;
    for (const auto& span : frame.spans)
    {
        earliest = (std::min)(earliest, span.startUs);
        latest = (std::max)(latest, span.endUs);
    }
    return latest > earliest ? latest - earliest : 0;
}

std::vector<ProfilerSpanInstance> BuildProfilerSpanInstances(const ProfilerFrameSample& frame)
{
    std::vector<ProfilerSpanInstance> instances(frame.spans.size());
    std::vector<size_t> order(frame.spans.size());
    for (size_t index = 0u; index < order.size(); ++index)
        order[index] = index;
    std::stable_sort(order.begin(), order.end(), [&frame](size_t left, size_t right) {
        const auto& a = frame.spans[left];
        const auto& b = frame.spans[right];
        if (a.startUs != b.startUs)
            return a.startUs < b.startUs;
        if (a.depth != b.depth)
            return a.depth < b.depth;
        return a.endUs > b.endUs;
    });

    // One open stack per thread: scopes recorded on different threads nest
    // independently even when their intervals overlap.
    std::map<std::string, std::vector<size_t>> openByThread;
    std::vector<int64_t> childDuration(frame.spans.size(), 0);
    for (const size_t index : order)
    {
        const auto& span = frame.spans[index];
        auto& stack = openByThread[span.threadName];
        while (!stack.empty())
        {
            const auto& candidate = frame.spans[stack.back()];
            if (candidate.depth < span.depth && ContainsInterval(candidate, span))
                break;
            stack.pop_back();
        }
        if (!stack.empty())
        {
            instances[index].parentIndex = static_cast<int32_t>(stack.back());
            childDuration[stack.back()] += span.DurationUs();
        }
        stack.push_back(index);
    }

    for (size_t index = 0u; index < instances.size(); ++index)
    {
        const int64_t self = frame.spans[index].DurationUs() - childDuration[index];
        instances[index].selfUs = self > 0 ? self : 0;
    }
    return instances;
}

std::vector<ProfilerAggregatedEntry> AggregateProfilerSpansByName(const ProfilerFrameSample& frame)
{
    const auto instances = BuildProfilerSpanInstances(frame);
    std::map<std::string, ProfilerAggregatedEntry> byName;
    std::map<std::string, std::set<std::string>> threadsByName;
    for (size_t index = 0u; index < frame.spans.size(); ++index)
    {
        const auto& span = frame.spans[index];
        auto& entry = byName[span.name];
        entry.name = span.name;
        entry.totalUs += span.DurationUs();
        entry.selfUs += instances[index].selfUs;
        entry.maxUs = (std::max)(entry.maxUs, span.DurationUs());
        ++entry.calls;
        threadsByName[span.name].insert(span.threadName);
    }

    std::vector<ProfilerAggregatedEntry> entries;
    entries.reserve(byName.size());
    for (auto& [name, entry] : byName)
    {
        entry.threadCount = static_cast<uint64_t>(threadsByName[name].size());
        entries.push_back(std::move(entry));
    }
    std::stable_sort(entries.begin(), entries.end(), [](const ProfilerAggregatedEntry& left, const ProfilerAggregatedEntry& right) {
        if (left.totalUs != right.totalUs)
            return left.totalUs > right.totalUs;
        return left.name < right.name;
    });
    return entries;
}

std::vector<ProfilerHierarchyEntry> BuildProfilerHierarchy(const ProfilerFrameSample& frame,
    const ProfilerHierarchySort sort, const bool ascending)
{
    const auto instances = BuildProfilerSpanInstances(frame);

    struct Node
    {
        ProfilerHierarchyEntry entry;
        std::string parentKey;
        std::vector<size_t> children;
    };
    std::vector<Node> nodes;
    std::map<std::string, size_t> nodeByKey;

    const auto pathOf = [&frame, &instances](size_t index) {
        std::vector<size_t> chain;
        int32_t current = static_cast<int32_t>(index);
        while (current >= 0)
        {
            chain.push_back(static_cast<size_t>(current));
            current = instances[static_cast<size_t>(current)].parentIndex;
        }
        std::string path;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
        {
            if (!path.empty())
                path += '/';
            path += frame.spans[*it].name;
        }
        return path;
    };

    const auto depthOf = [&frame, &instances](size_t index) {
        uint32_t depth = 0u;
        int32_t current = instances[index].parentIndex;
        while (current >= 0)
        {
            ++depth;
            current = instances[static_cast<size_t>(current)].parentIndex;
        }
        return depth;
    };

    for (size_t index = 0u; index < frame.spans.size(); ++index)
    {
        const auto& span = frame.spans[index];
        const std::string path = pathOf(index);
        const std::string key = span.threadName + '\x1f' + path;
        const auto found = nodeByKey.find(key);
        if (found != nodeByKey.end())
        {
            auto& entry = nodes[found->second].entry;
            entry.totalUs += span.DurationUs();
            entry.selfUs += instances[index].selfUs;
            ++entry.calls;
            continue;
        }

        Node node;
        node.entry.name = span.name;
        node.entry.threadName = span.threadName;
        node.entry.path = path;
        node.entry.depth = depthOf(index);
        node.entry.totalUs = span.DurationUs();
        node.entry.selfUs = instances[index].selfUs;
        node.entry.calls = 1u;
        const int32_t parent = instances[index].parentIndex;
        if (parent >= 0)
        {
            const std::string parentPath = pathOf(static_cast<size_t>(parent));
            node.parentKey = span.threadName + '\x1f' + parentPath;
        }
        nodeByKey[key] = nodes.size();
        nodes.push_back(std::move(node));
    }

    // Children of a row keep first-appearance order except for the total-time
    // ordering applied when rows are emitted below.
    for (size_t index = 0u; index < nodes.size(); ++index)
    {
        if (!nodes[index].parentKey.empty())
        {
            const auto parent = nodeByKey.find(nodes[index].parentKey);
            if (parent != nodeByKey.end())
                nodes[parent->second].children.push_back(index);
        }
    }

    std::map<std::string, int64_t> threadDurations;
    for (auto& node : nodes)
    {
        if (!threadDurations.contains(node.entry.threadName))
            threadDurations[node.entry.threadName] = ThreadDurationUs(frame, node.entry.threadName);
        const int64_t duration = threadDurations[node.entry.threadName];
        node.entry.totalPercent =
            duration > 0 ? static_cast<double>(node.entry.totalUs) * 100.0 / static_cast<double>(duration) : 0.0;
        node.entry.selfPercent =
            duration > 0 ? static_cast<double>(node.entry.selfUs) * 100.0 / static_cast<double>(duration) : 0.0;
    }

    std::vector<ProfilerHierarchyEntry> rows;
    std::function<void(size_t)> emit;
    emit = [&](size_t index) {
        rows.push_back(nodes[index].entry);
        auto& children = nodes[index].children;
        std::stable_sort(children.begin(), children.end(), [&nodes, sort, ascending](size_t left, size_t right) {
            const auto& a = nodes[left].entry;
            const auto& b = nodes[right].entry;
            switch (sort)
            {
            case ProfilerHierarchySort::Self:
                return ascending ? a.selfUs < b.selfUs : a.selfUs > b.selfUs;
            case ProfilerHierarchySort::Calls:
                return ascending ? a.calls < b.calls : a.calls > b.calls;
            case ProfilerHierarchySort::Name:
                return ascending ? a.name < b.name : a.name > b.name;
            case ProfilerHierarchySort::Total:
            default:
                return ascending ? a.totalUs < b.totalUs : a.totalUs > b.totalUs;
            }
        });
        for (const size_t child : children)
            emit(child);
    };
    for (size_t index = 0u; index < nodes.size(); ++index)
    {
        if (nodes[index].parentKey.empty())
            emit(index);
    }
    return rows;
}

std::vector<ProfilerRawEntry> BuildProfilerRawHierarchy(const ProfilerFrameSample& frame)
{
    const auto instances = BuildProfilerSpanInstances(frame);
    int64_t frameStart = 0;
    if (!frame.spans.empty())
    {
        frameStart = frame.spans.front().startUs;
        for (const auto& span : frame.spans)
            frameStart = (std::min)(frameStart, span.startUs);
    }

    std::vector<size_t> order(frame.spans.size());
    for (size_t index = 0u; index < order.size(); ++index)
        order[index] = index;
    std::stable_sort(order.begin(), order.end(), [&frame](size_t left, size_t right) {
        const auto& a = frame.spans[left];
        const auto& b = frame.spans[right];
        if (a.startUs != b.startUs)
            return a.startUs < b.startUs;
        if (a.depth != b.depth)
            return a.depth < b.depth;
        return a.endUs > b.endUs;
    });

    std::vector<ProfilerRawEntry> rows;
    rows.reserve(order.size());
    for (const size_t index : order)
    {
        const auto& span = frame.spans[index];
        ProfilerRawEntry row;
        row.spanIndex = index;
        row.name = span.name;
        row.threadName = span.threadName;
        row.threadRole = span.threadRole != ProfilerThreadRole::Unknown
            ? span.threadRole
            : ClassifyProfilerThreadRole(span.threadName);
        row.durationUs = span.DurationUs();
        row.selfUs = instances[index].selfUs;
        row.startOffsetUs = span.startUs >= frameStart ? span.startUs - frameStart : 0;

        std::vector<size_t> chain;
        int32_t current = static_cast<int32_t>(index);
        while (current >= 0)
        {
            chain.push_back(static_cast<size_t>(current));
            current = instances[static_cast<size_t>(current)].parentIndex;
        }
        row.depth = chain.empty() ? 0u : static_cast<uint32_t>(chain.size() - 1u);
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
        {
            if (!row.path.empty())
                row.path += '/';
            row.path += frame.spans[*it].name;
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<ProfilerHierarchyEntry> BuildInvertedHierarchy(const ProfilerFrameSample& frame)
{
    const auto instances = BuildProfilerSpanInstances(frame);

    struct Node
    {
        ProfilerHierarchyEntry entry;
        std::string parentKey;
        std::vector<size_t> children;
    };
    std::vector<Node> nodes;
    std::map<std::string, size_t> nodeByKey;

    for (size_t index = 0u; index < frame.spans.size(); ++index)
    {
        const auto& span = frame.spans[index];
        // Root-to-leaf chain of names for this instance.
        std::vector<std::string> chain;
        int32_t current = static_cast<int32_t>(index);
        while (current >= 0)
        {
            chain.push_back(frame.spans[static_cast<size_t>(current)].name);
            current = instances[static_cast<size_t>(current)].parentIndex;
        }
        // chain is leaf-first already: prefixes of it are the inverted path.
        std::string prefix;
        for (size_t level = 0u; level < chain.size(); ++level)
        {
            if (!prefix.empty())
                prefix += '/';
            prefix += chain[level];
            const std::string key = span.threadName + '\x1f' + prefix;
            const auto found = nodeByKey.find(key);
            if (found != nodeByKey.end())
            {
                auto& entry = nodes[found->second].entry;
                // Every instance contributes to each node on its inverted path;
                // self time lands only on the deepest node (the root caller).
                entry.totalUs += span.DurationUs();
                ++entry.calls;
                if (level == chain.size() - 1u)
                    entry.selfUs += instances[index].selfUs;
                continue;
            }

            Node node;
            node.entry.name = chain[level];
            node.entry.threadName = span.threadName;
            node.entry.path = prefix;
            node.entry.depth = static_cast<uint32_t>(level);
            node.entry.totalUs = span.DurationUs();
            node.entry.calls = 1u;
            if (level == chain.size() - 1u)
                node.entry.selfUs = instances[index].selfUs;
            if (level > 0u)
            {
                std::string parentPath;
                for (size_t parentLevel = 0u; parentLevel < level; ++parentLevel)
                {
                    if (!parentPath.empty())
                        parentPath += '/';
                    parentPath += chain[parentLevel];
                }
                node.parentKey = span.threadName + '\x1f' + parentPath;
            }
            nodeByKey[key] = nodes.size();
            nodes.push_back(std::move(node));
        }
    }

    for (size_t index = 0u; index < nodes.size(); ++index)
    {
        if (!nodes[index].parentKey.empty())
        {
            const auto parent = nodeByKey.find(nodes[index].parentKey);
            if (parent != nodeByKey.end())
                nodes[parent->second].children.push_back(index);
        }
    }

    std::map<std::string, int64_t> threadDurations;
    for (auto& node : nodes)
    {
        if (!threadDurations.contains(node.entry.threadName))
            threadDurations[node.entry.threadName] = ThreadDurationUs(frame, node.entry.threadName);
        const int64_t duration = threadDurations[node.entry.threadName];
        node.entry.totalPercent =
            duration > 0 ? static_cast<double>(node.entry.totalUs) * 100.0 / static_cast<double>(duration) : 0.0;
        node.entry.selfPercent =
            duration > 0 ? static_cast<double>(node.entry.selfUs) * 100.0 / static_cast<double>(duration) : 0.0;
    }

    std::vector<ProfilerHierarchyEntry> rows;
    std::function<void(size_t)> emit;
    emit = [&](size_t index) {
        rows.push_back(nodes[index].entry);
        auto& children = nodes[index].children;
        std::stable_sort(children.begin(), children.end(), [&nodes](size_t left, size_t right) {
            return nodes[left].entry.totalUs > nodes[right].entry.totalUs;
        });
        for (const size_t child : children)
            emit(child);
    };
    for (size_t index = 0u; index < nodes.size(); ++index)
    {
        if (nodes[index].parentKey.empty())
            emit(index);
    }
    return rows;
}

std::vector<ProfilerAggregatedEntry> AggregateProfilerSpansByNameRange(
    const std::vector<ProfilerFrameSample>& frames)
{
    ProfilerFrameSample merged;
    size_t totalSpans = 0u;
    for (const auto& frame : frames)
        totalSpans += frame.spans.size();
    merged.spans.reserve(totalSpans);
    for (const auto& frame : frames)
        merged.spans.insert(merged.spans.end(), frame.spans.begin(), frame.spans.end());
    return AggregateProfilerSpansByName(merged);
}

namespace
{
ProfilerThreadRole EffectiveRole(const ProfilerSpanSample& span)
{
    return span.threadRole != ProfilerThreadRole::Unknown
        ? span.threadRole
        : ClassifyProfilerThreadRole(span.threadName);
}
}

std::vector<ProfilerAggregatedEntry> AggregateProfilerSpansInTimeRange(
    const ProfilerFrameSample& frame, const int64_t startUs, const int64_t endUs)
{
    ProfilerFrameSample clipped;
    clipped.spans.reserve(frame.spans.size());
    for (const auto& span : frame.spans)
    {
        ProfilerSpanSample copy = span;
        copy.startUs = (std::max)(span.startUs, startUs);
        copy.endUs = (std::min)(span.endUs, endUs);
        if (copy.endUs > copy.startUs)
            clipped.spans.push_back(std::move(copy));
    }
    return AggregateProfilerSpansByName(clipped);
}

ProfilerFrameBottleneckSample ComputeProfilerFrameBottleneck(const ProfilerFrameSample& frame)
{
    ProfilerFrameBottleneckSample result;
    result.frameDurationUs = ProfilerFrameDurationUs(frame);
    const auto instances = BuildProfilerSpanInstances(frame);

    int64_t busy = 0;
    for (size_t index = 0u; index < frame.spans.size(); ++index)
    {
        const auto& span = frame.spans[index];
        if (EffectiveRole(span) == ProfilerThreadRole::Main && instances[index].parentIndex < 0)
            busy += span.DurationUs();
        if (span.DurationUs() > result.slowestSpanUs)
        {
            result.slowestSpanUs = span.DurationUs();
            result.slowestSpanName = span.name;
        }
    }
    result.mainThreadBusyUs = (std::min)(busy, result.frameDurationUs);
    result.mainThreadUtilization = result.frameDurationUs > 0
        ? static_cast<double>(result.mainThreadBusyUs) / static_cast<double>(result.frameDurationUs)
        : 0.0;
    return result;
}

ProfilerBoxPlotStats ComputeProfilerBoxPlotStats(std::vector<int64_t> valuesUs)
{
    ProfilerBoxPlotStats stats;
    if (valuesUs.empty())
        return stats;
    std::sort(valuesUs.begin(), valuesUs.end());
    stats.count = valuesUs.size();
    stats.minUs = valuesUs.front();
    stats.maxUs = valuesUs.back();
    double sum = 0.0;
    for (const int64_t value : valuesUs)
        sum += static_cast<double>(value);
    stats.meanUs = sum / static_cast<double>(valuesUs.size());

    const auto percentile = [&valuesUs](const double fraction) {
        const double position = fraction * static_cast<double>(valuesUs.size() - 1u);
        const size_t lower = static_cast<size_t>(std::floor(position));
        const size_t upper = static_cast<size_t>(std::ceil(position));
        if (lower == upper)
            return valuesUs[lower];
        const double blend = position - static_cast<double>(lower);
        return static_cast<int64_t>(static_cast<double>(valuesUs[lower]) * (1.0 - blend) +
            static_cast<double>(valuesUs[upper]) * blend);
    };
    stats.q1Us = percentile(0.25);
    stats.medianUs = percentile(0.5);
    stats.q3Us = percentile(0.75);
    return stats;
}

ProfilerRangeSummary ComputeProfilerRangeSummary(const std::vector<ProfilerFrameSample>& frames)
{
    ProfilerRangeSummary summary;
    summary.frameCount = frames.size();
    int64_t sum = 0;
    for (size_t index = 0u; index < frames.size(); ++index)
    {
        const int64_t duration = ProfilerFrameDurationUs(frames[index]);
        sum += duration;
        if (index == 0u || duration > summary.maxUs)
        {
            summary.maxUs = duration;
            summary.slowestFrameOrdinal = index;
        }
    }
    summary.averageUs = frames.empty() ? 0 : sum / static_cast<int64_t>(frames.size());
    return summary;
}

bool ProfilerNameMatchesSearch(const std::string& name, const std::string& search)
{
    if (search.empty())
        return true;
    return Lowered(name).find(Lowered(search)) != std::string::npos;
}

ProfilerSpanSelectionDetails GetProfilerSpanSelectionDetails(const ProfilerFrameSample& frame, const size_t spanIndex)
{
    ProfilerSpanSelectionDetails details;
    if (spanIndex >= frame.spans.size())
        return details;
    const auto instances = BuildProfilerSpanInstances(frame);
    const auto& span = frame.spans[spanIndex];

    details.valid = true;
    details.name = span.name;
    details.sourceFunction = span.sourceFunction;
    details.threadName = span.threadName;
    details.depth = span.depth;
    details.durationUs = span.DurationUs();
    details.selfUs = instances[spanIndex].selfUs;
    details.frameDurationUs = ProfilerFrameDurationUs(frame);

    int64_t earliest = details.frameDurationUs > 0 ? frame.spans.front().startUs : span.startUs;
    for (const auto& candidate : frame.spans)
        earliest = (std::min)(earliest, candidate.startUs);
    details.startOffsetUs = span.startUs >= earliest ? span.startUs - earliest : 0;

    for (size_t index = 0u; index < frame.spans.size(); ++index)
    {
        const auto& candidate = frame.spans[index];
        if (candidate.name != span.name)
            continue;
        details.totalInFrameUs += candidate.DurationUs();
        ++details.instancesInFrame;
        if (candidate.threadName == span.threadName)
        {
            details.totalOnThreadUs += candidate.DurationUs();
            ++details.instancesOnThread;
        }
    }
    return details;
}
}
