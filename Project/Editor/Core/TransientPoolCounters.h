#pragma once

namespace NLS::Render
{
class Driver;
struct TransientResourcePoolStats;
}

namespace NLS::Editor
{
// Forwards FrameGraph transient-pool telemetry (cached bytes, reuse counts
// and reuse ratios) to the shared Profiler facade under the "Rendering"
// category for the frame being recorded. Kept in its own translation unit so
// the rendering headers stay out of the editor core.
void SubmitTransientPoolCounters(const NLS::Render::Driver& driver);
void SubmitTransientPoolCounters(const NLS::Render::TransientResourcePoolStats& stats);
}
