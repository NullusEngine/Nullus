#include "Profiling/ProfilerCallStack.h"

#include "Debug/StackTrace.h"

#include <algorithm>
#include <utility>

namespace NLS::Base
{
std::vector<ProfilerStackFrame> CaptureProfilerCallStack(uint32_t maxFrames, uint32_t skipFrames)
{
    std::vector<ProfilerStackFrame> result;
    if (maxFrames == 0u)
        return result;

    const auto trace = Debug::StackTrace::Capture();
    if (trace == nullptr || trace->frames.size() <= skipFrames)
        return result;

    const size_t begin = skipFrames;
    const size_t end = std::min(trace->frames.size(), begin + maxFrames);
    std::vector<uintptr_t> slice(trace->frames.begin() + static_cast<std::ptrdiff_t>(begin),
        trace->frames.begin() + static_cast<std::ptrdiff_t>(end));

    const auto resolved = Debug::StackTrace::ResolveFrames(slice);
    result.reserve(resolved.size());
    for (const auto& frame : resolved)
    {
        ProfilerStackFrame entry;
        entry.address = frame.address;
        entry.module = frame.module;
        entry.symbol = frame.symbol;
        entry.file = frame.file;
        entry.line = frame.line;
        result.push_back(std::move(entry));
    }
    return result;
}
}
