#include "Debug/StackTrace.h"

#include "Containers/Deque.h"

#include <sstream>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <string_view>
#include <thread>
#include <utility>

extern "C" void NlsDbgHelpInit();
extern "C" void NlsDbgHelpLock();
extern "C" void NlsDbgHelpUnlock();

namespace
{
struct SymbolLock
{
    SymbolLock() { NlsDbgHelpInit(); NlsDbgHelpLock(); }
    ~SymbolLock() { NlsDbgHelpUnlock(); }
};

std::string Utf8(const wchar_t* value)
{
    if (!value || !*value) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, result.data(), size, nullptr, nullptr);
    result.pop_back();
    return result;
}

class StackResolver final
{
public:
    StackResolver() : m_thread([this] { Run(); }) {}
    ~StackResolver() { Shutdown(); }

    void Submit(const std::shared_ptr<NLS::Debug::NativeStackTrace>& trace)
    {
        std::lock_guard lock(m_mutex);
        if (m_stopping || m_queue.size() >= 2048)
        {
            trace->resolved = NLS::Debug::StackTrace::RawText(trace->frames);
            trace->resolvedFrames = AddressOnlyFrames(trace->frames);
            trace->ready.store(true, std::memory_order_release);
            return;
        }
        m_queue.push_back(trace);
        m_changed.notify_one();
    }

    static std::vector<NLS::Debug::ResolvedStackFrame> AddressOnlyFrames(const std::vector<uintptr_t>& frames)
    {
        std::vector<NLS::Debug::ResolvedStackFrame> result;
        result.reserve(frames.size());
        for (const auto frame : frames)
        {
            NLS::Debug::ResolvedStackFrame entry;
            entry.address = frame;
            result.push_back(std::move(entry));
        }
        return result;
    }

    void Shutdown()
    {
        std::lock_guard shutdownLock(m_shutdownMutex);
        {
            std::lock_guard lock(m_mutex);
            m_stopping = true;
        }
        m_changed.notify_all();
        if (m_thread.joinable()) m_thread.join();
    }

private:
    void Run()
    {
        HANDLE process = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &process,
            0, FALSE, DUPLICATE_SAME_ACCESS);
        bool initialized = false;
        if (process)
        {
            std::array<wchar_t, 32768> executable{};
            const auto length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
            std::wstring search(executable.data(), length);
            const auto separator = search.find_last_of(L"\\/");
            if (separator != std::wstring::npos) search.resize(separator);
            SymbolLock lock;
            SymSetOptions(SymGetOptions() | SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS |
                SYMOPT_NO_PROMPTS | SYMOPT_FAIL_CRITICAL_ERRORS);
            initialized = SymInitializeW(process, search.empty() ? nullptr : search.c_str(), TRUE) == TRUE;
        }
        for (;;)
        {
            std::shared_ptr<NLS::Debug::NativeStackTrace> trace;
            {
                std::unique_lock lock(m_mutex);
                m_changed.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
                if (m_queue.empty() && m_stopping) break;
                trace = std::move(m_queue.front());
                m_queue.pop_front();
            }
            std::string resolved;
            std::vector<NLS::Debug::ResolvedStackFrame> structured;
            if (initialized)
            {
                auto pair = Resolve(process, trace->frames);
                resolved = std::move(pair.first);
                structured = std::move(pair.second);
            }
            else
            {
                resolved = NLS::Debug::StackTrace::RawText(trace->frames);
                structured = AddressOnlyFrames(trace->frames);
            }
            {
                std::lock_guard lock(trace->mutex);
                trace->resolved = std::move(resolved);
                trace->resolvedFrames = std::move(structured);
            }
            trace->ready.store(true, std::memory_order_release);
        }
        if (process)
        {
            if (initialized) { SymbolLock lock; SymCleanup(process); }
            CloseHandle(process);
        }
    }

