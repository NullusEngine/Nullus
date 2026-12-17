#pragma once

#include "BaseDef.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace NLS::Base
{
// One allocation observed by the Debug CRT hook (pointer/size/sequence plus
// the CRT-reported source file/line of the allocation site).
struct NLS_BASE_API CrtAllocRecord
{
    void* pointer = nullptr;
    size_t size = 0u;
    uint64_t sequence = 0u;
    uint32_t threadId = 0u;
    const char* fileName = nullptr;
    uint32_t line = 0u;
    int blockType = 0;
};

// Debug-CRT allocation hook: counts every CRT heap allocation (malloc /
// operator new / realloc) after installation and, on CopyLiveRecords,
// walks the debug heap block list back to the install checkpoint so
// CaptureSnapshot/GetLiveTotals can merge legacy/third-party allocations
// that do not route through UnifiedMemory. This is the "full coverage"
// safety net under the explicit tracking system: opt-in via the
// NLS_TRACK_ALLOCATIONS environment variable (InstallIfRequested) or
// explicit Install() calls, Debug CRT builds only; no-ops elsewhere.
//
// The hook fires before allocation with a null user pointer, so it tracks
// request numbers only; live user pointers are resolved by walking the
// heap block list at snapshot time and validating each candidate with
// _CrtIsMemoryBlock. The block header carries no thread id (reported as
// 0). The walk is not taken under the CRT heap lock, so snapshots are a
// diagnostic approximation while other threads allocate.
class NLS_BASE_API CrtAllocHook final
{
public:
    static bool InstallIfRequested();
    static bool Install();
    static void Uninstall();
    static bool IsInstalled();

    [[nodiscard]] static std::vector<CrtAllocRecord> CopyLiveRecords();
    [[nodiscard]] static uint64_t GetRecordedAllocationCount();
    [[nodiscard]] static uint64_t GetDroppedCount();

    // Logs live-record count/bytes and the top allocation sites by live
    // bytes (called from Editor/Game shutdown while still installed).
    static void LogLiveRecordsSummary();

    static void ResetForTesting();
};
}
