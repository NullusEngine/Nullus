#pragma once

#include "BaseDef.h"
#include "Profiling/ProfilerCallStack.h"
#include "Profiling/ProfilerFrameAnalysis.h"

#include <cstdint>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Base
{
enum class ProfilerDestinationId
{
    Tracy,
    Timeline,
    Test
};

enum class ProfilerAvailability
{
    Available,
    Disabled,
    Unavailable,
    Unsupported
};

using ProfilerCapabilityFlags = uint32_t;

constexpr ProfilerCapabilityFlags ProfilerCapability_None = 0u;
constexpr ProfilerCapabilityFlags ProfilerCapability_CPUScopes = 1u << 0u;
constexpr ProfilerCapabilityFlags ProfilerCapability_GPUScopes = 1u << 1u;
constexpr ProfilerCapabilityFlags ProfilerCapability_EditorTimeline = 1u << 2u;
constexpr ProfilerCapabilityFlags ProfilerCapability_AcceptsGpuContext = 1u << 3u;
constexpr ProfilerCapabilityFlags ProfilerCapability_Counters = 1u << 4u;
// Destination can render per-scope call stacks captured in Deep Profile mode.
constexpr ProfilerCapabilityFlags ProfilerCapability_CallStacks = 1u << 5u;

class IProfilerDestination;
class ProfilerDestinationRegistration;

struct NLS_BASE_API ProfilerDestinationState
{
    ProfilerDestinationId id = ProfilerDestinationId::Test;
    bool enabled = false;
    ProfilerAvailability availability = ProfilerAvailability::Disabled;
    ProfilerCapabilityFlags capabilities = ProfilerCapability_None;
    std::string lastError;
};

struct NLS_BASE_API ProfilerSessionStats
{
    uint64_t acceptedEventCount = 0u;
    uint64_t droppedEventCount = 0u;
};

struct NLS_BASE_API ProfilerScopeEvent
{
    std::string name;
    std::string sourceFunction;
    std::string threadName;
    // Role declared by this thread at registration time (Unknown when the
    // thread never declared one); destinations group lanes by it.
    ProfilerThreadRole threadRole = ProfilerThreadRole::Unknown;
    // Monotonic timestamp in microseconds taken by the Profiler facade when
    // the scope began, on the one clock every destination shares.
    int64_t timestampUs = 0;
    uint32_t depth = 0u;
    bool active = false;
    // Stack captured at scope entry when Deep Profile is enabled; empty in normal recording.
    std::vector<ProfilerStackFrame> callStack;

private:
    std::vector<std::shared_ptr<ProfilerDestinationRegistration>> destinationRegistrations;

    friend class Profiler;
};

struct NLS_BASE_API ProfilerGpuScopeEvent
{
    void* nativeCommandBuffer = nullptr;
    void* nativeCommandQueue = nullptr;
    std::string name;
    std::string sourceFunction;
    std::string threadName;
    ProfilerThreadRole threadRole = ProfilerThreadRole::Unknown;
    int64_t timestampUs = 0;
    uint32_t depth = 0u;
    bool active = false;

private:
    std::vector<std::shared_ptr<ProfilerDestinationRegistration>> destinationRegistrations;

    friend class Profiler;
};

struct NLS_BASE_API ProfilerGpuContextEvent
{
    void* nativeDevice = nullptr;
    std::vector<void*> nativeCommandQueues;
    uint32_t frameLatency = 0u;
};

struct NLS_BASE_API ProfilerGpuCommandListSubmitEvent
{
    void* nativeCommandQueue = nullptr;
    std::vector<void*> nativeCommandLists;
};

// A GPU scope whose execution interval has already been resolved from GPU
// timestamps by the submitting backend (as opposed to ProfilerGpuScopeEvent,
// whose begin/end are CPU-side submission records). Backends with timestamp
// readback submit these after the fact via Profiler::SubmitResolvedGpuSpan.
struct NLS_BASE_API ProfilerResolvedGpuSpan
{
    std::string name;
    std::string threadName;
    uint32_t depth = 0u;
    int64_t startUs = 0;
    int64_t endUs = 0;
};

class NLS_BASE_API IProfilerDestination
{
public:
    virtual ~IProfilerDestination() = default;
    virtual void BeginScope(const ProfilerScopeEvent& event) = 0;
    virtual void EndScope(const ProfilerScopeEvent& event) = 0;
    virtual void BeginGpuScope(const ProfilerGpuScopeEvent& event);
    virtual void EndGpuScope(const ProfilerGpuScopeEvent& event);
    virtual void InitializeGpuContext(const ProfilerGpuContextEvent& event);
    virtual void ClearGpuContext(void* nativeDevice);
    virtual void SubmitGpuCommandLists(const ProfilerGpuCommandListSubmitEvent& event);
    // Receives one counter at a time as subsystems submit it for the current
    // frame. Destinations opt in with ProfilerCapability_Counters.
    virtual void OnCounters(const std::vector<ProfilerCounterSample>& counters);
    // Receives a GPU scope with backend-resolved execution timestamps.
    // Destinations opt in with ProfilerCapability_GPUScopes.
    virtual void OnResolvedGpuSpan(const ProfilerResolvedGpuSpan& span);
    // Receives a producer->consumer flow event between threads.
    virtual void OnFlowEvent(const ProfilerFlowSample& flow);
    virtual ProfilerDestinationState GetState() const = 0;
};

class NLS_BASE_API Profiler
{
public:
    static void SetEnabled(bool enabled);
    static bool IsEnabled();
    // Deep Profile: when on, BeginScope captures and symbolizes the calling stack for every
    // scope event. This is expensive per scope; it is off by default and intended for short
    // diagnostic captures.
    static void SetDeepProfileEnabled(bool enabled);
    static bool IsDeepProfileEnabled();

    static void RegisterDestination(IProfilerDestination& destination);
    // Calls outside destination callbacks wait for all active callbacks, and concurrent
    // callers share the same retirement barrier. Calls from a destination callback only
    // revoke registration; the owner must call again outside callbacks before destruction.
    // Registration and destruction of the same object must be externally serialized.
    static void UnregisterDestination(IProfilerDestination& destination);
    static void ReplayGpuContextIfAvailable(IProfilerDestination& destination);
    static void ClearGpuContext(void* nativeDevice);
    static void ResetForTesting();
    static size_t GetDestinationCountForTesting();
    static void RegisterThread(std::string_view name);
    static void RegisterThread(std::string_view name, ProfilerThreadRole role);
    // Submits one named counter value for the frame currently being recorded.
    // A repeated submission of the same name/category replaces the earlier
    // value at destinations that deduplicate (the editor timeline does).
    static void SubmitCounter(std::string_view name, std::string_view category, double value);
    // Submits one GPU scope with backend-resolved execution timestamps.
    static void SubmitResolvedGpuSpan(ProfilerResolvedGpuSpan span);
    // Submits a producer->consumer flow event stamped with the current
    // monotonic time, and returns this thread's profiler name (registering a
    // fallback name on first use).
    static void SubmitFlowEvent(std::string_view name, std::string_view fromThread, std::string_view toThread);
    [[nodiscard]] static std::string CurrentThreadName();

    static ProfilerScopeEvent BeginScope(std::string_view name, std::string_view sourceFunction);
    static void EndScope(const ProfilerScopeEvent& event);
    static ProfilerGpuScopeEvent BeginGpuScope(
        void* nativeCommandBuffer,
        std::string_view name,
        std::string_view sourceFunction);
    static ProfilerGpuScopeEvent BeginGpuScope(
        void* nativeCommandBuffer,
        void* nativeCommandQueue,
        std::string_view name,
        std::string_view sourceFunction);
    static void EndGpuScope(const ProfilerGpuScopeEvent& event);
    static void InitializeGpuContext(const ProfilerGpuContextEvent& event);
    static void SubmitGpuCommandLists(const ProfilerGpuCommandListSubmitEvent& event);

    static ProfilerSessionStats GetSessionStats();
};

}

