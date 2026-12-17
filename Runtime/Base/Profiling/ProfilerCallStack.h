#pragma once

#include "BaseDef.h"

#include <cstdint>
#include <string>
#include <vector>

namespace NLS::Base
{
// One captured stack frame for Deep Profile mode: the raw instruction address plus
// whatever symbolication could recover (module, undecorated symbol, source file/line;
// empty when unavailable).
struct NLS_BASE_API ProfilerStackFrame
{
    uintptr_t address = 0u;
    std::string module;
    std::string symbol;
    std::string file;
    uint32_t line = 0u;
};

// Captures the calling thread's stack synchronously, resolves up to
// maxFrames frames, and drops the first skipFrames of them (use to step
// over profiler-internal frames). Frame 0 of the underlying capture is
// this function's caller, so skipFrames=1 starts at the caller of the
// caller. Returns an empty vector when capture is unavailable.
[[nodiscard]] NLS_BASE_API std::vector<ProfilerStackFrame> CaptureProfilerCallStack(
    uint32_t maxFrames = 32u,
    uint32_t skipFrames = 0u);
}
