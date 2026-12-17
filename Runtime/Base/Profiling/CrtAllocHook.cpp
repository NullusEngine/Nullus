#include "Profiling/CrtAllocHook.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <map>
#include <string>

#if defined(_WIN32) && defined(_DEBUG)
#define NLS_CRT_HOOK_AVAILABLE 1
#include <crtdbg.h>
#else
#define NLS_CRT_HOOK_AVAILABLE 0
#endif

#include <Debug/Logger.h>

namespace NLS::Base
{
namespace
{
#if NLS_CRT_HOOK_AVAILABLE
// The allocation hook fires before allocation with a null user pointer, so
// live blocks cannot be keyed by pointer at allocation time. The hook only
// counts post-install allocations (by request number); CopyLiveRecords
// walks the debug heap block list (newest first) from a fresh checkpoint
// head back to the install checkpoint head, deriving each block's user
// pointer from its header and validating it with _CrtIsMemoryBlock.
std::atomic<uint64_t> g_recordedAllocations{0u};
std::atomic<uint64_t> g_droppedRecords{0u};
std::atomic<long> g_lastRequestNumber{0};
std::atomic<bool> g_installed{false};
std::atomic_flag g_snapshotLock = ATOMIC_FLAG_INIT;
_CRT_ALLOC_HOOK g_previousHook = nullptr;
int g_previousDbgFlag = 0;
_CrtMemState g_installCheckpoint{};
long g_installRequestThreshold = 0;

int __cdecl AllocHook(
    const int blockUse,
    void* /*userData*/,
    const size_t /*size*/,
    const int /*blockType*/,
    const long requestNumber,
    const unsigned char* /*fileName*/,
    const int /*lineNumber*/)
{
    if (blockUse == _HOOK_ALLOC || blockUse == _HOOK_REALLOC)
    {
        g_recordedAllocations.fetch_add(1u, std::memory_order_relaxed);
        g_lastRequestNumber.store(requestNumber, std::memory_order_relaxed);
    }
    return 1;
}

struct FlagGuard
{
    explicit FlagGuard(std::atomic_flag& flag) : m_flag(flag)
    {
        while (m_flag.test_and_set(std::memory_order_acquire))
        {
        }
    }
    ~FlagGuard()
    {
        m_flag.clear(std::memory_order_release);
    }
    FlagGuard(const FlagGuard&) = delete;
    FlagGuard& operator=(const FlagGuard&) = delete;

private:
    std::atomic_flag& m_flag;
};

// Mirrors the UCRT debug-heap block header layout only to walk the block
// list and locate the user data that follows the header. Every candidate
// is validated with _CrtIsMemoryBlock (pointer, size and request number
// must all agree), so a layout change degrades to dropped records instead
// of garbage.
struct CrtMemBlockHeaderMirror
{
    void* pBlockHeaderNext;
    void* pBlockHeaderPrev;
    char* szFileName;
    int nLineNumber;
    int nBlockUse;
    size_t nDataSize;
    long lRequestNo;
    unsigned char reserved[4];
};
constexpr size_t kBlockHeaderSize = sizeof(CrtMemBlockHeaderMirror);
constexpr size_t kMaxWalkSteps = size_t{1} << 19u;
#endif // NLS_CRT_HOOK_AVAILABLE
}

bool CrtAllocHook::InstallIfRequested()
{
#if NLS_CRT_HOOK_AVAILABLE
    const char* value = std::getenv("NLS_TRACK_ALLOCATIONS");
    if (value == nullptr || value[0] == '\0')
        return false;
    return Install();
#else
    return false;
#endif
}

bool CrtAllocHook::Install()
{
#if NLS_CRT_HOOK_AVAILABLE
    if (g_installed.load(std::memory_order_acquire))
        return true;
    // The debug alloc hook only fires for allocations routed through the
    // debug heap, which requires _CRTDBG_ALLOC_MEM_DF on _crtDbgFlag.
    g_previousDbgFlag = _crtDbgFlag;
    _CrtSetDbgFlag(_crtDbgFlag | _CRTDBG_ALLOC_MEM_DF);
    _CrtMemCheckpoint(&g_installCheckpoint);
    g_previousHook = _CrtSetAllocHook(&AllocHook);
    if (_CrtGetAllocHook() != &AllocHook)
    {
        _CrtSetDbgFlag(g_previousDbgFlag);
        return false;
    }
    g_installRequestThreshold = g_lastRequestNumber.load(std::memory_order_relaxed);
    g_installed.store(true, std::memory_order_release);
    NLS_LOG_INFO("CrtAllocHook installed (Debug CRT allocation tracking).");
    g_installRequestThreshold = g_lastRequestNumber.load(std::memory_order_relaxed);
    return true;
#else
    return false;
#endif
}

void CrtAllocHook::Uninstall()
{
#if NLS_CRT_HOOK_AVAILABLE
    if (!g_installed.exchange(false, std::memory_order_acq_rel))
        return;
    _CrtSetAllocHook(g_previousHook);
    _CrtSetDbgFlag(g_previousDbgFlag);
    g_previousHook = nullptr;
#endif
}

bool CrtAllocHook::IsInstalled()
{
#if NLS_CRT_HOOK_AVAILABLE
    return g_installed.load(std::memory_order_acquire);
#else
    return false;
#endif
}

std::vector<CrtAllocRecord> CrtAllocHook::CopyLiveRecords()
{
    std::vector<CrtAllocRecord> records;
#if NLS_CRT_HOOK_AVAILABLE
    if (!g_installed.load(std::memory_order_acquire))
        return records;
    FlagGuard guard(g_snapshotLock);
    _CrtMemState now{};
    _CrtMemCheckpoint(&now);
    const auto* stop = reinterpret_cast<const CrtMemBlockHeaderMirror*>(g_installCheckpoint.pBlockHeader);
    const auto* node = reinterpret_cast<const CrtMemBlockHeaderMirror*>(now.pBlockHeader);
    uint64_t dropped = 0u;
    long previousRequestNumber = 0;
    for (size_t step = 0u; node != nullptr && node != stop && step < kMaxWalkSteps; ++step)
    {
        // Block headers are 16-byte aligned; anything else means the walk
        // raced a concurrent realloc/free or the layout changed.
        if ((reinterpret_cast<uintptr_t>(node) & 0xFu) != 0u)
        {
            ++dropped;
            break;
        }
        const CrtMemBlockHeaderMirror* const next = reinterpret_cast<const CrtMemBlockHeaderMirror*>(node->pBlockHeaderNext);
        const int blockUse = node->nBlockUse;
        const size_t size = node->nDataSize;
        const long requestNumber = node->lRequestNo;
        if (blockUse < _FREE_BLOCK || blockUse > _CLIENT_BLOCK)
        {
            ++dropped;
            break;
        }
        if (requestNumber <= g_installRequestThreshold)
            break; // list is newest-first; everything older is pre-install
        if (previousRequestNumber != 0 && requestNumber >= previousRequestNumber)
        {
            ++dropped;
            break; // newest-first order violated: walk raced a reuse
        }
        previousRequestNumber = requestNumber;
        if (blockUse == _NORMAL_BLOCK || blockUse == _CLIENT_BLOCK)
        {
            const auto* candidate = reinterpret_cast<const void*>(
                reinterpret_cast<const unsigned char*>(node) + kBlockHeaderSize);
            long validatedRequest = 0;
            char* fileName = nullptr;
            int lineNumber = 0;
            if (size == 0u || size > 0xFFFFFFFFull ||
                !_CrtIsMemoryBlock(candidate, static_cast<unsigned int>(size),
                    &validatedRequest, &fileName, &lineNumber) ||
                validatedRequest != requestNumber)
            {
                ++dropped;
            }
            else
            {
                CrtAllocRecord record;
                record.pointer = const_cast<void*>(candidate);
                record.size = size;
                record.sequence = requestNumber > 0 ? static_cast<uint64_t>(requestNumber) : 0u;
                record.threadId = 0u; // not recorded in the CRT block header
                record.fileName = fileName;
                record.line = lineNumber > 0 ? static_cast<uint32_t>(lineNumber) : 0u;
                record.blockType = blockUse;
                records.push_back(record);
            }
        }
        node = next;
    }
    if (dropped > 0u)
        g_droppedRecords.fetch_add(dropped, std::memory_order_relaxed);
#endif
    return records;
}

uint64_t CrtAllocHook::GetRecordedAllocationCount()
{
#if NLS_CRT_HOOK_AVAILABLE
    return g_recordedAllocations.load(std::memory_order_relaxed);
#else
    return 0u;
#endif
}

uint64_t CrtAllocHook::GetDroppedCount()
{
#if NLS_CRT_HOOK_AVAILABLE
    return g_droppedRecords.load(std::memory_order_relaxed);
#else
    return 0u;
#endif
}

void CrtAllocHook::LogLiveRecordsSummary()
{
#if NLS_CRT_HOOK_AVAILABLE
    if (!g_installed.load(std::memory_order_acquire))
        return;
    const auto records = CopyLiveRecords();
    uint64_t totalBytes = 0u;
    std::map<std::string, uint64_t> bytesBySite;
    std::map<std::string, uint64_t> countBySite;
    for (const auto& record : records)
    {
        totalBytes += record.size;
        std::string site = record.fileName != nullptr ? record.fileName : "<unknown>";
        if (record.line > 0u)
            site += ":" + std::to_string(record.line);
        bytesBySite[site] += record.size;
        countBySite[site] += 1u;
    }
    NLS_LOG_WARNING(
        "CrtAllocHook leak summary: live=" + std::to_string(records.size()) +
        " bytes=" + std::to_string(totalBytes) +
        " dropped=" + std::to_string(g_droppedRecords.load(std::memory_order_relaxed)));
    std::vector<std::pair<std::string, uint64_t>> ranked(bytesBySite.begin(), bytesBySite.end());
    std::sort(ranked.begin(), ranked.end(),
        [](const auto& left, const auto& right) { return left.second > right.second; });
    for (size_t index = 0u; index < ranked.size() && index < 8u; ++index)
    {
        NLS_LOG_WARNING(
            "  site " + ranked[index].first + ": " + std::to_string(ranked[index].second) +
            " bytes in " + std::to_string(countBySite[ranked[index].first]) + " blocks");
    }
#endif
}

void CrtAllocHook::ResetForTesting()
{
#if NLS_CRT_HOOK_AVAILABLE
    g_recordedAllocations.store(0u, std::memory_order_relaxed);
    g_droppedRecords.store(0u, std::memory_order_relaxed);
    g_lastRequestNumber.store(0, std::memory_order_relaxed);
#endif
}
}
