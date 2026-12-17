#pragma once

#include "BaseDef.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace NLS::Debug
{
// One resolved frame (module/symbol/file may be empty when symbolication is
// unavailable, e.g. non-Windows platforms or missing PDBs).
struct ResolvedStackFrame
{
    uintptr_t address = 0u;
    std::string module;
    std::string symbol;
    std::string file;
    uint32_t line = 0u;
};

// Frames are captured on the caller's thread. The resolver owns only a shared
// payload, so a removed Console entry cannot be resurrected by a late result.
struct NativeStackTrace
{
    std::vector<uintptr_t> frames;
    std::mutex mutex;
    std::string resolved;
    // Structured counterpart of resolved text, filled by the resolver thread
    // (address-only entries when symbolication is unavailable).
    std::vector<ResolvedStackFrame> resolvedFrames;
    std::atomic<bool> ready{false};
};

class NLS_BASE_API StackTrace final
{
public:
    static std::shared_ptr<NativeStackTrace> Capture();
    static std::string RawText(const std::vector<uintptr_t>& frames);
    // Resolves frames and waits for the result. Implemented by submitting to
    // the async resolver thread (the only owner of the initialized DbgHelp
    // engine) and waiting for its structured output.
    static std::vector<ResolvedStackFrame> ResolveFrames(const std::vector<uintptr_t>& frames);
    static void Shutdown();
};
}
