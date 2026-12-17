#pragma once

#include "PhysicsDef.h"

namespace NLS::Physics
{
// Bridges PhysX profiler zones into the shared NLS::Base::Profiler facade, so
// physics scopes and counters appear in the editor Profiler panel (and Tracy)
// next to CPU scopes from the rest of the engine.
//
// The forwarding helpers below are the physx-free seam: the PhysX callback
// implementation in PhysXProfilerBridge.cpp forwards zoneStart/zoneEnd and
// recordData calls to them, and tests drive them directly without linking
// PhysX headers. Begin returns an opaque token (a heap ProfilerScopeEvent)
// that End consumes; the pair is safe to split across threads for PhysX
// detached zones because each zone carries its own event object.
NLS_PHYSICS_API void* BeginPhysXProfilerZone(const char* eventName);
NLS_PHYSICS_API void EndPhysXProfilerZone(void* profilerData);
NLS_PHYSICS_API void RecordPhysXProfilerData(const char* valueName, double value);

// Registers the bridge as the global PhysX profiler callback. Call once after
// PxCreateFoundation (PhysicsWorld does); repeated calls re-install the same
// bridge. Zone events only fire when the PhysX SDK was built with profiling
// zones enabled; the bridge is a no-op for the engine otherwise.
NLS_PHYSICS_API void InstallPhysXProfilerBridge();
}
