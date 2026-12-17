#include "PhysXProfilerBridge.h"

#include "Profiling/Profiler.h"

#include <foundation/PxFoundation.h>
#include <foundation/PxProfiler.h>

namespace NLS::Physics
{
void* BeginPhysXProfilerZone(const char* eventName)
{
    const char* const name = eventName != nullptr && eventName[0] != '\0' ? eventName : "PhysX Zone";
    return new Base::ProfilerScopeEvent(Base::Profiler::BeginScope(name, name));
}

void EndPhysXProfilerZone(void* profilerData)
{
    if (profilerData == nullptr)
        return;
    auto* event = static_cast<Base::ProfilerScopeEvent*>(profilerData);
    Base::Profiler::EndScope(*event);
    delete event;
}

void RecordPhysXProfilerData(const char* valueName, double value)
{
    Base::Profiler::SubmitCounter(
        valueName != nullptr && valueName[0] != '\0' ? valueName : "PhysX Value",
        "Physics",
        value);
}

namespace
{
class PhysXProfilerBridge final : public physx::PxProfilerCallback
{
public:
    void* zoneStart(const char* eventName, bool, uint64_t) override
    {
        return BeginPhysXProfilerZone(eventName);
    }

    void zoneEnd(void* profilerData, const char*, bool, uint64_t) override
    {
        EndPhysXProfilerZone(profilerData);
    }

    void recordData(const int32_t value, const char* valueName, uint64_t) override
    {
        RecordPhysXProfilerData(valueName, static_cast<double>(value));
    }

    void recordData(const float value, const char* valueName, uint64_t) override
    {
        RecordPhysXProfilerData(valueName, static_cast<double>(value));
    }

    void recordFrame(const char* name, uint64_t) override
    {
        if (name != nullptr && name[0] != '\0')
        {
            auto* event = static_cast<Base::ProfilerScopeEvent*>(BeginPhysXProfilerZone(name));
            EndPhysXProfilerZone(event);
        }
    }
};

PhysXProfilerBridge g_bridge;
}

void InstallPhysXProfilerBridge()
{
    // PxSetProfilerCallback is a C-exported global, not a physx:: member.
    PxSetProfilerCallback(&g_bridge);
}
}
