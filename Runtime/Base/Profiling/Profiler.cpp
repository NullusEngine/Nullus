#include "Profiling/Profiler.h"
#include "Profiling/TracyProfiler.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace NLS::Base
{
class ProfilerDestinationRegistration final
{
public:
    explicit ProfilerDestinationRegistration(IProfilerDestination& destination)
        : m_identity(&destination), m_destination(&destination)
    {
    }

    bool Matches(const IProfilerDestination& destination) const
    {
        return m_identity == &destination;
    }

    IProfilerDestination* TryAcquire()
    {
        std::lock_guard lock(m_mutex);
        if (!m_registered || m_destination == nullptr)
            return nullptr;

        ++m_activeCallbackCount;
        return m_destination;
    }

    void Release()
    {
        {
            std::lock_guard lock(m_mutex);
            if (m_activeCallbackCount > 0u)
                --m_activeCallbackCount;
            if (!m_registered && m_activeCallbackCount == 0u)
                m_destination = nullptr;
        }
        m_callbacksFinished.notify_all();
    }

    void Retire()
    {
        {
            std::lock_guard lock(m_mutex);
            m_registered = false;
            if (m_activeCallbackCount == 0u)
                m_destination = nullptr;
        }
        m_callbacksFinished.notify_all();
    }

    void WaitForCallbacks()
    {
        std::unique_lock lock(m_mutex);
        m_callbacksFinished.wait(lock, [&]() {
            return m_activeCallbackCount == 0u;
        });
        m_destination = nullptr;
    }

    bool IsRetiredAndDrained()
    {
        std::lock_guard lock(m_mutex);
        return !m_registered && m_activeCallbackCount == 0u;
    }

private:
    const IProfilerDestination* const m_identity = nullptr;
    IProfilerDestination* m_destination = nullptr;
    std::mutex m_mutex;
    std::condition_variable m_callbacksFinished;
    size_t m_activeCallbackCount = 0u;
    bool m_registered = true;
};

namespace
{
struct ActiveDestinationLeaseNode
{
    ProfilerDestinationRegistration* registration = nullptr;
    ActiveDestinationLeaseNode* previous = nullptr;
};

thread_local ActiveDestinationLeaseNode* g_activeDestinationLease = nullptr;

class ProfilerDestinationLease final
{
public:
    explicit ProfilerDestinationLease(
        const std::shared_ptr<ProfilerDestinationRegistration>& registration)
        : m_registration(registration)
    {
        if (m_registration == nullptr)
            return;

        m_destination = m_registration->TryAcquire();
        if (m_destination == nullptr)
        {
            m_registration.reset();
            return;
        }

        m_activeNode.registration = m_registration.get();
        m_activeNode.previous = g_activeDestinationLease;
        g_activeDestinationLease = &m_activeNode;
    }

    ~ProfilerDestinationLease()
    {
        if (m_destination == nullptr)
            return;

        auto** current = &g_activeDestinationLease;
        while (*current != nullptr && *current != &m_activeNode)
            current = &((*current)->previous);
        if (*current == &m_activeNode)
            *current = m_activeNode.previous;

        m_registration->Release();
    }

    ProfilerDestinationLease(const ProfilerDestinationLease&) = delete;
    ProfilerDestinationLease& operator=(const ProfilerDestinationLease&) = delete;

    explicit operator bool() const
    {
        return m_destination != nullptr;
    }

    IProfilerDestination* operator->() const
    {
        return m_destination;
    }

private:
    std::shared_ptr<ProfilerDestinationRegistration> m_registration;
    IProfilerDestination* m_destination = nullptr;
    ActiveDestinationLeaseNode m_activeNode;
};

using ProfilerDestinationRegistrations =
    std::vector<std::shared_ptr<ProfilerDestinationRegistration>>;

// Function-local statics: a destination can retire while the process is tearing
// down, after namespace-scope statics have been destroyed.
std::mutex& ProfilerMutex()
{
    static std::mutex mutex;
    return mutex;
}

ProfilerDestinationRegistrations& Destinations()
{
    static ProfilerDestinationRegistrations destinations;
    return destinations;
}

ProfilerDestinationRegistrations& RetiredDestinations()
{
    static ProfilerDestinationRegistrations retired;
    return retired;
}

std::atomic_bool g_enabled = false;
std::atomic_bool g_deepProfileEnabled = false;
ProfilerSessionStats g_stats;
ProfilerGpuContextEvent g_lastGpuContext;
bool g_hasGpuContext = false;
thread_local uint32_t g_scopeDepth = 0u;
thread_local uint32_t g_gpuScopeDepth = 0u;
thread_local std::string g_threadName;
thread_local ProfilerThreadRole g_threadRole = ProfilerThreadRole::Unknown;

int64_t NowMicroseconds()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

const std::string& GetCurrentThreadName()
{
    if (g_threadName.empty())
        Profiler::RegisterThread("Thread " +
            std::to_string(std::hash<std::thread::id> {}(std::this_thread::get_id())));
    return g_threadName;
}

bool AcceptsCPUScopes(const ProfilerDestinationState& state)
{
    return state.enabled &&
        state.availability == ProfilerAvailability::Available &&
        (state.capabilities & ProfilerCapability_CPUScopes) != 0u;
}

bool AcceptsGPUScopes(const ProfilerDestinationState& state)
{
    return state.enabled &&
        state.availability == ProfilerAvailability::Available &&
        (state.capabilities & ProfilerCapability_GPUScopes) != 0u;
}

bool AcceptsCounters(const ProfilerDestinationState& state)
{
    return state.enabled &&
        state.availability == ProfilerAvailability::Available &&
        (state.capabilities & ProfilerCapability_Counters) != 0u;
}

bool AcceptsGPUContextInitialization(const ProfilerDestinationState& state)
{
    return state.enabled &&
        state.availability == ProfilerAvailability::Available &&
        ((state.capabilities & ProfilerCapability_AcceptsGpuContext) != 0u ||
            (state.capabilities & ProfilerCapability_GPUScopes) != 0u ||
            (state.capabilities & ProfilerCapability_EditorTimeline) != 0u);
}

ProfilerDestinationRegistrations GetRegisteredDestinations()
{
    std::lock_guard lock(ProfilerMutex());
    RetiredDestinations().erase(
        std::remove_if(
            RetiredDestinations().begin(),
            RetiredDestinations().end(),
            [](const auto& registration) {
                return registration->IsRetiredAndDrained();
            }),
        RetiredDestinations().end());
    return Destinations();
}

void PruneRetiredDestinationsLocked()
{
    RetiredDestinations().erase(
        std::remove_if(
            RetiredDestinations().begin(),
            RetiredDestinations().end(),
            [](const auto& registration) {
                return registration->IsRetiredAndDrained();
            }),
        RetiredDestinations().end());
}

void RetainRetiredDestinationLocked(
    const std::shared_ptr<ProfilerDestinationRegistration>& registration)
{
    const auto found = std::find(
        RetiredDestinations().begin(),
        RetiredDestinations().end(),
        registration);
    if (found == RetiredDestinations().end())
        RetiredDestinations().push_back(registration);
}

bool RegistrationAccepts(
    const std::shared_ptr<ProfilerDestinationRegistration>& registration,
    bool (*accepts)(const ProfilerDestinationState&))
{
    ProfilerDestinationLease lease(registration);
    return lease && accepts(lease->GetState());
}

void WaitForRetiredRegistrations(const ProfilerDestinationRegistrations& registrations)
{
    // Waiting from inside any destination callback can deadlock with another callback
    // unregistering this thread's destination. Callback-originated unregister is revoke-only;
    // an external caller provides the final destruction barrier.
    if (g_activeDestinationLease != nullptr)
        return;

    for (const auto& registration : registrations)
        registration->WaitForCallbacks();
}

void RetireRegistrations(ProfilerDestinationRegistrations& registrations)
{
    for (const auto& registration : registrations)
        registration->Retire();
}
}

void IProfilerDestination::BeginGpuScope(const ProfilerGpuScopeEvent& event)
{
    (void)event;
}

void IProfilerDestination::EndGpuScope(const ProfilerGpuScopeEvent& event)
{
    (void)event;
}

void IProfilerDestination::InitializeGpuContext(const ProfilerGpuContextEvent& event)
{
    (void)event;
}

void IProfilerDestination::ClearGpuContext(void* nativeDevice)
{
    (void)nativeDevice;
}

void IProfilerDestination::SubmitGpuCommandLists(const ProfilerGpuCommandListSubmitEvent& event)
{
    (void)event;
}

void IProfilerDestination::OnCounters(const std::vector<ProfilerCounterSample>& counters)
{
    (void)counters;
}

void IProfilerDestination::OnResolvedGpuSpan(const ProfilerResolvedGpuSpan& span)
{
    (void)span;
}

void IProfilerDestination::OnFlowEvent(const ProfilerFlowSample& flow)
{
    (void)flow;
}

void Profiler::SetEnabled(const bool enabled)
{
    g_enabled.store(enabled, std::memory_order_release);
}

bool Profiler::IsEnabled()
{
    return g_enabled.load(std::memory_order_acquire);
}

void Profiler::SetDeepProfileEnabled(const bool enabled)
{
    g_deepProfileEnabled.store(enabled, std::memory_order_release);
}

bool Profiler::IsDeepProfileEnabled()
{
    return g_deepProfileEnabled.load(std::memory_order_acquire);
}

void Profiler::RegisterDestination(IProfilerDestination& destination)
{
    std::shared_ptr<ProfilerDestinationRegistration> registration;
    std::optional<ProfilerGpuContextEvent> contextToReplay;
    {
        std::lock_guard lock(ProfilerMutex());
        PruneRetiredDestinationsLocked();
        const auto found = std::find_if(
            Destinations().begin(),
            Destinations().end(),
            [&](const auto& candidate) { return candidate->Matches(destination); });
        if (found == Destinations().end())
        {
            registration = std::make_shared<ProfilerDestinationRegistration>(destination);
            Destinations().push_back(registration);
        }
        else
        {
            registration = *found;
        }

        if (g_hasGpuContext)
            contextToReplay = g_lastGpuContext;
    }

    if (contextToReplay.has_value() &&
        RegistrationAccepts(registration, AcceptsGPUContextInitialization))
    {
        ProfilerDestinationLease lease(registration);
        if (lease)
            lease->InitializeGpuContext(contextToReplay.value());
    }
}

void Profiler::UnregisterDestination(IProfilerDestination& destination)
{
    ProfilerDestinationRegistrations retiredRegistrations;
    {
        std::lock_guard lock(ProfilerMutex());
        PruneRetiredDestinationsLocked();
        const auto firstRemoved = std::remove_if(
            Destinations().begin(),
            Destinations().end(),
            [&](const auto& registration) {
                if (!registration->Matches(destination))
                    return false;

                retiredRegistrations.push_back(registration);
                return true;
            });
        Destinations().erase(firstRemoved, Destinations().end());
        RetireRegistrations(retiredRegistrations);
        for (const auto& registration : retiredRegistrations)
            RetainRetiredDestinationLocked(registration);

        for (const auto& registration : RetiredDestinations())
        {
            if (!registration->Matches(destination) ||
                std::find(
                    retiredRegistrations.begin(),
                    retiredRegistrations.end(),
                    registration) != retiredRegistrations.end())
            {
                continue;
            }

            retiredRegistrations.push_back(registration);
        }
    }

    WaitForRetiredRegistrations(retiredRegistrations);

    {
        std::lock_guard lock(ProfilerMutex());
        PruneRetiredDestinationsLocked();
    }
}

void Profiler::ReplayGpuContextIfAvailable(IProfilerDestination& destination)
{
    std::shared_ptr<ProfilerDestinationRegistration> registration;
    std::optional<ProfilerGpuContextEvent> contextToReplay;
    {
        std::lock_guard lock(ProfilerMutex());
        const auto found = std::find_if(
            Destinations().begin(),
            Destinations().end(),
            [&](const auto& candidate) { return candidate->Matches(destination); });
        if (found != Destinations().end())
            registration = *found;
        if (registration != nullptr && g_hasGpuContext)
            contextToReplay = g_lastGpuContext;
    }

    if (contextToReplay.has_value() &&
        RegistrationAccepts(registration, AcceptsGPUContextInitialization))
    {
        ProfilerDestinationLease lease(registration);
        if (lease)
            lease->InitializeGpuContext(contextToReplay.value());
    }
}

void Profiler::ClearGpuContext(void* nativeDevice)
{
    auto registrations = GetRegisteredDestinations();
    {
        std::lock_guard lock(ProfilerMutex());
        if (g_hasGpuContext &&
            (nativeDevice == nullptr || g_lastGpuContext.nativeDevice == nativeDevice))
        {
            g_lastGpuContext = {};
            g_hasGpuContext = false;
        }
    }

    for (const auto& registration : registrations)
    {
        ProfilerDestinationLease lease(registration);
        if (lease)
            lease->ClearGpuContext(nativeDevice);
    }
}

void Profiler::ResetForTesting()
{
    ClearGpuContext(nullptr);

    ProfilerDestinationRegistrations retiredRegistrations;
    {
        std::lock_guard lock(ProfilerMutex());
        PruneRetiredDestinationsLocked();
        g_enabled.store(false, std::memory_order_release);
        g_deepProfileEnabled.store(false, std::memory_order_release);
        auto activeRegistrations = std::move(Destinations());
        RetireRegistrations(activeRegistrations);
        for (const auto& registration : activeRegistrations)
            RetainRetiredDestinationLocked(registration);
        retiredRegistrations = RetiredDestinations();
        g_stats = {};
        g_lastGpuContext = {};
        g_hasGpuContext = false;
        g_scopeDepth = 0u;
        g_gpuScopeDepth = 0u;
        g_threadName.clear();
        g_threadRole = ProfilerThreadRole::Unknown;
    }

    WaitForRetiredRegistrations(retiredRegistrations);

    {
        std::lock_guard lock(ProfilerMutex());
        PruneRetiredDestinationsLocked();
    }
}

size_t Profiler::GetDestinationCountForTesting()
{
    std::lock_guard lock(ProfilerMutex());
    PruneRetiredDestinationsLocked();
    return Destinations().size();
}

void Profiler::RegisterThread(const std::string_view name)
{
    RegisterThread(name, ProfilerThreadRole::Unknown);
}

void Profiler::RegisterThread(const std::string_view name, const ProfilerThreadRole role)
{
    if (!name.empty() && name != g_threadName)
    {
        g_threadName = std::string(name);
        // Thread metadata must exist even before a destination or capture is active.
        TracyProfiler::RegisterThread(g_threadName);
    }
    if (role != ProfilerThreadRole::Unknown)
        g_threadRole = role;
}

void Profiler::SubmitCounter(const std::string_view name, const std::string_view category, const double value)
{
    if (!IsEnabled())
        return;

    ProfilerCounterSample sample;
    sample.name = name.empty() ? std::string("Counter") : std::string(name);
    sample.category = std::string(category);
    sample.value = value;

    auto registrations = GetRegisteredDestinations();
    uint64_t delivered = 0u;
    const std::vector<ProfilerCounterSample> batch{sample};
    for (const auto& registration : registrations)
    {
        if (!RegistrationAccepts(registration, AcceptsCounters))
            continue;

        ProfilerDestinationLease lease(registration);
        if (!lease)
            continue;
        lease->OnCounters(batch);
        ++delivered;
    }

    std::lock_guard lock(ProfilerMutex());
    if (delivered > 0u)
        ++g_stats.acceptedEventCount;
    else
        ++g_stats.droppedEventCount;
}

void Profiler::SubmitResolvedGpuSpan(ProfilerResolvedGpuSpan span)
{
    if (!IsEnabled())
        return;
    if (span.name.empty())
        span.name = "GPU Scope";
    if (span.threadName.empty())
        span.threadName = GetCurrentThreadName();

    auto registrations = GetRegisteredDestinations();
    uint64_t delivered = 0u;
    for (const auto& registration : registrations)
    {
        if (!RegistrationAccepts(registration, AcceptsGPUScopes))
            continue;

        ProfilerDestinationLease lease(registration);
        if (!lease)
            continue;
        lease->OnResolvedGpuSpan(span);
        ++delivered;
    }

    std::lock_guard lock(ProfilerMutex());
    if (delivered > 0u)
        ++g_stats.acceptedEventCount;
    else
        ++g_stats.droppedEventCount;
}

std::string Profiler::CurrentThreadName()
{
    return GetCurrentThreadName();
}

void Profiler::SubmitFlowEvent(const std::string_view name, const std::string_view fromThread, const std::string_view toThread)
{
    if (!IsEnabled())
        return;

    ProfilerFlowSample flow;
    flow.name = name.empty() ? std::string("Flow") : std::string(name);
    flow.fromThread = fromThread.empty() ? GetCurrentThreadName() : std::string(fromThread);
    flow.toThread = toThread.empty() ? GetCurrentThreadName() : std::string(toThread);
    flow.timestampUs = NowMicroseconds();

    auto registrations = GetRegisteredDestinations();
    uint64_t delivered = 0u;
    for (const auto& registration : registrations)
    {
        if (!RegistrationAccepts(registration, AcceptsCPUScopes))
            continue;

        ProfilerDestinationLease lease(registration);
        if (!lease)
            continue;
        lease->OnFlowEvent(flow);
        ++delivered;
    }

    std::lock_guard lock(ProfilerMutex());
    if (delivered > 0u)
        ++g_stats.acceptedEventCount;
    else
        ++g_stats.droppedEventCount;
}

ProfilerScopeEvent Profiler::BeginScope(const std::string_view name, const std::string_view sourceFunction)
{
    ProfilerScopeEvent event;

    const bool enabled = IsEnabled();
    if (!enabled)
        return event;

    auto registrations = GetRegisteredDestinations();
    if (registrations.empty())
    {
        std::lock_guard lock(ProfilerMutex());
        ++g_stats.droppedEventCount;
        return event;
    }

    event.name = name.empty() ? std::string(sourceFunction) : std::string(name);
    event.sourceFunction = std::string(sourceFunction);
    event.threadName = GetCurrentThreadName();
    event.threadRole = g_threadRole;
    event.timestampUs = NowMicroseconds();
    event.depth = g_scopeDepth;
    if (g_deepProfileEnabled.load(std::memory_order_acquire))
    {
        // Skip the profiler-internal frames (capture helper + BeginScope;
        // the ProfilerScope ctor frame may or may not still be present
        // depending on inlining) so the user code that entered this scope
        // is at or near the top of the stack.
        event.callStack = CaptureProfilerCallStack(32u, 2u);
    }

    if (event.name.empty())
        event.name = "Unnamed Scope";

    uint64_t skippedDestinationCount = 0u;
    for (const auto& registration : registrations)
    {
        if (!RegistrationAccepts(registration, AcceptsCPUScopes))
        {
            ++skippedDestinationCount;
            continue;
        }

        ProfilerDestinationLease lease(registration);
        if (!lease)
        {
            ++skippedDestinationCount;
            continue;
        }

        event.destinationRegistrations.push_back(registration);
        event.active = true;
        lease->BeginScope(event);
    }

    if (!event.active)
    {
        std::lock_guard lock(ProfilerMutex());
        ++g_stats.droppedEventCount;
        g_stats.droppedEventCount += skippedDestinationCount;
        return event;
    }

    {
        std::lock_guard lock(ProfilerMutex());
        ++g_stats.acceptedEventCount;
        g_stats.droppedEventCount += skippedDestinationCount;
    }

    ++g_scopeDepth;
    return event;
}

void Profiler::EndScope(const ProfilerScopeEvent& event)
{
    if (!event.active)
        return;

    for (const auto& registration : event.destinationRegistrations)
    {
        ProfilerDestinationLease lease(registration);
        if (lease)
            lease->EndScope(event);
    }

    if (g_scopeDepth > 0u)
        --g_scopeDepth;
}

ProfilerGpuScopeEvent Profiler::BeginGpuScope(
    void* nativeCommandBuffer,
    const std::string_view name,
    const std::string_view sourceFunction)
{
    return BeginGpuScope(nativeCommandBuffer, nullptr, name, sourceFunction);
}

ProfilerGpuScopeEvent Profiler::BeginGpuScope(
    void* nativeCommandBuffer,
    void* nativeCommandQueue,
    const std::string_view name,
    const std::string_view sourceFunction)
{
    ProfilerGpuScopeEvent event;

    const bool enabled = IsEnabled();
    if (!enabled)
        return event;

    auto registrations = GetRegisteredDestinations();
    if (registrations.empty())
    {
        std::lock_guard lock(ProfilerMutex());
        ++g_stats.droppedEventCount;
        return event;
    }

    event.nativeCommandBuffer = nativeCommandBuffer;
    event.nativeCommandQueue = nativeCommandQueue;
    event.name = name.empty() ? std::string(sourceFunction) : std::string(name);
    event.sourceFunction = std::string(sourceFunction);
    event.threadName = GetCurrentThreadName();
    event.threadRole = g_threadRole;
    event.timestampUs = NowMicroseconds();
    event.depth = g_gpuScopeDepth;

    if (event.name.empty())
        event.name = "Unnamed GPU Scope";

    uint64_t skippedDestinationCount = 0u;
    for (const auto& registration : registrations)
    {
        if (!RegistrationAccepts(registration, AcceptsGPUScopes))
        {
            ++skippedDestinationCount;
            continue;
        }

        ProfilerDestinationLease lease(registration);
        if (!lease)
        {
            ++skippedDestinationCount;
            continue;
        }

        event.destinationRegistrations.push_back(registration);
        event.active = true;
        lease->BeginGpuScope(event);
    }

    if (!event.active)
    {
        std::lock_guard lock(ProfilerMutex());
        ++g_stats.droppedEventCount;
        g_stats.droppedEventCount += skippedDestinationCount;
        return event;
    }

    {
        std::lock_guard lock(ProfilerMutex());
        ++g_stats.acceptedEventCount;
        g_stats.droppedEventCount += skippedDestinationCount;
    }

    ++g_gpuScopeDepth;
    return event;
}

void Profiler::EndGpuScope(const ProfilerGpuScopeEvent& event)
{
    if (!event.active)
        return;

    for (const auto& registration : event.destinationRegistrations)
    {
        ProfilerDestinationLease lease(registration);
        if (lease)
            lease->EndGpuScope(event);
    }

    if (g_gpuScopeDepth > 0u)
        --g_gpuScopeDepth;
}

void Profiler::InitializeGpuContext(const ProfilerGpuContextEvent& event)
{
    {
        std::lock_guard lock(ProfilerMutex());
        g_lastGpuContext = event;
        g_hasGpuContext = true;
    }

    if (!IsEnabled())
        return;

    auto registrations = GetRegisteredDestinations();
    for (const auto& registration : registrations)
    {
        if (!RegistrationAccepts(registration, AcceptsGPUContextInitialization))
            continue;

        ProfilerDestinationLease lease(registration);
        if (lease)
            lease->InitializeGpuContext(event);
    }
}

void Profiler::SubmitGpuCommandLists(const ProfilerGpuCommandListSubmitEvent& event)
{
    if (!IsEnabled())
        return;

    auto registrations = GetRegisteredDestinations();
    for (const auto& registration : registrations)
    {
        if (!RegistrationAccepts(registration, AcceptsGPUScopes))
            continue;

        ProfilerDestinationLease lease(registration);
        if (lease)
            lease->SubmitGpuCommandLists(event);
    }
}

ProfilerSessionStats Profiler::GetSessionStats()
{
    std::lock_guard lock(ProfilerMutex());
    return g_stats;
}
}
