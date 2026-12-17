#include "Panels/ProfilerChartSeries.h"

#include <algorithm>
#include <cmath>

namespace NLS::Editor
{
ProfilerChartSample ProfilerChartSample::Measure(const int64_t frameIndex, const Base::ProfilerFrameSample& frame,
                                                 const std::span<const Base::ProfilerSpanSample> gpu, std::map<std::string, int64_t>* threadBusyUs)
{
    ProfilerChartSample sample;
    sample.index = frameIndex;
    if (threadBusyUs)
        threadBusyUs->clear();
    if (!frame.spans.empty())
    {
        sample.cpuMs = Base::ProfilerFrameDurationUs(frame) / 1000.0;
        const auto longest = std::max_element(frame.spans.begin(), frame.spans.end(), [](const auto& a, const auto& b)
                                              { return a.DurationUs() < b.DurationUs(); });
        sample.longestMs = longest->DurationUs() / 1000.0;
        std::vector<const Base::ProfilerSpanSample*> ordered;
        ordered.reserve(frame.spans.size());
        for (const auto& span : frame.spans)
        {
            if (span.endUs > span.startUs)
                ordered.push_back(&span);
        }
        std::sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b)
                  {
            if (a->threadName != b->threadName)
                return a->threadName < b->threadName;
            return a->startUs < b->startUs; });
        const Base::ProfilerSpanSample* previous = nullptr;
        int64_t coveredUntil = 0;
        for (const auto* span : ordered)
        {
            if (!previous || previous->threadName != span->threadName)
                coveredUntil = span->startUs;
            previous = span;
            const auto start = (std::max)(coveredUntil, span->startUs);
            if (span->endUs <= start)
                continue;
            auto role = span->threadRole == Base::ProfilerThreadRole::Unknown ?
                            Base::ClassifyProfilerThreadRole(span->threadName) :
                            span->threadRole;
            if (role == Base::ProfilerThreadRole::Unknown)
                role = Base::ProfilerThreadRole::Other;
            sample.threadTimeMs[role] += static_cast<double>(span->endUs - start) / 1000.0;
            if (threadBusyUs)
                (*threadBusyUs)[span->threadName] += span->endUs - start;
            coveredUntil = span->endUs;
        }
    }
    if (!gpu.empty())
    {
        int64_t start = gpu.front().startUs;
        int64_t end = gpu.front().endUs;
        for (const auto& span : gpu)
        {
            start = (std::min)(start, span.startUs);
            end = (std::max)(end, span.endUs);
        }
        sample.gpuMs = static_cast<double>(end - start) / 1000.0;
    }
    for (const auto& counter : frame.counters)
    {
        if (std::isfinite(counter.value))
            sample.counters[counter.category][counter.name] = counter.value;
    }
    return sample;
}

ProfilerChartSeries ProfilerChartSeries::Build(const std::span<const ProfilerChartReference> history,
                                               const std::string& moduleId, const std::string& category, const std::string& preferred)
{
    struct Metric
    {
        const char* label;
        std::optional<double> ProfilerChartSample::* value;
    };
    static const std::map<std::string, Metric> timings{
        {"cpu", {"CPU window", &ProfilerChartSample::cpuMs}},
        {"gpu", {"GPU window", &ProfilerChartSample::gpuMs}},
        {"bottlenecks", {"Longest scope", &ProfilerChartSample::longestMs}}};
    ProfilerChartSeries series;
    series.values.reserve(history.size());
    const auto metric = timings.find(moduleId);
    const bool stages = moduleId == "fileio";
    const std::string group = stages ? "FileIO" : category;
    if (metric != timings.end())
    {
        series.name = metric->second.label;
        series.unit = " ms";
    }
    else
    {
        if (stages)
            series.unit = " ms";
        for (const ProfilerChartSample& frame : history)
        {
            const auto found = frame.counters.find(group);
            if (found == frame.counters.end())
                continue;
            if (!preferred.empty() && found->second.contains(preferred))
            {
                series.name = preferred;
                break;
            }
            const auto& first = found->second.begin()->first;
            if (series.name.empty() || first < series.name)
                series.name = first;
        }
    }
    for (const ProfilerChartSample& frame : history)
    {
        std::optional<double> value;
        if (metric != timings.end())
            value = frame.*(metric->second.value);
        else if (const auto found = frame.counters.find(group); found != frame.counters.end())
        {
            const auto counter = found->second.find(series.name);
            if (counter != found->second.end())
                value = counter->second;
        }
        series.values.push_back(value);
        if (value)
        {
            series.low = (std::min)(series.low, *value);
            series.high = (std::max)(series.high, *value);
        }
    }
    return series;
}
} // namespace NLS::Editor