#include "Profiling/ProfilerScope.h"

#define NLS_PROFILE_CONCAT_IMPL(a, b) a##b
#define NLS_PROFILE_CONCAT(a, b) NLS_PROFILE_CONCAT_IMPL(a, b)

#if defined(NLS_ENABLE_PROFILING)

#define NLS_PROFILE_SCOPE() \
    ::NLS::Base::ProfilerScope NLS_PROFILE_CONCAT(nlsProfileScope, __LINE__)(__FUNCTION__, __FUNCTION__)

#define NLS_PROFILE_NAMED_SCOPE(name) \
    ::NLS::Base::ProfilerScope NLS_PROFILE_CONCAT(nlsProfileScope, __LINE__)(name, __FUNCTION__)

#define NLS_PROFILE_REGISTER_THREAD(name) \
    ::NLS::Base::Profiler::RegisterThread(name)

#define NLS_PROFILE_REGISTER_THREAD_ROLE(name, role) \
    ::NLS::Base::Profiler::RegisterThread(name, ::NLS::Base::ProfilerThreadRole::role)

#define NLS_GPU_PROFILE_SCOPE(nativeCommandBuffer) \
    ::NLS::Base::ProfilerGpuScope NLS_PROFILE_CONCAT(nlsGpuProfileScope, __LINE__)(nativeCommandBuffer, __FUNCTION__, __FUNCTION__)

#define NLS_GPU_PROFILE_NAMED_SCOPE(nativeCommandBuffer, name) \
    ::NLS::Base::ProfilerGpuScope NLS_PROFILE_CONCAT(nlsGpuProfileScope, __LINE__)(nativeCommandBuffer, name, __FUNCTION__)

#else

#define NLS_PROFILE_SCOPE() ((void)0)
#define NLS_PROFILE_NAMED_SCOPE(name) ((void)0)
#define NLS_PROFILE_REGISTER_THREAD(name) ((void)0)
#define NLS_PROFILE_REGISTER_THREAD_ROLE(name, role) ((void)0)
#define NLS_GPU_PROFILE_SCOPE(nativeCommandBuffer) ((void)0)
#define NLS_GPU_PROFILE_NAMED_SCOPE(nativeCommandBuffer, name) ((void)0)

#endif