public:
    // Resolves one frame. Caller must hold SymbolLock and have initialized
    // the symbol engine for process (initialized=false degrades to module
    // names only).
    static NLS::Debug::ResolvedStackFrame ResolveOneFrame(HANDLE process, bool initialized, uintptr_t frame, bool& refreshed)
    {
        NLS::Debug::ResolvedStackFrame resolved;
        resolved.address = frame;
        if (initialized && !refreshed && !SymGetModuleBase64(process, static_cast<DWORD64>(frame)))
        {
            SymRefreshModuleList(process);
            refreshed = true;
        }
        HMODULE module = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(frame), &module))
        {
            std::array<wchar_t, 32768> name{};
            if (GetModuleFileNameW(module, name.data(), static_cast<DWORD>(name.size())))
            {
                std::wstring_view path(name.data());
                const auto separator = path.find_last_of(L"\\/");
                const auto filename = separator == std::wstring_view::npos ? path : path.substr(separator + 1);
                resolved.module = Utf8(std::wstring(filename).c_str());
            }
        }
        if (initialized)
        {
            alignas(SYMBOL_INFOW) std::array<unsigned char, sizeof(SYMBOL_INFOW) + MAX_SYM_NAME * sizeof(wchar_t)> storage{};
            auto* symbol = reinterpret_cast<SYMBOL_INFOW*>(storage.data());
            symbol->SizeOfStruct = sizeof(SYMBOL_INFOW);
            symbol->MaxNameLen = MAX_SYM_NAME;
            DWORD64 displacement = 0;
            if (SymFromAddrW(process, static_cast<DWORD64>(frame), &displacement, symbol))
                resolved.symbol = Utf8(symbol->Name);
            IMAGEHLP_LINEW64 line{};
            line.SizeOfStruct = sizeof(line);
            DWORD lineDisplacement = 0;
            if (SymGetLineFromAddrW64(process, static_cast<DWORD64>(frame), &lineDisplacement, &line) && line.FileName)
            {
                resolved.file = Utf8(line.FileName);
                resolved.line = line.LineNumber;
            }
        }
        return resolved;
    }

    static std::pair<std::string, std::vector<NLS::Debug::ResolvedStackFrame>> Resolve(
        HANDLE process, const std::vector<uintptr_t>& frames)
    {
        std::ostringstream output;
        std::vector<NLS::Debug::ResolvedStackFrame> structured;
        structured.reserve(frames.size());
        SymbolLock lock;
        bool refreshed = false;
        for (const auto frame : frames)
        {
            const auto resolved = ResolveOneFrame(process, true, frame, refreshed);
            output << "0x" << std::hex << frame << std::dec;
            if (!resolved.module.empty())
                output << "  " << resolved.module;
            if (!resolved.symbol.empty())
                output << "!" << resolved.symbol;
            if (!resolved.file.empty())
                output << " (" << resolved.file << ":" << resolved.line << ")";
            output << '\n';
            structured.push_back(resolved);
        }
        return {output.str(), std::move(structured)};
    }

    std::mutex m_mutex;
    std::mutex m_shutdownMutex;
    std::condition_variable m_changed;
    NLS::Deque<std::shared_ptr<NLS::Debug::NativeStackTrace>, NLS::Base::AllocationCategory::Profiler>
        m_queue;
    bool m_stopping = false;
    std::thread m_thread;
};

StackResolver& Resolver()
{
    static StackResolver resolver;
    return resolver;
}

// Function-local statics: a trace can be submitted while the process is tearing
// down, after namespace-scope statics have been destroyed.
std::mutex& ResolverGate()
{
    static std::mutex mutex;
    return mutex;
}

StackResolver*& ActiveResolver()
{
    static StackResolver* resolver = nullptr;
    return resolver;
}

bool& ResolverStopped()
{
    static bool stopped = false;
    return stopped;
}

void SubmitTrace(const std::shared_ptr<NLS::Debug::NativeStackTrace>& trace)
{
    std::lock_guard lock(ResolverGate());
    if (ResolverStopped())
    {
        trace->resolved = NLS::Debug::StackTrace::RawText(trace->frames);
        trace->resolvedFrames = StackResolver::AddressOnlyFrames(trace->frames);
        trace->ready.store(true, std::memory_order_release);
        return;
    }
    ActiveResolver() = &Resolver();
    ActiveResolver()->Submit(trace);
}

void StopResolver()
{
    StackResolver* resolver = nullptr;
    {
        std::lock_guard lock(ResolverGate());
        ResolverStopped() = true;
        resolver = ActiveResolver();
    }
    if (resolver) resolver->Shutdown();
}
}
#endif

namespace NLS::Debug
{
std::shared_ptr<NativeStackTrace> StackTrace::Capture()
{
#if defined(_WIN32)
    std::array<void*, 64> captured{};
    const auto count = CaptureStackBackTrace(2, static_cast<DWORD>(captured.size()), captured.data(), nullptr);
    if (!count) return {};
    auto trace = std::make_shared<NativeStackTrace>();
    trace->frames.reserve(count);
    for (USHORT i = 0; i < count; ++i) trace->frames.push_back(reinterpret_cast<uintptr_t>(captured[i]));
    SubmitTrace(trace);
    return trace;
#else
    return {};
#endif
}

std::string StackTrace::RawText(const std::vector<uintptr_t>& frames)
{
    std::ostringstream output;
    for (const auto frame : frames) output << "0x" << std::hex << frame << '\n';
    return output.str();
}

std::vector<ResolvedStackFrame> StackTrace::ResolveFrames(const std::vector<uintptr_t>& frames)
{
#if defined(_WIN32)
    // Route through the resolver thread: DbgHelp symbol initialization is
    // process-global, so a second SymInitialize on a fresh handle fails and
    // would leave this thread unable to resolve. The resolver already owns
    // the initialized engine; submitting and waiting reuses it safely.
    auto trace = std::make_shared<NativeStackTrace>();
    trace->frames = frames;
    SubmitTrace(trace);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!trace->ready.load(std::memory_order_acquire) &&
        std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    {
        std::lock_guard lock(trace->mutex);
        if (!trace->resolvedFrames.empty())
            return trace->resolvedFrames;
    }
    return StackResolver::AddressOnlyFrames(frames);
#else
    std::vector<ResolvedStackFrame> resolved;
    resolved.reserve(frames.size());
    for (const auto frame : frames)
    {
        ResolvedStackFrame entry;
        entry.address = frame;
        resolved.push_back(std::move(entry));
    }
    return resolved;
#endif
}

void StackTrace::Shutdown()
{
#if defined(_WIN32)
    StopResolver();
#endif
}
}
