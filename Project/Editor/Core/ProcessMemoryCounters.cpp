#include "Core/ProcessMemoryCounters.h"

#include "Profiling/Profiler.h"

#if defined(_WIN32)
#include <Windows.h>
#include <Psapi.h>
#pragma comment(lib, "Psapi.lib")
#endif

namespace NLS::Editor
{
void SubmitProcessMemoryCounters()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS memoryCounters{};
    memoryCounters.cb = sizeof(memoryCounters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &memoryCounters, sizeof(memoryCounters)) == FALSE)
        return;
    Base::Profiler::SubmitCounter(
        "Working Set", "Memory", static_cast<double>(memoryCounters.WorkingSetSize));
    Base::Profiler::SubmitCounter(
        "Private Bytes", "Memory", static_cast<double>(memoryCounters.PagefileUsage));
    Base::Profiler::SubmitCounter(
        "Page Fault Count", "Memory", static_cast<double>(memoryCounters.PageFaultCount));
#endif
}
}
