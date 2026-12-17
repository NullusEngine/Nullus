#pragma once

#include "Profiling/ProfilerFrameAnalysis.h"

#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace NLS::Editor
{
/// @brief Compact measurements retained for the shared module chart viewport.
struct ProfilerChartSample
{
    int64_t index = -1;
    std::optional<double> cpuMs;
    std::optional<double> gpuMs;
    std::optional<double> longestMs;
    // A thread contributes only the union of its recorded intervals. Parallel threads can exceed wall time.
    std::map<Base::ProfilerThreadRole, double> threadTimeMs;
    std::map<std::string, std::map<std::string, double>> counters;

    /**
     * @brief Summarizes a completed frame without retaining its call stacks or resource references.
     * @param frameIndex Absolute frame number.
     * @param frame CPU scopes and named counters.
     * @param gpu GPU intervals resolved by the backend.
     * @param threadBusyUs Optional per-thread durations, in microseconds, for the timeline.
     * @return Measurements in milliseconds and raw counter units.
     */
    static ProfilerChartSample Measure(int64_t frameIndex, const Base::ProfilerFrameSample& frame,
                                       std::span<const Base::ProfilerSpanSample> gpu, std::map<std::string, int64_t>* threadBusyUs = nullptr);
};

/// @brief A frame summary borrowed for the duration of one chart update.
using ProfilerChartReference = std::reference_wrapper<const ProfilerChartSample>;

/// @brief One plotted metric with a gap for each missing measurement.
struct ProfilerChartSeries
{
    std::string name;
    std::string unit;
    std::vector<std::optional<double>> values;
    double low = 0;
    double high = 0;

    /**
     * @brief Resolves a single metric across the entire retained history.
     * @param history Retained frame summaries in capture order.
     * @param moduleId Registered module identifier.
     * @param category Counter category for a counter-based module.
     * @param preferred Counter selected in the module details.
     * @return Ordered measurements and the range for drawing a zero baseline.
     */
    static ProfilerChartSeries Build(std::span<const ProfilerChartReference> history, const std::string& moduleId,
                                     const std::string& category, const std::string& preferred);
};
} // namespace NLS::Editor
