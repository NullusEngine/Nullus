#pragma once

namespace NLS::Editor
{
// Submits the current process memory counters (working set, private bytes,
// page faults) to the shared Profiler facade under the "Memory" category for
// the frame being recorded. Implemented in its own translation unit so the
// Windows system headers it needs stay out of the editor core.
void SubmitProcessMemoryCounters();
}
