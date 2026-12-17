#pragma once

#include "BaseDef.h"
#include "Profiling/ProfilerFrameAnalysis.h"

#include <string>
#include <string_view>
#include <vector>

namespace NLS::Base
{
struct NLS_BASE_API ProfilerCaptureLoadResult
{
    bool ok = false;
    std::vector<ProfilerFrameSample> frames;
    std::string error;
};

// Parses the Chrome trace JSON subset the editor timeline destination emits:
// complete ("X") scope events, thread_name metadata events, and ProfilerFrame
// marker events that delimit frames. Frame boundaries, thread names, and
// nesting depth are reconstructed from the event stream so a capture saved
// from the Profiler panel can be loaded back into it.
[[nodiscard]] NLS_BASE_API ProfilerCaptureLoadResult ParseChromeTraceCapture(std::string_view json);
}
